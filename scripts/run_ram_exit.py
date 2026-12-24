#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Trace the synthetic AUDIT map from the EFI loader to the running guest kernel."""
import argparse
import json
from pathlib import Path
import tempfile

from ram_virt_checks import require
import ram_exit_checks as checks
import run_ram_tables as tables
import run_ram_virt as v
import run_ram_watch as w

SOURCE = w.SOURCE.with_name('ram-exit-watch.c')
BASE = w.REF.with_name('ram-tables-2026-12-24.json')


def run(media, header):
    require(v.ROOT in v.OUT.resolve().parents, 'Virtual build outside project')
    v.OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=v.OUT, prefix='exit-') as directory:
        work = Path(directory).resolve()
        ref, version, args, original, hashes = w.setup(work, media, header, source=SOURCE)
        (work / 'handoff.dtb').write_bytes(original)
        tables.build_entry(work)
        image = (media / 'EFI/OPPO/AUDIT/LINUX.EFI').read_bytes()
        comparison = json.loads(BASE.read_text())
        require(v.digest(image) == hashes['LINUX.EFI'] and hashes == comparison['sha256'] and
                comparison['entry_el1_sha256'] == tables.ENTRY_SHA, 'Unexpected handoff fixture')
        observations = []
        for level in (1, 2):
            report, serial = tables.capture(work, args, level, ref, 'exit')
            require(v.digest(serial) == comparison['uart_sha256'], 'Independent pre-boot trace mismatch')
            observations.append(checks.analyze(report, serial.decode('ascii').splitlines(), level, ref, image[:256]))
        one, two = observations
        require((one | {'el': 2}) == two, 'Different handoff at EL2')
        one.pop('el')
        return dict(scope='QEMU virt AUDIT v2. No physical boot, DMA or storage.',
                    window='EFI application entry through primary_entry, CPU load coverage until guest reset.',
                    qemu=version, sha256=hashes, plugin_header_sha256=w.HEADER,
                    source_sha256=v.digest(SOURCE.read_bytes()), entry_el1_sha256=tables.ENTRY_SHA,
                    uart_sha256=comparison['uart_sha256'], exception_levels=[1, 2], guest_resets=2,
                    linux=ref['linux'], handoff=one)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path, help='Virtual AUDIT media folder')
    parser.add_argument('header', type=Path, help='Pinned QEMU 10.0.13 qemu-plugin.h')
    args = parser.parse_args()
    print(json.dumps(run(args.media, args.header), indent=2))
