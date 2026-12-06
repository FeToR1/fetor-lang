"""Map one editor breakpoint to its instruction addresses in RemoteTasks."""

from dataclasses import dataclass, replace
import json
from pathlib import Path
import re

COMMANDS = {
    b"-break-insert",
    b"-break-delete",
    b"-break-enable",
    b"-break-disable",
    b"-break-info",
    b"-break-list",
    b"-break-condition",
    b"-break-after",
}
_STRING = rb'"(?:[^"\\]|\\.)*"'
_TUPLE = rb'\{(?:[^{}"]|' + _STRING + rb")*\}"
_NUMBER = rb'\bnumber="\d+"'
_FRAME_START = rb"(,frame=\{)"


def quote(text):
    return json.dumps(text, ensure_ascii=False).encode("utf-8")


def value(record, key):
    field = re.search(rb"\b" + key + rb'="([^"\\]*)"', record)
    return field[1] if field else b""


def address(record):
    text = value(record, b"addr")
    return int(text, 16) if re.fullmatch(rb"0[xX][a-fA-F0-9]+", text) else None


def is_trap(record):
    return (
        value(record, b"reason") == b"signal-received"
        and value(record, b"signal-name") == b"SIGTRAP"
    )


@dataclass(frozen=True)
class Point:
    addresses: tuple[int, ...]
    enabled: bool
    source: Path | None = None
    line: int = 0
    native: bytes = b""


