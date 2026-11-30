"""Keep RemoteTasks MI streaming and answer symbol queries through fetor-inspect."""

import os
from pathlib import Path
from queue import Empty, Queue
import re
import subprocess
import sys
from threading import Lock, Thread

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


class MiBridge:
    def __init__(self, remote, binary, root):
        self.remote = remote
        self.replies = Queue()
        self.output_lock = Lock()
        self.stop = self.last_stop = 0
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
                if line.startswith(QUERY_TOKEN + b"^"):
                    self.replies.put(line)
                    continue
                if line.startswith(b"*stopped"):
                    self.last_stop += 1
                    self.stop = 0 if b'reason="exited' in line else self.last_stop
                elif re.match(rb"^\d*\^running\b|^\*running\b", line):
                    self.stop = 0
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
            self.replies.put(None)

    def forward_commands(self, source):
        try:
            with source, self.remote.stdin:
                for line in source:
                    command = line.lstrip(b"0123456789").split(maxsplit=1)
                    if (
                        command
                        and command[0] in SYMBOL_COMMANDS
                        and self.symbol_reply(line)
                    ):
                        continue
                    self.send(line)
        except (BrokenPipeError, OSError):
            pass

    def send(self, line):
        self.remote.stdin.write(line)
        self.remote.stdin.flush()

    def symbol_reply(self, line):
        symbols = self.symbols
        if symbols is None or symbols.poll() is not None:
            return False
        try:
            symbols.stdin.write(str(self.stop).encode() + b" " + line)
            symbols.stdin.flush()
            for reply in symbols.stdout:
                if not reply.startswith(b"?"):
                    if reply.strip() == b".":
                        return False
                    self.emit(reply + b"(gdb)\n")
                    return True
                self.send(QUERY_TOKEN + reply[1:])
                result = self.replies.get(timeout=30)
                if result is None:
                    return False
                symbols.stdin.write(result)
                symbols.stdin.flush()
        except (BrokenPipeError, Empty):
            if symbols.poll() is None:
                symbols.kill()
        return False

    def close(self):
        if self.symbols is not None:
            if self.symbols.poll() is None:
                self.symbols.kill()
            self.symbols.wait()
        self.reader.join()
        self.remote.stdout.close()
