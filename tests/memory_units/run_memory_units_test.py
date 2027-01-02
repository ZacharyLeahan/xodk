#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The memory unit test in xemu: xemu runs as a console (tests/common/xemu_console.py, offscreen), a unit image made by
make_unit_image.py is plugged into front port 2 over QMP as a USB mass-storage device (as xemu plugs in its own memory
units, the same device on a controller's hub), and the test title is sent with `xodk deploy --no-wait`. The title's debug
output is read from the debugger's log until "memory_units: done"; its PASS and FAIL lines, printed indented, count as
one check of this script, which prints "memory_units_xemu: PASS/FAIL ..." and "memory_units_xemu: done, N passed, M failed".
When the title asks for it, the unit is pulled out while its file is read, and an unformatted one is plugged in. At the
end what the title wrote is read from both images with a FATX reader of this script's own.
The unit's controller slot (A or B) is not seen here: that needs a unit in a real controller.

    python3 -I tests/memory_units/run_memory_units_test.py [--make-argument ARG ...] [--bios B --debugger XOS ...]
The prepare options name OXOS's files (default OXOS's release build; tests/common/xemu_console.py)."""

import argparse
import pathlib
import re
import struct
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
XODK = HERE.parent.parent
TOOL = XODK / "tools" / "xodk" / "xodk.py"
sys.path.insert(0, str(XODK / "tests" / "common"))
import xemu_console  # noqa: E402
from debugger_log import DebuggerLog  # noqa: E402
sys.path.insert(0, str(HERE))
import make_unit_image  # noqa: E402
sys.path.insert(0, str(TOOL.parent))
import xodk  # noqa: E402  (XODK's own tool: its QMP helper)

# Front port 2 in xemu: port 4 of the hub xemu keeps on the controller's root port 1.
FRONT_PORT_2 = "1.4"
UNIT_BYTES = 8 * 1024 * 1024
# What tests/memory_units/main.cpp writes.
WRITTEN_BYTES = 300 * 1000
UNIT_NAME = "Prüfung 1"
results = []


def check(condition, what):
    results.append(condition)
    print(f"memory_units_xemu: {'PASS' if condition else 'FAIL'} {what}", flush=True)


def read_volume(image):
    """The files of a FATX image with 16-bit clusters, by path, and the volume's name (None: the field was never written)."""
    data = image.read_bytes()
    magic, _, cluster_sectors, top = struct.unpack_from("<4sIII", data)
    if magic != b"FATX":
        return {}, None
    cluster_bytes = cluster_sectors * 4096
    table_bytes = ((len(data) // cluster_bytes + 1) * 2 + 4095) // 4096 * 4096
    files = {}

    def chain(cluster):
        content = b""
        while 0 < cluster < 0xFFF0 and len(content) <= len(data):
            start = 4096 + table_bytes + (cluster - 1) * cluster_bytes
            content += data[start:start + cluster_bytes]
            cluster = struct.unpack_from("<H", data, 4096 + cluster * 2)[0]
        return content

    def walk(folder, cluster):
        content = chain(cluster)
        for offset in range(0, len(content), 64):
            length, attributes, name, first, size = struct.unpack_from("<BB42sII", content, offset)
            if length in (0x00, 0xFF):
                break
            if length == 0xE5:
                continue
            path = folder + "\\" + name[:length].decode("ascii")
            if attributes & 0x10:
                walk(path, first)
            else:
                files[path] = chain(first)[:size] if size else b""

    walk("", top)
    field = data[0x10:0x50]
    return files, None if field[:2] == b"\xff\xff" else field.decode("utf-16-le").split("\0")[0]


def plug_in(socket, name, image):
    """Plugs image into front port 2 as a unit called name; what the monitor answered."""
    return " / ".join(answer.strip() for answer in xodk.qmp_commands(socket, [
        f"drive_add 0 if=none,id={name}_drive,format=raw,file={image}", f"device_add usb-storage,drive={name}_drive,id={name},port={FRONT_PORT_2}"]))


def count_flushes(socket, name):
    """How often the unit called name was told to write its cache out (SYNCHRONIZE CACHE), as xemu counts it."""
    statistics = xodk.qmp_commands(socket, ["info blockstats"])[0]
    lines = [line for line in statistics.splitlines() if line.startswith(f"{name}_drive")]
    found = re.search(r"flush_operations=(\d+)", lines[0]) if lines else None
    return int(found.group(1)) if found else None


def check_images(image, blank):
    files, name = read_volume(image)
    pattern = make_unit_image.pattern(1048576)
    check(files.get("\\written.bin") == pattern[:WRITTEN_BYTES], "the written file is in the unit's image")
    check(files.get("\\OMOS\\BIOS\\test 1m.bin") == pattern, "the file that was there is whole")
    check("\\new.bin" not in files and "\\old.bin" not in files, "the deleted file is gone")
    saves = [path for path in files if path.endswith("\\progress.bin")]
    check(len(saves) == 1 and saves[0].count("\\") == 3 and files[saves[0]] == pattern[:20000], f"the save's file ({saves})")
    check(name == UNIT_NAME, f"the unit's name ({name})")
    files, name = read_volume(blank)
    check(files.get("\\first.bin") == pattern[:WRITTEN_BYTES], f"the formatted unit's file ({sorted(files)})")
    check(not name, f"the formatted unit has no name ({name})")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--make-argument", action="append", default=[], help="another argument for the title's make, repeatable")
    for name, default in xemu_console.DEFAULTS.items():
        parser.add_argument("--" + name.replace("_", "-"), default=str(default))
    arguments = parser.parse_args()
    built = subprocess.run(["make", "-C", str(HERE), "-j8", *arguments.make_argument], capture_output=True, text=True, timeout=900)
    if built.returncode != 0:
        print("memory_units_xemu: FAIL the build", built.stdout[-2000:], built.stderr[-2000:], flush=True)
        return 1
    xbox_dir = subprocess.run(["make", "-s", "-C", str(HERE), "print-xbox-dir", *arguments.make_argument], capture_output=True, text=True,
                              timeout=120).stdout.strip().splitlines()[-1]
    work = pathlib.Path(tempfile.mkdtemp(prefix="xodk_memory_units_"))
    log = None
    try:
        image = work / "memory_unit.img"
        subprocess.run([sys.executable, "-I", str(HERE / "make_unit_image.py"), str(image)], check=True, timeout=60)
        xemu_console.prepare(work, arguments.bios, arguments.debugger, arguments.launcher_xbe, arguments.base_disk)
        status = xemu_console.start(work)
        blank = work / "blank_unit.img"
        blank.write_bytes(b"\xff" * UNIT_BYTES)
        socket = str(work / "run" / "qmp.sock")
        # xemu's hub exists only once the machine runs: the unit is plugged in then, as xemu plugs in its own.
        answer = plug_in(socket, "memory_unit", image)
        check("rror" not in answer, f"the unit plugged in over QMP ({answer})")
        flushes = count_flushes(socket, "memory_unit")
        check(flushes == 0, f"no cache flush before the title runs ({flushes})")
        log = DebuggerLog(status["discoveryAddresses"][1])
        result = subprocess.run([sys.executable, "-I", str(TOOL), "deploy", xbox_dir, "--name", "memory_units", "--console", status["xodk.consoleAddress"],
                                 "--ftp", status["xodk.ftpAddress"], "--active-address", status["xodk.ftpActiveAddress"], "--no-wait", "--timeout", "150"],
                                capture_output=True, text=True, timeout=200)
        output = (result.stdout + result.stderr).strip()
        check(result.returncode == 0, f"deploy ({output.splitlines()[-1] if output else ''})")
        if log.wait_for("memory_units: pull the unit", 90):
            flushes = count_flushes(socket, "memory_unit")
            check(flushes == 1, f"unmounting the written unit flushed its cache, once ({flushes})")
            answer = xodk.qmp_commands(socket, ["device_del memory_unit"])[0].strip()
            check("rror" not in answer, f"the unit pulled out ({answer})")
            if log.wait_for("memory_units: plug in an unformatted unit", 60):
                answer = plug_in(socket, "blank_unit", blank)
                check("rror" not in answer, f"the unformatted unit plugged in ({answer})")
                if log.wait_for("memory_units: pull the unit while", 60):
                    flushes = count_flushes(socket, "blank_unit")
                    check(flushes == 2, f"formatting and unmounting each flushed the unit's cache ({flushes})")
                    time.sleep(1)
                    answer = xodk.qmp_commands(socket, ["device_del blank_unit"])[0].strip()
                    check("rror" not in answer, f"the unit pulled out during a write ({answer})")
        done = log.wait_for("memory_units: done", 120)
        check(done, "the title's checks ended" + (f" ({log.dropped} bytes of the log lost)" if log.dropped and not done else ""))
        print("\n".join("    " + line for line in log.lines("memory_units: ")), flush=True)
        check(done and not log.lines("memory_units: FAIL") and not log.lines("memory_units: SKIP") and bool(log.lines("memory_units: PASS")),
              "the title's checks passed, none skipped")
        xemu_console.stop(work)
        check_images(image, blank)
    finally:
        if log:
            log.stop()
        xemu_console.stop(work)
        subprocess.run(["rm", "-rf", str(work)], timeout=60)
    failed = results.count(False)
    print(f"memory_units_xemu: done, {len(results) - failed} passed, {failed} failed", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