class Breakpoints:
    def __init__(self, request, lookup):
        self.request = request
        self.lookup = lookup
        self.points = {}
        self.remote_ids = {}
        # RemoteTasks uses table indices. Keep them separate from editor IDs.
        self.next_id = 1000000

    def call(self, command):
        reply = self.request(command)
        if not reply.startswith(b"^done"):
            message = value(reply, b"msg").decode("utf-8", errors="replace")
            raise RuntimeError(message or "RemoteTasks breakpoint command failed")
        return reply

    def table(self):
        points = {}
        for row in re.findall(_TUPLE, self.call(b"-break-list")):
            pc = address(row)
            index = value(row, b"number")
            if pc is not None and index.isdigit():
                points.setdefault(pc, []).append(
                    (index, value(row, b"enabled") != b"n")
                )
        self.remote_ids = {
            index: pc for pc, rows in points.items() for index, _ in rows
        }
        return points

    def sync(self, addresses, points):
        table = self.table()
        for pc in sorted(addresses):
            owners = [point for point in points.values() if pc in point.addresses]
            rows = table.get(pc, [])
            if not owners:
                # Deleting a row can renumber the remaining points.
                for index, _ in sorted(rows, key=lambda row: int(row[0]), reverse=True):
                    self.call(b"-break-delete " + index)
                if rows:
                    table = self.table()
                continue
            if not rows:
                self.call(b"-break-insert " + hex(pc).encode())
                table = self.table()
                rows = table.get(pc, [])
                if not rows:
                    raise RuntimeError("The VM did not report the inserted breakpoint")
            enabled = any(point.enabled for point in owners)
            operation = b"-break-enable " if enabled else b"-break-disable "
            for index, active in rows:
                if active != enabled:
                    self.call(operation + index)

    def update(self, addresses, points):
        try:
            self.sync(addresses, points)
        except RuntimeError as error:
            try:
                self.sync(addresses, self.points)
            except RuntimeError as recovery_error:
                raise RuntimeError(
                    f"{error}. Restoring breakpoints failed: {recovery_error}"
                )
            raise
        self.points = points

    @staticmethod
    def source_fields(point):
        return (
            b",file="
            + quote(point.source.name)
            + b",fullname="
            + quote(point.source.as_posix())
            + b',line="'
            + str(point.line).encode()
            + b'"'
        )

    def describe(self, number, point):
        if point.native:
            state = b"y" if point.enabled else b"n"
            body = re.sub(_NUMBER, b'number="' + number + b'"', point.native, count=1)
            if not value(body, b"type"):
                body = b'{type="breakpoint",' + body[1:]
            # cppdbg needs a full source location to bind a line breakpoint.
            file = re.search(rb"\bfile=(" + _STRING + rb")", body)
            if file and not re.search(rb"\bfullname=" + _STRING, body):
                body = body[:-1] + b",fullname=" + file[1] + b"}"
            return re.sub(
                rb'\benabled="[yn]"', b'enabled="' + state + b'"', body, count=1
            )

        enabled = b"y" if point.enabled else b"n"

        def location(id_, pc):
            return (
                b'number="'
                + id_
                + b'",enabled="'
                + enabled
                + b'",addr='
                + quote(hex(pc))
            )

        fields = self.source_fields(point)
        attributes = b'type="breakpoint",disp="keep",'
        details = b',thread-groups=["i1"],times="0"'
        if len(point.addresses) == 1:
            return (
                b"{"
                + attributes
                + location(number, point.addresses[0])
                + fields
                + details
                + b"}"
            )
        locations = [
            b"{"
            + location(number + b"." + str(i).encode(), pc)
            + fields
            + details
            + b"}"
            for i, pc in enumerate(point.addresses, 1)
        ]
        return (
            b"{"
            + attributes
            + b'number="'
            + number
            + b'",enabled="'
            + enabled
            + b'",addr="<MULTIPLE>"'
            + fields
            + details
            + b",locations=["
            + b",".join(locations)
            + b"]}"
        )

    def describe_table(self, numbers):
        rows = [
            b"bkpt=" + self.describe(number, self.points[number]) for number in numbers
        ]
        return (
            b'^done,BreakpointTable={nr_rows="'
            + str(len(rows)).encode()
            + b'",nr_cols="8",body=['
            + b",".join(rows)
            + b"]}"
        )

    def insert(self, command, arguments):
        args = re.findall(_STRING + rb"|\S+", arguments)
        if not args:
            return None
        if self.lookup is not None and re.search(
            rb'\.fed:[0-9]+"?$', args[-1], re.IGNORECASE
        ):
            location = (
                json.loads(args[-1]) if args[-1].startswith(b'"') else args[-1].decode()
            )
            path, _, line = location.rpartition(":")
            if any(arg not in (b"-f", b"-d", b"--") for arg in args[:-1]):
                raise RuntimeError(
                    "Only ordinary line breakpoints are supported in .fed files"
                )
            source, pc_list = self.lookup(Path(path.replace("\\", "/")), int(line))
            point = Point(pc_list, b"-d" not in args[:-1], source, int(line))
        else:
            # cppdbg uses GDB's *address spelling. The VM expects a number.
            location = args[-1].strip(b'"')
            if re.fullmatch(rb"\*0[xX][a-fA-F0-9]+", location):
                command = b" ".join((b"-break-insert", *args[:-1], location[1:]))
            reply = self.request(command)
            match = re.search(rb"\bbkpt=(" + _TUPLE + rb")", reply)
            pc = address(match[1]) if match else None
            if pc is None or not value(match[1], b"number").isdigit():
                return reply
            point = Point(
                (pc,),
                b"-d" not in args[:-1] and value(match[1], b"enabled") != b"n",
                native=match[1],
            )

        number = str(self.next_id).encode()
        self.update(point.addresses, self.points | {number: point})
        self.next_id += 1
        return b"^done,bkpt=" + self.describe(number, point)

    def reply(self, command):
        operation, _, arguments = command.strip().partition(b" ")
        try:
            if operation == b"-break-insert":
                return self.insert(command.strip(), arguments)
            if operation == b"-break-list":
                return self.describe_table(self.points)
            numbers = arguments.split()
            if not numbers:
                return None
            if operation == b"-break-info":
                if len(numbers) != 1 or numbers[0] not in self.points:
                    return None
                return self.describe_table(numbers)
            if operation in (b"-break-condition", b"-break-after"):
                point = self.points.get(numbers[0])
                if not point:
                    return None
                if point.source is not None:
                    raise RuntimeError(
                        "Conditions and hit counts are unsupported on .fed breakpoints"
                    )
                index = self.table()[point.addresses[0]][0][0]
                tail = arguments.split(maxsplit=1)
                return self.request(b" ".join([operation, index, *tail[1:]]))
            if any(number not in self.points for number in numbers):
                return None
            addresses = set()
            points = self.points.copy()
            for number in numbers:
                point = points[number]
                addresses.update(point.addresses)
                if operation == b"-break-delete":
                    del points[number]
                else:
                    points[number] = replace(
                        point, enabled=operation == b"-break-enable"
                    )
            self.update(addresses, points)
            return b"^done"
        except (RuntimeError, ValueError, KeyError) as error:
            return b"^error,msg=" + quote(str(error))

    def stopped(self, line):
        trap = is_trap(line)
        if not trap and value(line, b"reason") != b"breakpoint-hit":
            return line, False
        pc = address(line)
        if pc is None:
            pc = self.remote_ids.get(value(line, b"bkptno"))
        hits = [
            (number, point)
            for number, point in self.points.items()
            if point.enabled and pc in point.addresses
        ]
        if not hits:
            return line, False
        if trap:
            line = line.replace(
                b'reason="signal-received"', b'reason="breakpoint-hit"', 1
            )
        number, point = next(
            (hit for hit in hits if hit[1].source is not None), hits[0]
        )
        field = b'bkptno="' + number + b'"'
        line, replaced = re.subn(rb'\bbkptno="[^"]*"', field, line, count=1)
        if not replaced:
            line = line.rstrip() + b"," + field + b"\n"
        if point.source is None:
            return line, False
        # Strip the assembler location from this stop. The stack query also
        # asks fetor-inspect for the source position of the top frame.
        match = re.search(_FRAME_START, line)
        if match:
            rest = re.sub(
                rb",(?:file|fullname|line)=" + _STRING,
                b"",
                line[match.end() :],
                count=3,
            )
            fields = self.source_fields(point)[1:]
            separator = b"" if rest.startswith(b"}") else b","
            line = line[: match.end()] + fields + separator + rest
        return line, True
