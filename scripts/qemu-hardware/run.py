#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Drive the UEFI Shell through its emulated USB keyboard and mouse via QMP."""
import errno
import json
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time


def run(argv):
    with tempfile.TemporaryDirectory(prefix="oppo-qmp-") as temp:
        sockpath = str(Path(temp, "qmp"))
        with open("result.txt", "w") as log, subprocess.Popen(
            [*argv, "-qmp", f"unix:{sockpath},server=on,wait=off"],
            stdout=log, stderr=subprocess.STDOUT,
        ) as proc:
            deadline = time.monotonic() + 120

            def wait_for(ready):
                while not ready():
                    if proc.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError("Guest stopped or timed out: " + Path("result.txt").read_text())
                    time.sleep(0.05)

            def contains(file, text):
                path = Path(file)
                try:
                    return text in path.read_bytes()
                except FileNotFoundError:
                    return False
                except OSError as exc:
                    # A growing log on WSL DrvFs can briefly return ENODATA.
                    if exc.errno != errno.ENODATA:
                        raise
                    return False

            try:
                wait_for(lambda: Path(sockpath).exists())
                with socket.socket(socket.AF_UNIX) as sock:
                    sock.settimeout(5)
                    sock.connect(sockpath)
                    with sock.makefile("rwb", buffering=0) as stream:
                        if "QMP" not in json.loads(stream.readline()):
                            raise RuntimeError("Missing QMP greeting")

                        def command(name, **args):
                            stream.write(json.dumps({"execute": name, "arguments": args}).encode() + b"\n")
                            while True:
                                msg = json.loads(stream.readline())
                                if "error" in msg:
                                    raise RuntimeError(msg["error"])
                                if "return" in msg:
                                    return

                        command("qmp_capabilities")
                        wait_for(lambda: contains("uefi.log", b"Shell>"))
                        # Type fs0:\go.nsh through USB rather than feeding the serial console.
                        keys = [["f"], ["s"], ["0"], ["shift", "semicolon"], ["backslash"],
                                ["g"], ["o"], ["dot"], ["n"], ["s"], ["h"], ["ret"]]
                        for chord in keys:
                            command("send-key", keys=[{"type": "qcode", "data": k} for k in chord],
                                    **{"hold-time": 60})
                            time.sleep(0.14)
                        wait_for(lambda: contains("result.txt", b"WAIT USB mouse"))
                        for _ in range(40):
                            if proc.poll() is not None or contains("result.txt", b"PASS USB keyboard"):
                                break
                            command("input-send-event", events=[
                                {"type": "rel", "data": {"axis": "x", "value": 12}}])
                            time.sleep(0.1)
                if proc.wait(timeout=max(1, deadline-time.monotonic())) != 0:
                    raise RuntimeError(Path("result.txt").read_text())
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
    result = Path("result.txt").read_text()
    print(result, end="")
    if "PASS ExitBootServices" not in result:
        raise RuntimeError("Final guest checkpoint missing")


if __name__ == "__main__":
    run(sys.argv[1:])
