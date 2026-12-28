# SPDX-License-Identifier: BSD-2-Clause
"""Check PC-side controls for the isolated microSD stream measurement."""
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

from prepare_native_lab import require_lab_manifest
import run_sd_stream as stream
import stage_sd_fat as fat
import stage_sd_seek as seek


class StreamPolicyTest(unittest.TestCase):
    def test_cache_policy_and_anchor(self):
        src = ('before\r\n' + fat.ANCHOR + '\r\nafter').encode()
        result = fat.adapt(src)
        self.assertEqual(result.replace(fat.POLICY.encode(), b''), src.replace(b'\r', b''))
        for guard in (b'Volume->ReadOnly', b'Media->BlockSize == 512', b'Volume->FatType == Fat32',
                      b'MIN (12U, Volume->ClusterAlignment)'):
            self.assertIn(guard, result)
        for wrong in (b'', src + src, result):
            with self.assertRaises(ValueError):
                fat.adapt(wrong)

    def test_private_copy_is_idempotent_and_drift_stops_build(self):
        with tempfile.TemporaryDirectory() as d, patch.object(fat, 'sources', return_value={'x': b'abc'}):
            root = Path(d)
            fat.stage(root, root)
            fat.stage(root, root)
            path = root / fat.MODULE / 'x'
            path.write_bytes(b'unreviewed')
            with self.assertRaises(ValueError):
                fat.stage(root, root)
            self.assertEqual(path.read_bytes(), b'unreviewed')

    def test_pace_private_fat_scope(self):
        # Tiny fixture containing only reviewed insertion points.
        files = {'Fat.inf': b'  FileSpace.c\n',
                 'Fat.h': b'  UINTN         FileLastCluster;',
                 'DirectoryManage.c': b'AllocateZeroPool (sizeof (FAT_OFILE))',
                 'DiskCache.c': b'OPPO_RO_FAT_CLUSTER_V1',
                 'FileSpace.c': (b'#include "Fat.h"\n    while (StartPos + ClusterSize <= Position) {\n'
                                 b'      Cluster = FatGetFatEntry (Volume, Cluster);\n    }\n\n    if ((Cluster < FAT_MIN_CLUSTER)')}
        base = files.copy()
        result = seek.indexed(files)
        self.assertEqual(files, base)
        self.assertIn(b'OPPO_RO_FAT_SEEK_V1', result['SdSeek.h'])
        self.assertIn(b'SdIndex[256]', result['Fat.h'])
        self.assertEqual(result['FileSpace.c'].count(b'SdRemember ('), 1)
        with self.assertRaises(ValueError):
            seek.indexed(result)
        for name in base:
            with self.subTest(name=name), self.assertRaises(ValueError):
                seek.indexed(base | {name: b'drift'})
        with tempfile.TemporaryDirectory() as d, patch.object(fat, 'sources', return_value=base):
            root = Path(d)
            fat.stage(root, root, seek=True)
            fat.stage(root, root, seek=True)
            with self.assertRaises(ValueError):
                fat.stage(root, root)

    def test_lab_identity(self):
        manifest = dict(sd_stream_small_fat=True, sd_stream_read_only_lab=True,
                        reset_request_after_seconds=90, purpose='native-dxe-shell-lab',
                        probe_only=False, kernel_transport='gzip', bootshim_used=False)
        require_lab_manifest(manifest, True, True)
        for changed in (dict(sd_stream_read_only_lab=False), dict(sd_stream_small_fat=1),
                        dict(sd_acpi_boot_lab=True), dict(reset_request_after_seconds=1800)):
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                require_lab_manifest(manifest | changed, True, True)

    def test_physical_measurements_match_android_payload(self):
        base = Path(__file__).resolve().parents[1] / 'evidence'
        test = json.loads((base / 'msdc1-stream-13mhz-2026-12-26.json').read_text())
        ref = json.loads((base / test['coloros_reference']).read_text())
        for field in ('test_file', 'bytes', 'sha256'):
            self.assertEqual(test[field], ref[field])
        self.assertTrue(test['sha256_equal_before_after'])
        self.assertEqual(test['outcome'], test['back'])
        self.assertEqual(test['back'], 'SUCCESS')
        self.assertEqual(test['fault'], dict(command=0, interrupt=0))
        self.assertEqual([r['label'] for r in test['readings']], ['S17', 'R17', 'S18', 'R18'])
        multi = 1  # Four-sector verification before switching the benchmark.
        for row in test['readings']:
            reference = ref['direct_qd1'][row['coloros_workload']]
            self.assertEqual(row['fnv64'], reference['fnv64'])
            self.assertEqual(row['calls'], reference['count'])
            sectors = row['calls'] * reference['block_kib'] * 2
            self.assertGreaterEqual(row['sectors'], sectors)
            self.assertTrue(0 < row['p50_us'] <= row['p95_us'] <= row['p99_us'] <= row['max_us'])
            self.assertTrue(0 < row['with_fnv_kib_s'] <= row['read_kib_s'])
            self.assertLess(row['read_kib_s'] * 8192, test['clock_hz'] * test['bus_width'])
            if row['label'].endswith('18'):
                self.assertEqual(row['sectors'], sectors)
                multi += row['calls']
        for key in ('cmd18', 'stop', 'check'):
            self.assertEqual(test['command_counts'][key], multi)

    @unittest.skipUnless(shutil.which('patch'), 'requires patch')
    def test_derived_clock_model_is_fail_closed(self):
        build = stream.machine.build
        for modes in ({'rate': True, 'stream': True}, {'rate': True, 'spm': True},
                      {'rate': True, 'phone_intids': True}, {'pace': True, 'spm': True},
                      {'pace': True, 'rate': True}, {'pace': True, 'stream': True},
                      {'burst': True, 'pace': True}, {'burst': True, 'phone_intids': True},
                      {'burst': True, 'spm': True}, {'burst': True, 'stream': True}):
            with self.assertRaises(ValueError):
                build.build(None, None, 1, **modes)
        with tempfile.TemporaryDirectory() as tmp:
            w = Path(tmp)
            for name in build.FILES:
                shutil.copyfile(build.TEMPLATE / name, w / name)
            with self.assertRaises(ValueError):
                build.stage_rate(w)
            build.stage_stream(w)
            b = w / 'ram-devices.h'
            initial = b.read_bytes()
            b.write_bytes(initial + b'\n')
            with self.assertRaises(ValueError):
                build.stage_rate(w)
            b.write_bytes(initial)
            with self.assertRaises(ValueError):
                build.stage_pace(w)
            build.stage_rate(w)
            with self.assertRaises(ValueError):
                build.stage_burst(w)
            build.stage_pace(w)
            self.assertIn(b'0x80fffff1', (w / 'sd-reader.h').read_bytes())
            with self.assertRaises(ValueError):
                build.stage_pace(w)
            build.stage_burst(w)
            self.assertIn(b'hs_batches < 771', (w / 'sd-reader.h').read_bytes())
            with self.assertRaises(ValueError):
                build.stage_burst(w)
            build.stage_dma(w)
            self.assertIn(b'rx_copy', (w / 'sd-reader.h').read_bytes())
            self.assertIn(b'RX-DMA', (w / 'oppo-ram.inc').read_bytes())
            with self.assertRaises(ValueError):
                build.stage_dma(w)
            self.assertIn(b'0x1000c260', b.read_bytes())
            with self.assertRaises(ValueError):
                build.stage_rate(w)

    @unittest.skipUnless(shutil.which('patch'), 'patch required to stage the QEMU sources')
    def test_sd_delay_requires_the_reviewed_windows_model(self):
        build = stream.machine.build
        with self.assertRaises(ValueError):
            build.build(None, None, 1, windows=True, windows_delay=True)
        with tempfile.TemporaryDirectory() as tmp:
            w = Path(tmp)
            for name in build.FILES:
                shutil.copyfile(build.TEMPLATE / name, w / name)
            for stage in (build.stage_stream, build.stage_rate, build.stage_pace,
                          build.stage_burst, build.stage_dma, build.stage_winpe, build.stage_opaque):
                stage(w)
            with self.assertRaises(ValueError):
                build.stage_windows_delay(w)
            build.stage_windows(w)
            self.assertNotIn(b'fifo_after', (w / 'sd-reader.h').read_bytes())
            build.stage_windows_delay(w)
            self.assertIn(b'fifo_after', (w / 'sd-reader.h').read_bytes())
            self.assertIn(b'SD-DELAY', (w / 'oppo-ram.inc').read_bytes())
            with self.assertRaises(ValueError):
                build.stage_windows_delay(w)

    def test_winpe_manifest_is_a_distinct_acpi_boot(self):
        valid = dict(sd_winpe_lab=True, os_lk_ram_lab=True, sd_acpi_boot_lab=True,
                     display_handoff=True, reset_request_after_seconds=1800, purpose='native-dxe-shell-lab',
                     probe_only=False, kernel_transport='gzip', bootshim_used=False)
        require_lab_manifest(valid, True, True)
        for key in ('os_lk_ram_lab', 'display_handoff', 'sd_acpi_boot_lab', 'sd_linux_ram_lab',
                    'sd_linux_grain_lab', 'sd_burst_dma_lab', 'sd_stream_read_only_lab'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                require_lab_manifest(valid | {key: not valid.get(key)}, True, True)
        require_lab_manifest(valid | dict(sd_winpe_opaque_lab=True), True, True)
        for change in (dict(sd_winpe_lab=1), dict(reset_request_after_seconds=210),
                       dict(sd_winpe_opaque_lab=1), dict(sd_winpe_opaque_lab=True, sd_winpe_lab=False)):
            with self.assertRaises(ValueError):
                require_lab_manifest(valid | change, True, True)

    def test_dma_manifest_is_only_valid_in_the_isolated_burst_mode(self):
        valid = dict(sd_stream_small_fat=True, sd_stream_read_only_lab=True, sd_rate_lab=True,
                     sd_pace_lab=True, sd_burst_lab=True, sd_burst_receive_v2=True, sd_burst_dma_lab=True,
                     display_handoff=True, reset_request_after_seconds=210, purpose='native-dxe-shell-lab',
                     probe_only=False, kernel_transport='gzip', bootshim_used=False)
        require_lab_manifest(valid, True, True)
        for key in ('sd_burst_receive_v2', 'sd_burst_lab', 'display_handoff', 'sd_rate_lab',
                    'sd_pace_lab', 'sd_stream_read_only_lab', 'sd_stream_small_fat'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                require_lab_manifest(valid | {key: False}, True, True)
        for change in (dict(sd_burst_dma_lab=1), dict(sd_acpi_boot_lab=True),
                       dict(reset_request_after_seconds=90)):
            with self.assertRaises(ValueError):
                require_lab_manifest(valid | change, True, True)

    def test_rate_requires_both_parents_in_policy(self):
        valid = dict(sd_stream_small_fat=True, sd_stream_read_only_lab=True, sd_rate_lab=True,
                     reset_request_after_seconds=90, purpose='native-dxe-shell-lab',
                     probe_only=False, kernel_transport='gzip', bootshim_used=False)
        require_lab_manifest(valid, True, True)
        pace = valid | dict(sd_pace_lab=True)
        require_lab_manifest(pace, True, True)
        burst = pace | dict(sd_burst_lab=True, reset_request_after_seconds=210)
        require_lab_manifest(burst, True, True)
        v2 = burst | dict(display_handoff=True, sd_burst_receive_v2=True)
        require_lab_manifest(v2, True, True)
        for bad in (dict(display_handoff=False), dict(display_handoff=1),
                    dict(sd_burst_receive_v2=1), dict(sd_burst_lab=False, reset_request_after_seconds=90)):
            with self.subTest(changed=bad), self.assertRaises(ValueError):
                require_lab_manifest(v2 | bad, True, True)
        for bad in (dict(sd_pace_lab=False), dict(sd_burst_lab=1), dict(sd_rate_lab=False),
                    dict(sd_burst_lab=False), dict(reset_request_after_seconds=90),
                    dict(reset_request_after_seconds=300), dict(sd_linux_ram_lab=True)):
            with self.subTest(changes=bad), self.assertRaises(ValueError):
                require_lab_manifest(burst | bad, True, True)
        for bad in (dict(sd_rate_lab=False), dict(sd_pace_lab=1), dict(sd_acpi_boot_lab=True)):
            with self.assertRaises(ValueError):
                require_lab_manifest(pace | bad, True, True)
        for changed in (dict(sd_stream_small_fat=False), dict(sd_stream_read_only_lab=False),
                        dict(sd_rate_lab=1), dict(sd_linux_grain_lab=True)):
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                require_lab_manifest(valid | changed, True, True)

    def test_physical_rate_and_read_bounds(self):
        base = Path(__file__).resolve().parents[1] / 'evidence'
        test = json.loads((base / 'msdc1-rate-2026-12-26.json').read_bytes())
        ref = json.loads((base / test['coloros_reference']).read_bytes())
        for key in ('test_file', 'bytes', 'sha256'):
            self.assertEqual(test[key], ref[key])
        self.assertTrue(test['sha256_equal_before_after'] and all(test['recovery'].values()))
        for status in (test['outcome'], test['back'], test['selector']['restore'], test['cmd6']['status']):
            self.assertEqual(status, 'SUCCESS')
        self.assertEqual(test['fault'], dict(command=0, interrupt=0))
        self.assertEqual(test['cmd6']['mode'], 0)
        self.assertEqual(test['cmd6']['selection'], 0)
        self.assertTrue(test['cmd6']['functions'] & 2)
        clock = test['selector']
        for name, nominal in [('msdc', 384000000), ('main', 1092000000)]:
            control, word, power = (int(x, 16) for x in clock[name])
            self.assertEqual((control & 1, power & 3), (1, 1))
            rate = 26000000 * (word & 0x3fffff) / (1 << (14 + ((word >> 24) & 7)))
            self.assertLess(abs(rate - nominal), 200)
        self.assertEqual((clock['source'], clock['input_hz'], clock['divisor']), (2, 1092000000//6, 8))
        self.assertTrue(clock['verified'])
        self.assertEqual(test['clock_hz'], clock['input_hz'] // clock['divisor'])
        self.assertLessEqual(test['clock_hz'], test['csd_max_hz'])
        self.assertEqual([r['label'] for r in test['readings']], ['S13000', 'R13000', 'S22750', 'R22750'])
        for i, row in enumerate(test['readings']):
            hz = test['baseline_clock_hz'] if i < 2 else test['clock_hz']
            oracle = ref['direct_qd1']['random' if i % 2 else 'prefix']
            self.assertEqual(row['fnv64'], oracle['fnv64'])
            self.assertEqual(row['calls'], oracle['count'])
            self.assertEqual(row['sectors'], row['calls']*oracle['block_kib']*2 + (64 if i < 2 else 0))
            self.assertTrue(0 < row['p50_us'] <= row['p95_us'] <= row['p99_us'] <= row['max_us'])
            self.assertTrue(0 < row['with_fnv_kib_s'] <= row['read_kib_s'] < hz * test['bus_width']/8192)
        counts = test['command_counts']
        self.assertEqual(counts['cmd18'], counts['stop'])
        self.assertEqual(counts['cmd18'], counts['check'])
        self.assertGreaterEqual(counts['cmd18'], 3 + sum(r['calls'] for r in test['readings']))

    def test_physical_pace_data_and_clock(self):
        base = Path(__file__).resolve().parents[1] / 'evidence'
        test = json.loads((base / 'msdc1-pace-2026-12-26.json').read_bytes())
        rate = json.loads((base / 'msdc1-rate-2026-12-26.json').read_bytes())
        ref = json.loads((base / test['coloros_reference']).read_bytes())
        for key in ('test_file', 'bytes', 'sha256'):
            self.assertEqual(test[key], ref[key])
        self.assertTrue(test['sha256_equal_before_after'] and all(test['recovery'].values()))
        self.assertEqual(test['stage'], 8)
        self.assertEqual(test['fault'], dict(command=0, interrupt=0))
        clock = test['selector']
        cmd = test['cmd6']
        for status in (test['outcome'], test['back'], clock['restore'], cmd['query'], cmd['switch']):
            self.assertEqual(status, 'SUCCESS')
        self.assertEqual(clock['msdc'], rate['selector']['msdc'])
        self.assertEqual((cmd['selection'], cmd['high_selection'], cmd['functions'] & 3), (0, 1, 3))
        self.assertTrue(clock['verified'] and cmd['high_verified'])
        word = int(clock['msdc'][1], 16)
        nominal = 26000000 * (word & 0x3fffff) / (1 << (14 + ((word >> 24) & 7)))
        self.assertEqual(clock['source'], 4)
        self.assertLess(abs(nominal / 2 - clock['input_hz']), 100)
        self.assertEqual(clock['default_hz'], clock['input_hz'] // clock['default_divisor'])
        self.assertLessEqual(clock['default_hz'], test['csd_max_hz'])
        self.assertEqual(test['clock_hz'], clock['input_hz'] // clock['high_divisor'])
        self.assertEqual(test['clock_hz'], 48000000)
        self.assertEqual(len(test['readings']), 6)
        for i, row in enumerate(test['readings']):
            hz = (test['baseline_clock_hz'], clock['default_hz'], test['clock_hz'])[i//2]
            self.assertEqual(row['label'], 'SR'[i % 2] + str(hz // 1000))
            oracle = ref['direct_qd1']['random' if i % 2 else 'prefix']
            self.assertEqual(row['fnv64'], oracle['fnv64'])
            self.assertEqual(row['calls'], oracle['count'])
            self.assertGreaterEqual(row['sectors'], row['calls'] * oracle['block_kib'] * 2)
            self.assertTrue(0 < row['p50_us'] <= row['p95_us'] <= row['p99_us'] <= row['max_us'])
            self.assertTrue(0 < row['with_fnv_kib_s'] <= row['read_kib_s'] < hz * test['bus_width']/8192)
            self.assertLessEqual(row['outside_reader_mean_us'], oracle['block_kib'] * 1000000 / row['read_kib_s'])
        counts = test['command_counts']
        self.assertEqual(counts['cmd18'], counts['stop'])
        self.assertEqual(counts['cmd18'], counts['check'])
        self.assertGreaterEqual(counts['cmd18'], 5 + sum(r['calls'] for r in test['readings']))

    def test_physical_burst_and_direct_reference(self):
        import compare_sd_reads as compare
        trial = json.loads((compare.REFERENCE.parent / 'msdc1-burst-2026-12-26.json').read_bytes())
        pace = json.loads((compare.REFERENCE.parent / 'msdc1-pace-2026-12-26.json').read_bytes())
        ref = json.loads(compare.REFERENCE.read_bytes())
        report = compare.compare(trial, ref)
        self.assertEqual(list(report), ['prefix', 'random', 'sequential', 'sustained'])
        self.assertEqual(trial['stage'], 30)
        self.assertTrue(all(trial['recovery'][name] for name in
                        ('stock_write_acknowledged', 'coloros_boot_verified', 'fallback_efi_unchanged')))
        for key in ('selector', 'cmd6', 'clock_hz', 'timer_hz', 'bus_width', 'card_sectors'):
            self.assertEqual(trial[key], pace[key])
        self.assertEqual(len(trial['readings']), 6)
        for row, prev in zip(trial['readings'], pace['readings']):
            for key in ('label', 'calls', 'fnv64', 'coloros_workload'):
                self.assertEqual(row[key], prev[key])
            self.assertTrue(0 < row['p50_us'] <= row['p95_us'] <= row['p99_us'] <= row['max_us'])
            self.assertTrue(0 < row['with_fnv_kib_s'] <= row['read_kib_s'] <
                            int(row['label'][1:]) * 1000 * trial['bus_width'] / 8192)
        series = trial['series']
        self.assertEqual(sum(s['requests'] for s in series), 5440)
        self.assertEqual(trial['largest_blocks'], 1024)
        self.assertGreaterEqual(trial['long_reads'], 3200)
        self.assertGreaterEqual(trial['grouped_words'], 512 + 128 * sum(s['sectors'] for s in series))
        self.assertGreaterEqual(trial['command_counts']['cmd18'], trial['long_reads'] + 6144)
        self.assertEqual([row['median_recomputed'] for row in report.values()], [True] * 3 + [False])
        self.assertEqual([row['visible_rates'] for row in report.values()], [5, 5, 5, 4])
        self.assertEqual([row['extra_sectors'] for row in report.values()], [0] * 4)
        self.assertEqual(series[-1]['first_rate_visible_suffix'], '803629')
        self.assertEqual(report['random']['visible_rates_at_or_above_target'], 5)
        self.assertTrue(all(t < 0 for t in report['random']['latency_delta_ns'].values()))
        self.assertEqual([row['rate_met'] for row in report.values()], [False, True, False, False])
        # LK obscured two control rows. Only the grouped random breakdown is complete.
        self.assertTrue(all(row['control'] is None for row in trial['phase_us']))
        self.assertIsNone(trial['phase_us'][0]['grouped']['first'])
        self.assertIsNone(trial['phase_us'][0]['grouped']['data'])
        self.assertEqual(trial['phase_us'][1]['coloros_workload'], 'random')
        parts = trial['phase_us'][1]['grouped']
        self.assertEqual(set(parts), {'first', 'data', 'stop', 'file'})
        mean_us = sum(4e9 / rate for rate in series[1]['trials_read_millikib_s']) / 5
        self.assertAlmostEqual(sum(parts.values()), mean_us, delta=3)

    def test_physical_burst_v2_and_display(self):
        import compare_sd_reads as compare
        source = (compare.REFERENCE.parent / 'msdc1-burst-v2-2026-12-26.json').read_bytes()
        base = json.loads(compare.REFERENCE.read_bytes())
        trial = json.loads(source)
        result = compare.compare(trial, base)
        self.assertEqual(trial['stage'], 30)
        self.assertEqual(trial['receive_version'], 2)
        table = compare.table(result, base).splitlines()
        self.assertEqual(len(table), 8)
        self.assertIn('6,403 / 5,886 | 0,621 / 0,673 | 0,731 / 0,769 | 0,780 / 0,809', table[5])
        self.assertIn('19,484 / 21,369', table[7])
        self.assertEqual(trial['display'], dict(write=1, source_before='0x12', source_after='0x10',
                         stable_40ms=True, gop_control='0x000021ff', gop_pitch='0x21ff1100',
                         orange_state_visible_over_results=False))
        self.assertTrue(all(trial['recovery'][k] for k in ('stock_write_acknowledged',
                            'coloros_boot_verified', 'fallback_efi_unchanged')))
        self.assertEqual([r['visible_rates_at_or_above_target'] for r in result.values()], [0, 5, 0, 0])
        self.assertTrue(all(r['median_recomputed'] and r['extra_sectors'] == 0 for r in result.values()))
        self.assertTrue(all(t < 0 for t in result['random']['latency_delta_ns'].values()))
        self.assertEqual(trial['command_counts'], dict(cmd17=189, cmd18=9354, stop=9354, check=9354))
        self.assertEqual(trial['long_reads'], 3200)
        self.assertEqual(trial['grouped_words'], 443023872)
        for row, phase in zip(trial['series'], trial['phase_us']):
            mean_us = result[row['coloros_workload']]['mean_request_us']
            self.assertAlmostEqual(sum(phase['grouped'].values()), mean_us, delta=3)
        for k, v in (('phase_us', []), ('receive_version', 3), ('grouped_words', 1),
                     ('largest_blocks', 0), ('long_reads', 3199), ('readings', [])):
            with self.subTest(k=k), self.assertRaises(ValueError):
                compare.compare(trial | {k: v}, base)
        trial['series'][-1]['trials_read_millikib_s'][0] = None
        with self.assertRaises(ValueError):
            compare.compare(trial, base)

    def test_physical_burst_with_guarded_receive(self):
        import compare_sd_reads as compare
        base = json.loads(compare.REFERENCE.read_bytes())
        trial = json.loads((compare.REFERENCE.parent / 'msdc1-burst-dma-2026-12-26.json').read_bytes())
        result = compare.compare(trial, base)
        self.assertEqual(trial['receive_version'], 3)
        self.assertTrue(trial['sha256_equal_before_after'])
        self.assertTrue(all(trial['recovery'][k] for k in ('stock_write_acknowledged',
                            'coloros_boot_verified', 'fallback_efi_unchanged')))
        self.assertFalse(trial['display']['orange_state_visible_over_results'])
        self.assertEqual(trial['command_counts'], dict(cmd17=189, cmd18=9356, stop=9356, check=9356))
        self.assertEqual(trial['dma'], dict(pio_4k=True, pilot_verified=True, step=7, held=False,
                         event=0x3000, sectors=3440644, starts=4481, done=4481, guards=4481,
                         mean_wait_us=17185, mean_copy_us=342))
        self.assertEqual([r['visible_rates_at_or_above_target'] for r in result.values()], [5, 5, 0, 0])
        self.assertTrue(all(r['median_recomputed'] and r['extra_sectors'] == 0 for r in result.values()))
        table = compare.table(result, base).splitlines()
        self.assertIn('19,701 / 19,058', table[4])
        self.assertIn('6,401 / 5,886 | 0,621 / 0,673 | 0,731 / 0,769 | 0,781 / 0,809', table[5])
        self.assertIn('21,341 / 21,401', table[6])
        self.assertIn('21,347 / 21,369', table[7])

    def test_receive_accounting_is_required_even_when_the_file_hash_matches(self):
        import compare_sd_reads as compare
        # Synthetic transport counters atop the existing timing fixture.
        # These mutated data never serve as a hardware report.
        base = json.loads(compare.REFERENCE.read_bytes())
        trial = json.loads((compare.REFERENCE.parent / 'msdc1-burst-v2-2026-12-26.json').read_bytes())
        trial.update(receive_version=3, pio=False, grouped_words=trial['grouped_words'] + 1024)
        for key in ('cmd18', 'stop', 'check'):
            trial['command_counts'][key] += 2
        dma = dict(pio_4k=True, pilot_verified=True, step=7, held=False, event=0x3000, sectors=3440644,
                   starts=4481, done=4481, guards=4481, mean_wait_us=17000, mean_copy_us=100)
        valid = trial | dict(dma=dma)
        self.assertTrue(compare.compare(valid, base)['random']['rate_met'])
        for key, value in (('pio_4k', False), ('pilot_verified', False), ('step', 6), ('held', True),
                           ('event', 0x2000), ('event', 0xb000), ('event', 0x801000), ('starts', 4480),
                           ('sectors', 3440640), ('guards', 4480), ('done', 4482), ('mean_copy_us', 0),
                           ('mean_wait_us', 50000)):
            with self.subTest(key=key), self.assertRaises(ValueError):
                compare.compare(trial | dict(dma=dma | {key: value}), base)
        for change in (dict(pio=True), dict(receive_version=2), dict(stage=29), dict(clock_hz=45500000),
                       dict(grouped_words=trial['grouped_words'] - 512), dict(long_reads=3199)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                compare.compare(valid | change, base)

    def test_phase_totals_derive_from_equal_sized_passes(self):
        from compare_sd_reads import check_phases
        row = dict(coloros_workload='random', label='R5', requests=2560, fnv64='synthetic',
                   trials_read_millikib_s=[4000000, 8000000, 4000000, 8000000, 8000000])
        ctrl = dict(coloros_workload='random', label='R48000', calls=512, fnv64='synthetic',
                    outside_reader_mean_us=12, read_kib_s=4000)
        parts = dict(first=400, data=580, stop=8, file=12)
        grouped = dict(first=400, data=280, stop=8, file=12)
        phase = dict(coloros_workload='random', control=parts, grouped=grouped)
        trial = dict(readings=[None] * 5 + [ctrl], clock_hz=48000000, phase_us=[None, phase])
        self.assertEqual(check_phases(trial, 4, 1, row), 700)
        for target, key, bad in ((parts, 'file', 11), (ctrl, 'label', 'S48000'), (ctrl, 'calls', 256),
                                 (grouped, 'stop', -1), (grouped, 'data', 0), (grouped, 'first', 403)):
            with self.subTest(key=key), patch.dict(target, {key: bad}), self.assertRaises(ValueError):
                check_phases(trial, 4, 1, row)

    def test_burst_rejects_invalid_comparisons(self):
        import compare_sd_reads as compare
        source = (compare.REFERENCE.parent / 'msdc1-burst-2026-12-26.json').read_bytes()
        base = compare.REFERENCE.read_bytes()
        for area, key, bad in (
            ('ref', 'mode', 'buffered'), ('ref', 'start_kib', 0), ('ref', 'median_read_kib_s', 1),
            ('trial', 'read_bytes', 0), ('trial', 'wall_ns', 0),
            ('series', 'requests', 512), ('series', 'fnv64', '0' * 16), ('series', 'p99_ns', 0),
            ('series', 'trials_read_millikib_s', [1] * 5), ('series', 'p95_ns', 600001),
            ('series', 'trials_read_millikib_s', [None] * 5), ('long', 'median_read_millikib_s', 19801304),
            ('long', 'first_rate_visible_suffix', ''), ('counts', 'stop', 0), ('run', 'sha256_equal_before_after', False),
            ('run', 'series', []), ('run', 'back', 'DEVICE ERROR'),
        ):
            with self.subTest(area=area, key=key), self.assertRaises(ValueError):
                test, ref = json.loads(source), json.loads(base)
                random = ref['direct_qd1']['random']
                areas = {'ref': random, 'trial': random['trials'][0], 'series': test['series'][1],
                         'long': test['series'][3],
                         'counts': test['command_counts'], 'run': test}
                areas[area][key] = bad
                compare.compare(test, ref)

    def test_pattern(self):
        p = stream.positions()
        self.assertEqual(p[:5], [25992, 36129, 23690, 27429, 40800])
        self.assertEqual(len(p), 512)
        self.assertEqual(sorted(x // 64 for x in p), list(range(320, 832)))
        self.assertEqual(stream.digest(p), '9ED97BA42F0DFB25')


class StreamReportTest(unittest.TestCase):
    def setUp(self):
        self.rows = [
            'SD FAST=SUCCESS WIDTH=4 CLOCK=13000000 MAX=25000000 SAMPLES=1',
            'SD STREAM SUCCESS STAGE 5 BACK SUCCESS HZ 13000000',
            'FAULT CMD 0 INT 00000000', 'CMD17 37749 CMD18 769 STOP 769 CHECK 769',
            'FNV S 1234 1234', 'FNV R 5678 5678', stream.END,
        ] + [f'{kind}{op} 4200 4100 100 150 180 300 {sectors} {calls}'
             for kind, sectors, calls in [('S', 32768, 256), ('R', 4096, 512)] for op in (17, 18)]
        self.log = '\n'.join([
            'RX-MMIO 11029179 314868 1 0 31 3',
            'RX-RAILS 29 5 1 1 1 192 170 192 64 42',
            'RX-MSDC 40092 8 38518 38526 8 9552000 4 139 17 0',
            'RX-STREAM 769 769 769 128 0',
            'RX-VOLUME ' + 'ff' * (stream.IMAGE // 4096)])

    def check(self, rows=None, log=None, reason='guest-reset', small=True):
        return stream.check(rows or self.rows, reason, log or self.log, 'ok', ['1234', '5678'], small)

    def test_handoff_agrees_with_independent_mmio(self):
        banner = ['DISPLAY HANDOFF SUCCESS WRITE 1 SRC 12 TO 10 STABLE 1', 'GOP CTRL 000031FF PITCH 21FF1100']
        stream.check_display(banner, {'plane': 1}, True)
        for rows, write, enabled in ((banner, 0, True), (banner, 1, False), ([], 1, True),
                                     (banner * 2, 1, True), (banner, 0, False),
                                     ([banner[0][:-1] + '0', banner[1]], 1, True)):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                stream.check_display(rows, {'plane': write}, enabled)

    def test_rejected_handoff_keeps_the_benchmark(self):
        banner = ['DISPLAY HANDOFF UNSUPPORTED WRITE 0 SRC 00 TO 00 STABLE 0',
                  'GOP CTRL 00000000 PITCH 00000000']
        stream.check_display(banner, {'plane': 0}, True, True)
        for rows, write, enabled in ((banner, 1, True), (banner, 0, False), ([], 0, True),
                                     (banner * 2, 0, True), (banner[:1], 0, True)):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                stream.check_display(rows, {'plane': write}, enabled, True)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'board-lk.dtb'
            key = b'mediatek,mt6779-disp_ovl0\x00'
            for data in (b'', key[:-1], key * 2):
                path.write_bytes(data)
                with self.assertRaises(ValueError):
                    stream.reject_display_tree(path.parent)
                self.assertEqual(path.read_bytes(), data)
            path.write_bytes(b'prefix' + key + b'end')
            stream.reject_display_tree(path.parent)
            self.assertEqual(path.read_bytes(), b'prefix' + key.replace(b'0', b'9') + b'end')

    def test_data_and_completion(self):
        self.assertEqual(self.check()['reads']['R18']['sectors'], 4096)
        for old, new in (('128 0', '129 0'), ('128 0', '128 1'), ('769 769 769', '769 768 769'),
                         ('9552000', '0'), ('ff', '00'), ('RX-RAILS', 'RX-UNKNOWN')):
            with self.subTest(old=old, new=new), self.assertRaises(ValueError):
                self.check(log=self.log.replace(old, new))
        with self.assertRaises(ValueError):
            self.check(reason='host-qmp-quit')
        for old, new in (('1234', '2345'), ('150 180', '180 150'), ('STOP 769', 'STOP 768'),
                         ('BACK SUCCESS', 'BACK NOT STARTED'), ('4096 512', '4096 511')):
            with self.subTest(old=old), self.assertRaises(ValueError):
                self.check(rows=[r.replace(old, new) for r in self.rows])

    def test_4k_read_budget_is_profile_specific(self):
        slow = [r.replace('4096 512', '65536 512') for r in self.rows]
        self.check(rows=slow, small=False)
        with self.assertRaises(ValueError):
            self.check(rows=slow)

    def test_rate_report_and_alternate_source(self):
        for mux, hz in ((4, 25000000), (2, 22750000)):
            khz = hz // 1000
            case = 'ok' if mux == 4 else 'alt'
            rows = [r.replace('SD STREAM', 'SD RATE').replace(' 769', ' 1539')
                    .replace('S17 ', 'S13000 ').replace('R17 ', 'R13000 ')
                    .replace('S18 ', f'S{khz} ').replace('R18 ', f'R{khz} ') for r in self.rows]
            rows.extend([f'MUX {mux} INPUT {hz*8} SD {hz} VERIFY 1 RESTORE SUCCESS',
                         'QUERY SUCCESS MODES 03 SEL 0 VER 1 BUSY 00'])
            log = self.log.replace('769 769 769', '1539 1539 1539') + f'\nRX-RATE 1 2 {mux} 0 769'

            def check(lines, events):
                return stream.check(lines, 'guest-reset', events, case, ['1234', '5678'], True, True)

            self.assertEqual(check(rows, log)['RATE']['peak'], mux)
            for field in ('VERIFY 1', 'RESTORE SUCCESS', 'QUERY SUCCESS', 'MODES 03', 'SEL 0',
                          'SD RATE END', f'S{khz} ', 'S13000 '):
                with self.subTest(field=field), self.assertRaises(ValueError):
                    check([r.replace(field, 'invalid') for r in rows], log)
            for field in ('RATE 1 2', ' 0 769', ' 139 17 0', '1539 1539 1539'):
                with self.subTest(field=field), self.assertRaises(ValueError):
                    check(rows, log.replace(field, '0 0 0'))

    def test_dma_guarded_read_and_stuck_stop_are_distinct(self):
        dma = dict(sample=1, starts=4481, stops=4481, restored=4481, blocks=3440644, active=0, programmed=0)
        fixture = dict(DMA=dma, STREAM=dict(batches=9398, stops=9398, pending=0))
        ok = ['DMA PILOT 1 STEP 7 HOLD 0 EVENT 00003000 SECTORS 3440644',
              'DMA START 4481 DONE 4481 GUARD 4481 WAIT US 11 COPY US 13']
        stream.rx.check(ok, 'ok', fixture)
        for key in dma:
            with self.subTest(key=key), self.assertRaises(ValueError):
                stream.rx.check(ok, 'ok', fixture | {'DMA': dma | {key: dma[key] ^ 1}})
        for field in ('PILOT 1', 'STEP 7', 'HOLD 0', '00003000', '3440644',
                      'START 4481', 'DONE 4481', 'GUARD 4481', 'US 11', 'US 13'):
            with self.subTest(field=field), self.assertRaises(ValueError):
                other = {'HOLD 0': 'HOLD 1', '00003000': '0000B000', '3440644': '3440640'}.get(
                    field, field.split()[0] + ' 0')
                stream.rx.check([r.replace(field, other) for r in ok], 'ok', fixture)
        with self.assertRaises(ValueError):
            stream.rx.check(ok + ok, 'ok', fixture)
        stuck = ['DMA PILOT 0 STEP 5 HOLD 1 EVENT 00003000 SECTORS 0',
                 'DMA START 1 DONE 0 GUARD 0 WAIT US 0 COPY US 0']
        pending = dict(DMA=dict(sample=1, starts=1, stops=1, restored=0, blocks=4, active=1, programmed=1),
                       STREAM=dict(batches=2314, stops=2313, pending=1), PACE=dict(hs_batches=773))
        stream.rx.check(stuck, 'rx-stop', pending)
        for change in (dict(STREAM=fixture['STREAM']), dict(PACE=dict(hs_batches=774)),
                       dict(DMA=pending['DMA'] | dict(restored=1))):
            with self.subTest(change=change), self.assertRaises(ValueError):
                stream.rx.check(stuck, 'rx-stop', pending | change)

    def test_burst_series_reject_partial_coverage_and_fabricated_medians(self):
        d = ['ABCD', '4567', '000A', 'BEAD']
        words = 512 + 1690 * 262144
        counts = [256, 512, 64, 256]
        sectors = [32768, 4096, 131072, 524288]
        rows = [self.rows[0], 'SD BURST SUCCESS STAGE 30 BACK SUCCESS HZ 13000000',
                'MUX 4 INPUT 192000000 SD 24000000 VERIFY 1 RESTORE SUCCESS',
                'QUERY SUCCESS MODES 03 SEL 0 VER 0 BUSY 00',
                'HIGH SUCCESS SEL 1 HZ 48000000 VERIFY 1',
                'FILE US 1 2 3 4 5 6',
                'FNV S ABCD ABCD ABCD', 'FNV R 4567 4567 4567',
                'CMD17 189 CMD18 9364 STOP 9364 CHECK 9364',
                'FAULT CMD 0 INT 00000000']
        rows.extend(f'{kind}{op} 4200 4100 100 150 180 300 {n} {calls}'
                    for op in (13000, 24000, 48000) for kind, n, calls in zip('SR', sectors[:2], counts[:2]))
        rows.extend(f'BURST {kind} PASS {i} OF 5' for kind in ('WINDOW', 'LONG') for i in range(1, 6))
        rows += ['FIVE PASSES KIBPS X1000 WITHFNV NS P50 P95 P99 MAX SECTORS CALLS']
        for k, n, c, fnv in zip('SRWL', sectors, counts, d):
            rows.append(f'{k}5 33000 17000 100 200 300 400 {5*n} {5*c}')
            rows.append(f'RUN {k} 35000 32000 33000 34000 31000 FNV {fnv}')
        rows += [f'GROUP WORDS {words} LONG 3200 LARGEST 1024', stream.BURST_END]
        log = (self.log.replace('769 769 769 128', '9364 9364 9364 1024')
               .replace('9552000', str(words + 15000000))
               + '\nRX-RATE 1 2 4 0 8581\nRX-PACE 1 1 7811 0\nRX-BURST 3200 3276800 0')

        def check(r, event):
            return stream.check(r, 'guest-reset', event, 'ok', d, True, True, True, True)

        self.assertEqual(check(rows, log)['series']['L']['requests'], 1280)
        for field, other in (('STAGE 30', 'STAGE 29'), ('L5 33000', 'L5 32000'),
                             ('32000 33000', '31000 34000'), ('FNV ABCD', 'FNV 0001'),
                             (' 2560', ' 2559'), ('655360', '655359'), ('PASS 5', 'PASS 0'),
                             (str(words), str(words - 1)), ('100 200', '201 200'),
                             ('LONG 3200', 'LONG 3201'), ('SD BURST END', 'SD PACE END')):
            with self.subTest(field=field), self.assertRaises(ValueError):
                check([line.replace(field, other) for line in rows], log)
        for field, other in (('3200 3276800', '3199 3276800'), ('3276800 0', '3276799 0'),
                             ('7811 0', '7810 0'), ('9364 9364', '9364 9363'),
                             ('3276800 0', '3276800 1'), ('1024 0', '1025 0')):
            with self.subTest(field=field), self.assertRaises(ValueError):
                check(rows, log.replace(field, other))

    def test_pace_report_requires_independent_proof_for_each_transition(self):
        rows = [
            self.rows[0], 'SD PACE SUCCESS STAGE 8 BACK SUCCESS HZ 13000000',
            'MUX 4 INPUT 192000000 SD 24000000 VERIFY 1 RESTORE SUCCESS',
            'QUERY SUCCESS MODES 03 SEL 0 VER 0 BUSY 00',
            'HIGH SUCCESS SEL 1 HZ 48000000 VERIFY 1',
            'FILE US 1 2 3 4 5 6',
            'FNV S 1234 1234 1234', 'FNV R 5678 5678 5678',
            'CMD17 189 CMD18 2322 STOP 2322 CHECK 2322',
            'FAULT CMD 0 INT 00000000', stream.PACE_END,
        ] + [f'{kind}{op} 4200 4100 100 150 180 300 {sectors} {calls}'
             for op in (13000, 24000, 48000) for kind, sectors, calls in [('S', 32768, 256), ('R', 4096, 512)]]
        log = (self.log.replace('769 769 769', '2322 2322 2322').replace('9552000', '15000000')
               + '\nRX-RATE 1 2 4 0 1539\nRX-PACE 1 1 769 0')

        def check(lines, events):
            return stream.check(lines, 'guest-reset', events, 'ok', ['1234', '5678'], True, True, True)

        self.assertEqual(check(rows, log)['PACE']['hs_batches'], 769)
        for field in ('HIGH SUCCESS', 'SEL 1', 'VERIFY 1', 'MODES 03', 'FILE US 1',
                      'R48000 ', 'S24000 ', 'S13000 ', 'SD PACE END', '1234 1234 1234'):
            with self.subTest(field=field), self.assertRaises(ValueError):
                check([r.replace(field, 'invalid') for r in rows], log)
        for field in ('RX-PACE 1 1', ' 769 0', ' 4 0 1539', ' 139 17 0', '2322 2322 2322'):
            with self.subTest(field=field), self.assertRaises(ValueError):
                check(rows, log.replace(field, '0 0 0'))
        with self.assertRaises(ValueError):
            check(rows + rows[-1:], log)
