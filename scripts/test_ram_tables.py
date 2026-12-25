# SPDX-License-Identifier: BSD-2-Clause
import unittest

from inspect_coloros_zones import EVIDENCE, load
import ram_table_checks as t
import run_ram_tables as run

PUBLIC = EVIDENCE / 'ram-tables-2026-12-25.json'
ROOT = 0x46fee000
L1, L2, L3 = ROOT - 4096, ROOT - 8192, ROOT - 12288
HIGH = 1 << 32


def registers(el):
    regs = dict.fromkeys(t.NAMES, 0)
    regs.update(cpsr=0x300 + el * 4 + 1, ID_AA64MMFR0_EL1=0x101122,
                HCR_EL2=0x80000000 if el == 1 else 0x88000000)
    if el == 1:
        regs.update(MAIR_EL1=0xffbb4400, TCR_EL1=0x280803518, TTBR0_EL1=ROOT, SCTLR=0x30c5183d)
    else:
        regs.update(MAIR_EL2=0xffbb4400, TCR_EL2=0x80823518, TTBR0_EL2=ROOT, SCTLR_EL2=0x100d)
    return regs


def frames(el):
    data = {p: (i, [0]*512) for i, p in enumerate((ROOT, L1, L2, L3))}
    data[ROOT][1][0] = L1 | 3
    data[L1][1][0] = L2 | 3
    data[L1][1][4] = HIGH | 0x70d
    data[L2][1][0] = L3 | 3
    data[L2][1][1] = 0x200405
    data[L3][1][4] = 0x4403 | ((3 if el == 1 else 2) << 53)
    data[L3][1][10] = 0xa78f
    return data


