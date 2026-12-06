"""Keep RemoteTasks MI streaming and answer symbol queries through fetor-inspect."""

import json
import os
from pathlib import Path
from queue import Empty, Queue
import re
import subprocess
import sys
from threading import Event, Lock, Thread

from mi_breakpoints import Breakpoints, COMMANDS

SYMBOL_COMMANDS = {
    b"-stack-list-frames",
    b"-stack-info-frame",
    b"-stack-select-frame",
    b"-stack-list-arguments",
    b"-stack-list-variables",
    b"-var-create",
    b"-var-delete",
    b"-var-show-attributes",
    b"-var-assign",
    b"-var-evaluate-expression",
    b"-var-update",
}
QUERY_TOKEN = b"900000001"
UNKNOWN_COMMAND_REPLY = re.compile(
    rb"\d*\^(?:done|error),(?P<message>msg=\"Unknown command "
    rb"'(?P<token>\d*)-[\w-]+'\.\")"
)


class MiBridge:
    def __init__(self, remote, binary, root, *, source_breakpoints=False):
        self.remote = remote
        self.replies = Queue()
        self.output_lock = Lock()
        self.ready = False
        self.startup_finished = Event()
        self.stop = self.last_stop = 0
        self.source_frame = False
        lookup = self.line_addresses if source_breakpoints else None
        self.breakpoints = Breakpoints(self.remote_reply, lookup)
        self.symbol_commands = SYMBOL_COMMANDS
        if source_breakpoints:
            self.symbol_commands = SYMBOL_COMMANDS | {b"-symbol-list-lines"}
        self.symbols = None
        inspector = (
            Path(root)
            / "build/bin"
            / ("fetor-inspect.exe" if os.name == "nt" else "fetor-inspect")
        )
        if inspector.is_file():
            self.symbols = subprocess.Popen(
                [str(inspector), "--mi-symbols", str(binary)],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
        self.reader = Thread(target=self.forward_replies, daemon=True)
        self.reader.start()
        # Use a private input buffer so shutdown can proceed if the editor keeps stdin open.
        source = os.fdopen(os.dup(sys.stdin.fileno()), "rb")
        Thread(target=self.forward_commands, args=(source,), daemon=True).start()

    def emit(self, line):
        with self.output_lock:
            sys.stdout.buffer.write(line)
            sys.stdout.buffer.flush()

    def forward_replies(self):
        try:
            for line in self.remote.stdout:
                if line.strip() == b"(gdb)":
                    self.ready = True
                    self.startup_finished.set()
                # RemoteTasks may report the wrong token for an unknown command.
                if unknown := UNKNOWN_COMMAND_REPLY.fullmatch(line.rstrip(b"\r\n")):
                    line = (
                        unknown["token"]
                        + b'^error,code="undefined-command",'
                        + unknown["message"]
                        + b"\n"
                    )
                if line.startswith(QUERY_TOKEN + b"^"):
                    self.replies.put(line)
                    continue
                if line.startswith(b"*stopped"):
                    self.last_stop += 1
                    self.stop = 0 if b'reason="exited' in line else self.last_stop
                    line, self.source_frame = self.breakpoints.stopped(line)
                elif re.match(rb"^\d*\^running\b|^\*running\b", line):
                    self.stop = 0
                    self.source_frame = False
                # The server uses result= for -list-features.
                if (
                    re.match(rb"^\d*\^done,result=\[", line)
                    and b'"thread-info"' in line
                ):
                    line = line.replace(b",result=", b",features=", 1)
                self.emit(line)
        except BrokenPipeError:
            pass
        finally:
            self.startup_finished.set()
            self.replies.put(None)

    def forward_commands(self, source):
        try:
            with source, self.remote.stdin:
                self.startup_finished.wait()
                if not self.ready:
                    return
                for line in source:
                    request = line.lstrip(b"0123456789")
                    command = request.split(maxsplit=1)
                    if command:
                        if command[0] in COMMANDS:
                            reply = self.breakpoints.reply(request)
                            if reply is not None:
                                token = line[: len(line) - len(request)]
                                self.emit(token + reply + b"\n(gdb)\n")
                                continue
                        if command[0] in self.symbol_commands and self.symbol_reply(line):
                            continue
                    self.send(line)
        except (BrokenPipeError, OSError):
            pass

    def send(self, line):
        self.remote.stdin.write(line)
        self.remote.stdin.flush()

    def remote_reply(self, command):
        self.send(QUERY_TOKEN + command.rstrip() + b"\n")
        try:
            result = self.replies.get(timeout=30)
        except Empty as error:
            raise RuntimeError("Timed out waiting for the VM debugger") from error
        if result is None:
            raise RuntimeError("The VM debugger disconnected")
        return result[len(QUERY_TOKEN) :].rstrip()

    def line_addresses(self, source, line):
        file = json.dumps(source.as_posix(), ensure_ascii=False).encode("utf-8")
        reply = self.symbol_response(
            b"-fetor-line-addresses " + file + b" " + str(line).encode() + b"\n"
        )
        if reply is None:
            raise RuntimeError("Source breakpoints need fetor-inspect and fetor_debug")
        if reply.startswith(b"^error,msg="):
            raise RuntimeError(json.loads(reply.removeprefix(b"^error,msg=")))
        if not reply.startswith(b"^done,fullname="):
            raise RuntimeError("FETOR inspector did not return instruction addresses")
        file, _, addresses = reply.removeprefix(b"^done,fullname=").rpartition(
            b",addresses="
        )
        return Path(json.loads(file)), tuple(int(pc, 16) for pc in json.loads(addresses))

    def symbol_response(self, line):
        symbols = self.symbols
        if symbols is None or symbols.poll() is not None:
            return None
        try:
            frame = b"fed " if self.source_frame else b""
            symbols.stdin.write(str(self.stop).encode() + b" " + frame + line)
            symbols.stdin.flush()
            for reply in symbols.stdout:
                if not reply.startswith(b"?"):
                    return None if reply.strip() == b"." else reply.rstrip()
                symbols.stdin.write(self.remote_reply(reply[1:]) + b"\n")
                symbols.stdin.flush()
        except (BrokenPipeError, RuntimeError):
            if symbols.poll() is None:
                symbols.kill()
        return None

    def symbol_reply(self, line):
        reply = self.symbol_response(line)
        if reply is None:
            return False
        self.emit(reply + b"\n(gdb)\n")
        return True

    def close(self):
        if self.symbols is not None:
            if self.symbols.poll() is None:
                self.symbols.kill()
            self.symbols.wait()
        self.reader.join()
        self.remote.stdout.close()
