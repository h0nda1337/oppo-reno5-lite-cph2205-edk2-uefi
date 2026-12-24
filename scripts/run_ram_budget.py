#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare five measured RAM layouts and purely hypothetical variants on diskless QEMU virt."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess
import tempfile

import ram_budget_checks as checks
from ram_budget_shapes import scenarios
from ram_virt_checks import require
import ram_virt_direct as d
from run_ram_pages import pack_init


def run(kernel, workers):
    require(d.v.ROOT in d.v.OUT.resolve().parents and workers in (1, 2), 'Invalid virtual workspace or jobs')
    d.v.OUT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=d.v.OUT, prefix='budget-') as directory:
        work = Path(directory)
        sources = d.base_inputs(work, kernel)
        init, rd = work / 'init', work / 'initrd'
        subprocess.run(['aarch64-linux-gnu-gcc', '-Wall', '-Wextra', '-Werror', '-O2', '-static',
                        d.SOURCE / 'virt-budget.c', '-o', init], check=True)
        data = pack_init(init)[0]
        rd.write_bytes(data)

        def simulate(shape):
            serial, digest = d.boot(work, shape, rd)
            return shape.name, checks.analyze(serial, shape, len(data), digest)

        with ThreadPoolExecutor(max_workers=workers) as pool:
            rows = dict(pool.map(simulate, scenarios().values()))
    return dict(scope='Direct Linux in 6 GiB QEMU virt, one CPU online, no firmware.',
                limits='Counterfactual layouts only. No ownership, DMA or safety inference for hardware.',
                **sources, initrd_sha256=d.v.digest(data), initrd_bytes=len(data),
                **checks.summarize(rows), boots=rows)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path)
    parser.add_argument('--jobs', type=int, choices=(1, 2), default=1)
    args = parser.parse_args()
    print(json.dumps(run(args.kernel, args.jobs), indent=2))