class TranslationTests(unittest.TestCase):
    def test_two_entries_and_same_image(self):
        self.assertEqual(run.loaders(2), run.v.LOADER)
        self.assertEqual(run.loaders(1)[:-3], run.v.LOADER[:-1])
        self.assertEqual(run.loaders(1)[-1], 'loader,addr=0x40060000,cpu-num=0')
        with self.assertRaises(ValueError):
            run.loaders(3)

    def test_normalization_across_levels(self):
        for el in (1, 2):
            leaves, stats = t.walk(registers(el), frames(el), el)
            self.assertEqual(stats['tables_by_level'], [1, 1, 1, 1])
            self.assertEqual(stats['leaves_by_level'], [0, 1, 1, 2])
            self.assertEqual(leaves, [(0x4000, 0x5000, t.DEVICE, True, True),
                                      (0xa000, 0xb000, t.WB, False, False),
                                      (0x200000, 0x400000, t.NC, True, False),
                                      (HIGH, HIGH + (1 << 30), t.WB, True, False)])
            self.assertEqual(t.ranges(leaves, t.WB, True), [(HIGH, HIGH + (1 << 30))])

    def test_interpret_only_active_regime(self):
        for el in (1, 2):
            keys = {f'TCR_EL{el}': [1, 128, 1 << 14, 1 << 23],
                    'SCTLR' if el == 1 else 'SCTLR_EL2': [1, 4],
                    f'TTBR0_EL{el}': [16, 1 << 40], 'TTBR1_EL1': [4096],
                    'HCR_EL2': [1, 1 << 34], 'VTTBR_EL2': [4096],
                    'ID_AA64MMFR0_EL1': [2], f'MAIR_EL{el}': [1 << 25], 'cpsr': [1, 4]}
            for key, bits in keys.items():
                for bit in bits:
                    regs = registers(el)
                    regs[key] ^= bit
                    with self.subTest(el=el, key=key, bit=bit), self.assertRaises(ValueError):
                        t.walk(regs, frames(el), el)

    def test_hidden_alias_and_invalid_entries(self):
        for el in (1, 2):
            for where, index, replacement in (
                    (L1, 7, HIGH | 0x70d),  # VA past DRAM aliases an existing 1 GiB block
                    (L1, 7, ROOT | 3), (L1, 7, L2 | 3), (L1, 7, 0x46fff003),
                    (ROOT, 2, L1 | 3), (ROOT, 1, 1), (ROOT, 0, L1 | 3 | (1 << 59)),
                    (L1, 4, HIGH | 0x170d), (L1, 4, HIGH | 0x30d), (L1, 4, HIGH | 0x70f),
                    (L2, 1, 0x200401), (L3, 4, 0x4403), (L3, 10, 0xa78d), (L3, 10, 2)):
                data = frames(el)
                data[where][1][index] = replacement
                with self.subTest(el=el, frame=where, index=index, value=replacement), self.assertRaises(ValueError):
                    t.walk(registers(el), data, el)
            for level, size in ((2, 512), (3, 511), (3, 513)):
                data = frames(el)
                data[L3] = level, [0] * size
                with self.assertRaises(ValueError):
                    t.walk(registers(el), data, el)
            data = frames(el)
            data[L2][1][0] = 0
            with self.assertRaises(ValueError):
                t.walk(registers(el), data, el)

    def test_truncated_trace_or_table_write(self):
        header = ''.join(f'{key} {value:016x}\n' for key, value in registers(1).items())
        row = f'frame 0 {ROOT:016x} ' + '0'*8192 + '\n'
        parts = [f'snap {i}\n{header}{row}total 1\n' for i in range(1, 11)]
        trace = ''.join(parts) + 'done 10 0 200000000 0\n'
        self.assertEqual(len(t.records(trace)[0]), 10)
        for bad in (trace[:-1], trace + '\n', trace.replace('000 0\n', '000 1\n'), trace.replace(row, row * 2),
                    trace.replace('total 1', 'total 2'), trace.replace('snap 7', 'snap 8'),
                    trace.replace('200000000', '200'), trace.replace(row, row[:-2] + '\n'),
                    trace.replace('done 10 0', 'done 10 1'), f'snap 1\n{header}', trace.replace('pc ', 'PC ')):
            with self.assertRaises(ValueError):
                t.records(bad)

    def test_public_snapshot_totals(self):
        report = load(PUBLIC)
        prior = load(EVIDENCE / 'ram-tables-2026-12-24.json')
        # Scheduling can change the total CPU store count, independently of page-table writes.
        for before, now in zip(prior['boots'], report['boots'], strict=True):
            before['cpu_stores'] = now['cpu_stores']
        self.assertEqual(report, prior | {'source_sha256': report['source_sha256']})
        baseline = load(run.w.REF)
        self.assertEqual(report['sha256'], baseline['sha256'])
        self.assertEqual(report['source_sha256'], run.v.digest(run.SOURCE.read_bytes()))
        self.assertEqual(report['plugin_header_sha256'], run.w.HEADER)
        self.assertEqual(report['entry_el1_sha256'], run.ENTRY_SHA)
        self.assertEqual([case['el'] for case in report['boots']], [1, 2])
        self.assertEqual(len({case['table_sha256'] for case in report['boots']}), 2)
        self.assertEqual(report['identical_screen_lines'], 12)
        for record in report['boots']:
            self.assertEqual(record['snapshots'], 10)
            self.assertEqual(record['cpu_table_stores'], 0)
            self.assertGreaterEqual(record['cpu_stores'], 187110400)
            self.assertEqual(record['tables_by_level'], [1, 1, 5, 18])
            self.assertEqual(record['leaves_by_level'], [0, 2, 1045, 5995])
            self.assertEqual(sum(record['leaves_by_level']), report['identical_leaves'])
            self.assertEqual(record['low_table_pages'] + record['high_table_pages'], sum(record['tables_by_level']))
            self.assertEqual(record['mmio_kib'], 2116)
            self.assertEqual(record['wb_kib'] + record['framebuffer_kib'] + record['unmapped_kib'], 6 << 20)
            by_attr = baseline['trace']['coverage']
            for key, expected in [('wb_kib', 'wb_translation_kib'), ('framebuffer_kib', 'framebuffer_kib'),
                                  ('unmapped_kib', 'translation_fault_kib')]:
                self.assertEqual(record[key], by_attr[expected])
            self.assertEqual(record['memtotal_kib'], baseline['linux']['memtotal_kib'])
            self.assertTrue(record['reset'])


if __name__ == '__main__':
    unittest.main()
