"""Assemble, run or debug Fetor VM programs through RemoteTasks (Python 3.10+)."""

import argparse
import codecs
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

from mi_bridge import MiBridge

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/vm"
TIMEOUT, POLL, STARTUP, ASSEMBLY = 30, 2, 45, 120
MI_STARTUP = 90
ASSEMBLY_QUERY = 10
GUID = r"[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}"


def compile_fed(source):
    compiler = ROOT / "build/bin" / ("fetor.exe" if os.name == "nt" else "fetor")
    if not compiler.is_file():
        raise RuntimeError("FETOR compiler is missing. Build it with make first.")
    OUT.mkdir(parents=True, exist_ok=True)
    listing = OUT / "current.fed.asm"
    io = ROOT / "vm/io.fed"
    sources = [source] if source == io else [source, io]
    print(f"[FETOR] Compiling {source}", file=sys.stderr, flush=True)
    code = subprocess.run(
        [str(compiler), "--asm", str(listing), *map(str, sources)], cwd=ROOT
    ).returncode
    if code:
        raise RuntimeError(f"Compilation failed (exit {code}): {source}")
    return listing


def decode_client_output(data):
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return data.decode("oem" if os.name == "nt" else "utf-8", errors="replace")


class Remote:
    def __init__(self):
        config = json.loads((ROOT / ".local/remotetasks.json").read_text("utf-8-sig"))
        self.command = config.get(
            "client",
            [str(ROOT / ".tools/RemoteTasks/Portable.RemoteTasks.Manager.exe")],
        )
        if (
            not isinstance(self.command, list)
            or not self.command
            or not all(isinstance(s, str) for s in self.command)
        ):
            raise RuntimeError(
                "RemoteTasks 'client' must be a nonempty JSON array of command arguments"
            )
        if (
            os.name != "nt"
            and len(self.command) == 1
            and self.command[0].endswith(".exe")
        ):
            if not shutil.which("mono"):
                raise RuntimeError(
                    "Install Mono or specify the RemoteTasks command in .local/remotetasks.json as 'client': [...]"
                )
            self.command.insert(0, "mono")
        self.command += [
            "-sslcfg",
            str(ROOT / ".tools/RemoteTasks/ssl-cfg.yaml"),
            "-sslv",
            "Tls12",
        ]
        self.env = dict(
            os.environ,
            Portable_RemoteTasks_Manager_Login=str(config["login"]),
            Portable_RemoteTasks_Manager_Password=str(config["password"]),
        )
        OUT.mkdir(parents=True, exist_ok=True)

    def log(self, text):
        with (OUT / "last-run-status.log").open("a", encoding="utf-8") as log:
            log.write(time.strftime("%Y-%m-%d %H:%M:%S ") + text + "\n")

    def tell(self, text):
        print("[FETOR] " + text, file=sys.stderr, flush=True)
        self.log(text)

    def request(self, *args, timeout=None):
        timeout = TIMEOUT if timeout is None else timeout
        operation = next(
            (flag for flag in ("-s", "-r", "-g", "-l") if flag in args), args[0]
        )
        started = time.monotonic()
        try:
            result = subprocess.run(
                self.command + list(map(str, args)),
                cwd=ROOT,
                env=self.env,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                timeout=timeout,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
        except subprocess.TimeoutExpired:
            self.log(
                f"RemoteTasks {operation} timed out after {time.monotonic() - started:.2f}s"
            )
            raise TimeoutError(
                f"RemoteTasks {operation} request timed out after {timeout:g}s"
            ) from None
        text = decode_client_output(result.stdout) + decode_client_output(result.stderr)
        self.log(
            f"RemoteTasks {operation} took {time.monotonic() - started:.2f}s "
            f"(exit {result.returncode})\n{text.strip()}"
        )
        return result.returncode, text

    def state(self, task, *, timeout=None):
        code, text = self.request("-g", task, timeout=timeout)
        state = re.search(r"(?m)^Task state:\s*(\w+)", text)
        if not state:
            raise ConnectionError(text.strip() or "Cannot read server status")
        return state[1], code

    def tasks(self, name, *, timeout=None):
        code, text = self.request("-l", "0..2", timeout=timeout)
        if code:
            raise ConnectionError(text.strip() or "Cannot reach RemoteTasks server")
        pattern = rf"(?ms)^\d+: task {re.escape(name)} id ({GUID})\s*\n(.*?)(?=^\d+: task |\Z)"
        return {
            task: (
                re.search(r"State:\s*(\w+)", detail)[1],
                int(re.search(r"Exit code:\s*(-?\d+)", detail)[1]),
            )
            for task, detail in re.findall(pattern, text)
        }

    def error(self, task, result="stderr.txt", *, timeout=None):
        try:
            _, text = self.request("-g", task, "-r", result, "-q", timeout=timeout)
        except (OSError, TimeoutError) as error:
            text = str(error)
        (OUT / "last-run-stderr.txt").write_text(text, "utf-8")
        return text.strip()

    def assemble(self, listing, libraries=()):
        listing = listing.resolve(strict=True)
        if listing.suffix.lower() != ".asm":
            raise RuntimeError("Open an .asm file before starting the VM")
        paths = {listing: None}
        with listing.open("rb") as source:
            for index, line in enumerate(source):
                if index == 0:
                    line = line.removeprefix(codecs.BOM_UTF8)
                prefix = b"; fetor-library "
                if not line.startswith(prefix):
                    break
                (name,) = shlex.split(line.removeprefix(prefix).decode("utf-8"))
                paths[(listing.parent / name).resolve(strict=True)] = None
        for library in libraries:
            paths[library.resolve(strict=True)] = None
        for path in paths:
            if path.suffix.lower() != ".asm" or not path.is_file() or "," in str(path):
                raise RuntimeError(f"Invalid ASM listing path: {path}")
        self.tell("Submitting assembly for " + ", ".join(path.name for path in paths))
        code, text = self.request(
            "-id",
            "-q",
            "-s",
            "AssembleDebug",
            "sourcesDir",
            listing.parent,
            "definitionFile",
            ROOT / "vm/fetor.target.pdsl",
            "archName",
            "Fetor",
            "asmListing",
            ",".join(map(str, paths)),
        )
        task = re.search(GUID, text)
        if code or not task:
            raise RuntimeError("Assembly could not start: " + text.strip())
        task = task[0]
        self.tell(f"Assembly task {task} submitted")
        return self.collect_assembly(task)

    def collect_assembly(self, task):
        deadline = time.monotonic() + ASSEMBLY
        result = OUT / "current.ptptb"
        finished = False
        failure = ""
        with tempfile.TemporaryDirectory(dir=OUT, prefix="assembly-") as directory:
            download = Path(directory) / "out.ptptb"
            while (remaining := deadline - time.monotonic()) > 0:
                try:
                    if not finished:
                        state, code = self.state(
                            task, timeout=min(ASSEMBLY_QUERY, remaining)
                        )
                        failure = ""
                        if state not in ("Starting", "Working"):
                            if state != "Finished" or code:
                                detail = self.error(
                                    task, "stdout.txt", timeout=ASSEMBLY_QUERY
                                )
                                raise RuntimeError(
                                    f"Assembly {task} failed ({state}, exit {code}): {detail}"
                                )
                            finished = True
                            self.tell(
                                f"Assembly {task} finished; downloading the binary"
                            )
                    if finished:
                        remaining = deadline - time.monotonic()
                        if remaining <= 0:
                            break
                        download.unlink(missing_ok=True)
                        code, text = self.request(
                            "-g",
                            task,
                            "-r",
                            "out.ptptb",
                            "-q",
                            "-o",
                            download,
                            timeout=min(TIMEOUT, remaining),
                        )
                        if code == 0 and download.is_file() and download.stat().st_size:
                            download.replace(result)
                            return result
                        failure = text.strip() or "RemoteTasks did not return a binary"
                except (ConnectionError, TimeoutError) as error:
                    failure = str(error)
                time.sleep(min(POLL, max(0, deadline - time.monotonic())))
        detail = f": {failure}" if failure else ""
        stage = "downloading the binary" if finished else "waiting for assembly"
        raise TimeoutError(f"Assembly {task} timed out while {stage}{detail}")

    def run(
        self,
        binary,
        debug=False,
        input_file=None,
        *,
        gdb_compat=False,
        source_breakpoints=False,
    ):
        binary = binary.resolve(strict=True)
        name = ("MachineDebugBinary" if debug else "ExecuteBinary") + (
            "WithInput" if input_file else "WithInteractiveInput"
        )
        if input_file is not None:
            input_file = input_file.resolve(strict=True)
            if not input_file.is_file():
                raise RuntimeError(f"Program input must be a file: {input_file}")
        for file in ("last-run-status.log", "last-run-stderr.txt", "last-run-id.txt"):
            (OUT / file).write_text("", "utf-8")
        self.tell("Connecting to RemoteTasks...")
        before = set(self.tasks(name, timeout=STARTUP))
        args = [
            "-il" if debug else "-ib",
            "-q",
            *([] if gdb_compat else ["-w"]),
            "-s",
            name,
            "definitionFile",
            str(ROOT / "vm/fetor.target.pdsl"),
            "archName",
            "Fetor",
            "binaryFileToRun",
            str(binary),
            "codeRamBankName",
            "Code",
            "ipRegStorageName",
            "PC",
            "finishMnemonicName",
            "hlt",
            "stdinRegStName",
            "IO",
            "stdoutRegStName",
            "IO",
        ]
        if input_file is not None:
            args += ["inputFile", str(input_file)]
        pipe = subprocess.PIPE if gdb_compat else None
        process = subprocess.Popen(
            self.command + args, cwd=ROOT, env=self.env, stdin=pipe, stdout=pipe
        )
        bridge = None
        task, failures, started, notice = None, 0, time.monotonic(), 30

        def discover():
            new = {
                key: value
                for key, value in self.tasks(name).items()
                if key not in before
            }
            if len(new) > 1:
                raise RuntimeError(
                    "Multiple concurrent remote launches; cannot safely identify this run"
                )
            return next(iter(new.items()), (None, (None, 0)))

        try:
            if gdb_compat:
                bridge = MiBridge(
                    process, binary, ROOT, source_breakpoints=source_breakpoints
                )
            while True:
                try:
                    code = process.wait(timeout=POLL)
                except subprocess.TimeoutExpired:
                    pass
                else:
                    if code:
                        if not task:
                            task, _ = discover()
                        detail = self.error(task) if task else ""
                        raise RuntimeError(
                            f"RemoteTasks client exited with {code}. {detail}"
                        )
                    return
                try:
                    if task:
                        state, code = self.state(task)
                    else:
                        task, (state, code) = discover()
                        if task:
                            (OUT / "last-run-id.txt").write_text(task, "utf-8")
                except (OSError, TimeoutError) as error:
                    failures += 1
                    self.tell(f"Server status unavailable ({failures}/2): {error}")
                    if failures >= 2:
                        raise ConnectionError(
                            f"Lost connection to RemoteTasks server; remote status unknown. Task: {task}"
                        ) from None
                    continue
                failures = 0
                if state and state not in ("Starting", "Working"):
                    if state != "Finished" or code:
                        raise RuntimeError(
                            f"Remote VM stopped ({state}, exit {code}): {self.error(task)}"
                        )
                    try:
                        process.wait(timeout=2)
                    except subprocess.TimeoutExpired:
                        self.tell("Remote program finished; closing the stalled client")
                    return
                elapsed = time.monotonic() - started
                if (not task or state == "Starting") and elapsed >= STARTUP:
                    raise TimeoutError("Timed out starting the remote VM")
                if bridge is not None and not bridge.ready and elapsed >= MI_STARTUP:
                    raise TimeoutError(
                        "RemoteTasks started the VM but sent no debugger prompt"
                    )
                if state and elapsed >= notice:
                    self.log(
                        f"Task {task} is active; it may be computing or waiting for input"
                    )
                    notice += 30
        finally:
            if process.poll() is None:
                process.kill()
            process.wait()
            if bridge is not None:
                bridge.close()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("assemble", "run", "debug"))
    parser.add_argument("file", nargs="?", type=Path)
    parser.add_argument("--input", type=Path, help="Read program input from a file")
    parser.add_argument("--kind", choices=("fed", "asm"))
    parser.add_argument("--source-breakpoints", action="store_true")
    parser.add_argument(
        "--library",
        type=Path,
        action="append",
        default=[],
        help="Add an ASM listing when assembling",
    )
    args, extra = parser.parse_known_args(argv)
    if extra and args.action != "debug":
        parser.error("unrecognized arguments: " + " ".join(extra))
    if args.input is not None and args.action == "assemble":
        parser.error("--input requires run or debug")
    try:
        if os.name == "nt":
            import ctypes

            ctypes.windll.kernel32.SetConsoleCP(65001)
            ctypes.windll.kernel32.SetConsoleOutputCP(65001)
        remote = Remote()
        file = args.file or OUT / "current.ptptb"
        gdb_compat = args.action == "debug" and "--interpreter=mi" in extra
        if args.action == "debug" and str(file).endswith(".ptptb --interpreter=mi"):
            # cppdbg can quote the binary path and the MI flag as one argument.
            file = Path(str(file).removesuffix(" --interpreter=mi"))
            gdb_compat = True
        suffix = file.suffix.lower()
        if args.kind and suffix != "." + args.kind:
            raise RuntimeError(f"Choose a .{args.kind} program: {file}")
        if suffix == ".fed":
            file = compile_fed(file.resolve(strict=True))
        if args.action == "assemble" or file.suffix.lower() == ".asm":
            file = remote.assemble(file, args.library)
        elif args.library:
            parser.error("--library requires an ASM listing")
        if args.action != "assemble":
            remote.run(
                file,
                debug=args.action == "debug",
                input_file=args.input,
                gdb_compat=gdb_compat,
                source_breakpoints=args.source_breakpoints,
            )
        return 0
    except (OSError, ValueError, RuntimeError) as error:
        print(f"\n[FETOR] {error}", file=sys.stderr, flush=True)
        return 1
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
