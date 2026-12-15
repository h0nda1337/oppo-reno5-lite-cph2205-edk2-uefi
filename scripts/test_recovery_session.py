# SPDX-License-Identifier: BSD-2-Clause
import unittest

from prepare_minimal_diagnostic import TRACE_ARGS, check_protocol, trace_prefix
from recovery_diagnostic_session import partition_size, require_minimal_readout


class FastbootSizeTests(unittest.TestCase):
    def test_trace_requires_matching_manifest_and_direct_minimal_mode(self):
        minimal = {'purpose': 'minimal-linux-readout', 'trace_memory': True}
        require_minimal_readout(minimal, True, True, trace_memory=True)
        for value, mode, direct in [(False, True, True), (True, False, True),
                                    (True, True, False), (1, True, True)]:
            with self.assertRaises(ValueError):
                require_minimal_readout(dict(minimal, trace_memory=value), True, direct, trace_memory=mode)

    def test_trace_command_line_is_closed(self):
        args = b'bootopt=1,2,3 buildvariant=user'
        header = b'ANDROID!' + bytes(32) + b'\x02' + bytes(23)
        raw = header + args.ljust(512, b'\0') + bytes(32 + 1024 + 416) + b'kernel'
        self.assertEqual(trace_prefix(raw), header + (args + TRACE_ARGS).ljust(512, b'\0') + raw[576:])
        for bad in (raw[:1400], trace_prefix(raw), raw[:608] + b'x' + raw[609:],
                    raw.replace(b'variant', b'VERSION'), raw.replace(b'ANDROID!', b'UNKNOWN!'),
                    raw[:40] + bytes(4) + raw[44:], raw[:64] + b'bootopt=' + b'1' * 480 +
                    b' buildvariant=user' + bytes(6) + raw[576:]):
            with self.assertRaises(ValueError):
                trace_prefix(bad)

    def test_trace_executable_markers(self):
        v1 = b'OPPO-DIAG/1 BEGIN\n\0OPPO-DIAG/1 END\n\0'
        v2 = v1.replace(b'/1', b'/2') + b'ram-trace.txt\0meminfo.txt\0'
        check_protocol(v1, False)
        check_protocol(v2, True)
        for data, wanted in ((v1, True), (v2, False), (v1 + v2, True),
                             (v2[:-2], True), (b'', False)):
            with self.assertRaises(ValueError):
                check_protocol(data, wanted)

    def test_only_explicit_minimal_readout_can_enter_recovery(self):
        minimal = {'purpose': 'minimal-linux-readout'}
        require_minimal_readout(minimal, True, True)
        for manifest, explicit, direct in (({}, True, True),
                                           ({'purpose': 'private-recovery-readout-candidate'}, True, True),
                                           (minimal, False, True), (minimal, True, False)):
            with self.assertRaises(ValueError):
                require_minimal_readout(manifest, explicit, direct)

    def test_oem_hex_without_prefix_and_standard_prefix(self):
        for text in ('4000000', '0x4000000', '0X04000000'):
            self.assertEqual(partition_size(text), 64 * 1024**2)
        self.assertEqual(partition_size('0x8000000'), 128 * 1024**2)

    def test_invalid_values_rejected(self):
        for text in ('', '-1', '64 MB', 'unknown', '4000000 trailing'):
            with self.assertRaises(ValueError):
                partition_size(text)


if __name__ == '__main__':
    unittest.main()
