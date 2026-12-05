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
import time

from mi_bridge import MiBridge

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/vm"
TIMEOUT, POLL, STARTUP, ASSEMBLY = 30, 2, 45, 120
GUID = r"[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}"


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
        try:
            result = subprocess.run(
                self.command + list(map(str, args)),
                cwd=ROOT,
                env=self.env,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                timeout=timeout,
                text=True,
                encoding="utf-8",
                errors="replace",
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
        except subprocess.TimeoutExpired:
            raise TimeoutError(
                f"RemoteTasks request timed out after {timeout}s"
            ) from None
        text = result.stdout + result.stderr
        self.log(text.strip())
        return result.returncode, text

    def state(self, task):
        code, text = self.request("-g", task)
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

    def error(self, task, result="stderr.txt"):
        try:
            _, text = self.request("-g", task, "-r", result, "-q")
        except (OSError, TimeoutError) as error:
            text = str(error)
        (OUT / "last-run-stderr.txt").write_text(text, "utf-8")
        return text.strip()

    def assemble(self, listing, libraries=()):
        listing = listing.resolve(strict=True)
        if listing.suffix != ".asm":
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
        self.tell("Assembling " + ", ".join(path.name for path in paths))
        code, text = self.request(
            "-w",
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
            timeout=ASSEMBLY,
        )
        task = re.search(GUID, text)
        if not task:
            raise RuntimeError("Assembly could not start: " + text.strip())
        if code:
            raise RuntimeError("Assembly failed: " + self.error(task[0], "stdout.txt"))
        download = OUT / "current.ptptb.download"
        download.unlink(missing_ok=True)
        try:
            code, text = self.request(
                "-g", task[0], "-r", "out.ptptb", "-q", "-o", download
            )
            if code or not download.is_file() or not download.stat().st_size:
                raise RuntimeError("Binary download failed: " + text.strip())
            download.replace(OUT / "current.ptptb")
        finally:
            download.unlink(missing_ok=True)
        return OUT / "current.ptptb"

    def run(self, binary, debug=False, input_file=None, *, gdb_compat=False):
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
            "-w",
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
                bridge = MiBridge(process, binary, ROOT)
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
        if args.action == "assemble" or file.suffix == ".asm":
            file = remote.assemble(file, args.library)
        elif args.library:
            parser.error("--library requires an ASM listing")
        if args.action != "assemble":
            remote.run(
                file,
                debug=args.action == "debug",
                input_file=args.input,
                gdb_compat=gdb_compat,
            )
        return 0
    except (OSError, ValueError, RuntimeError) as error:
        print(f"\n[FETOR] {error}", file=sys.stderr, flush=True)
        return 1
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
