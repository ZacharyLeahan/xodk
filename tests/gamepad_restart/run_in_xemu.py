#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The gamepad restart test in xemu: xemu runs as a console (tests/common/xemu_console.py, offscreen) with the virtual
pad `xodk xemu start` makes, the test title is sent with `xodk deploy --no-wait`, A is pressed every 2 s from its first
message box on, and its debug output is read from the debugger's log until its done line. Needs Linux with /dev/uinput
writable. The
title's PASS and FAIL lines are printed indented and count as one check of this script, which prints
"gamepad_restart_xemu: PASS/FAIL ..." and "gamepad_restart_xemu: done, N passed, M failed".

    python3 -I tests/gamepad_restart/run_in_xemu.py [--debug] [--bios B --debugger XOS ...]
--debug builds and runs the debug build (XODK_DEBUG=yes). The prepare options name OXOS's files (default OXOS's release
build; tests/common/xemu_console.py)."""

import argparse
import os
import pathlib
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

results = []


def check(condition, what):
    results.append(condition)
    print(f"gamepad_restart_xemu: {'PASS' if condition else 'FAIL'} {what}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--debug", action="store_true", help="build and run the debug build")
    for name, default in xemu_console.DEFAULTS.items():
        parser.add_argument("--" + name.replace("_", "-"), default=str(default))
    arguments = parser.parse_args()
    settings = ["XODK_DEBUG=yes"] if arguments.debug else []
    built = subprocess.run(["make", "-C", str(HERE), f"-j{os.cpu_count()}", *settings], capture_output=True, text=True, timeout=900)
    if built.returncode != 0:
        print("gamepad_restart_xemu: FAIL the build", built.stdout[-2000:], built.stderr[-2000:], flush=True)
        return 1
    xbox_dir = subprocess.run(["make", "-s", "-C", str(HERE), *settings, "print-xbox-dir"], capture_output=True, text=True,
                              timeout=120).stdout.strip().splitlines()[-1]
    work = pathlib.Path(tempfile.mkdtemp(prefix="xodk_gamepad_restart_"))
    log = None
    try:
        xemu_console.prepare(work, arguments.bios, arguments.debugger, arguments.launcher_xbe, arguments.base_disk)
        status = xemu_console.start(work)
        log = DebuggerLog(status["discoveryAddresses"][1])
        result = subprocess.run([sys.executable, "-I", str(TOOL), "deploy", xbox_dir, "--name", "gamepad_restart", "--console",
                                 status["xodk.consoleAddress"], "--ftp", status["xodk.ftpAddress"], "--active-address",
                                 status["xodk.ftpActiveAddress"], "--no-wait", "--timeout", "150"], capture_output=True, text=True, timeout=200)
        output = (result.stdout + result.stderr).strip()
        check(result.returncode == 0, f"deploy ({output.splitlines()[-1] if output else ''})")
        done = log.wait_for("gamepad_restart: message box 1", 90)
        deadline = time.monotonic() + 40
        while done and not log.lines("gamepad_restart: done") and time.monotonic() < deadline:
            subprocess.run([sys.executable, "-I", str(TOOL), "pad", "--xemu", str(work), "press", "A", "0.3"], capture_output=True, timeout=30)
            time.sleep(2)
        done = bool(log.lines("gamepad_restart: done"))
        check(done, "the title's checks ended" + (f" ({log.dropped} bytes of the log lost)" if log.dropped and not done else ""))
        print("\n".join("    " + line for line in log.lines("gamepad_restart: ")), flush=True)
        check(done and not log.lines("gamepad_restart: FAIL") and bool(log.lines("gamepad_restart: PASS")), "the title's checks passed")
    finally:
        if log:
            log.stop()
        xemu_console.stop(work)
        subprocess.run(["rm", "-rf", str(work)], timeout=60)
    failed = results.count(False)
    print(f"gamepad_restart_xemu: done, {len(results) - failed} passed, {failed} failed", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
