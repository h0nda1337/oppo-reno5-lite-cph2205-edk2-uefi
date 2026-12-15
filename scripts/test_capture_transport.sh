#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Diskless transport fixtures for the Linux init and the Python receiver.
set -euo pipefail
cd "$(dirname "$0")/.."
d=.build/trace-tests
mkdir -p "$d"
gcc -std=c11 -g -O1 -Wall -Wextra -Werror -fno-omit-frame-pointer \
  -fsanitize=address,undefined -no-pie scripts/test_ram_trace.c -o "$d/trace"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$d/trace"
arm=(aarch64-linux-gnu-gcc -std=c11 -O2 -Wall -Wextra -Werror -static)
"${arm[@]}" scripts/test_ram_trace.c -o "$d/trace-arm"
qemu-aarch64 "$d/trace-arm"
"${arm[@]}" scripts/test_capture_transport.c -o "$d/send-v1"
"${arm[@]}" -DOPPO_MEMORY_TRACE scripts/test_capture_transport.c scripts/ram_trace.c -o "$d/send-v2"
PYTHONPATH=scripts python3 -B - "$d" <<'PY'
import io
import subprocess
import sys
from pathlib import Path

from receive_diagnostic import receive

for version in (1, 2):
    binary = Path(sys.argv[1]) / ('send-v' + str(version))
    output = subprocess.check_output(['qemu-aarch64', binary], timeout=45)
    stream = io.BytesIO(output)
    received, battery = receive(stream, trace_memory=version == 2)
    assert battery == 82 and not stream.read() and not received['framebuffer.json']
    for name in ('runtime.dtb', 'iomem.txt'):
        assert received[name] == bytes(range(256)) * 48
    if version == 2:
        assert received['ram-trace.txt'] == bytes(range(256)) * 4096
        assert received['meminfo.txt'] == received['iomem.txt']
    print('ARM64 sender and host decoder passed, protocol', version)
PY
