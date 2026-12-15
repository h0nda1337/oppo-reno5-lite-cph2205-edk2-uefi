# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic GNU objdump text. Instruction words are placeholders, not an image."""
import io
import unittest
from contextlib import redirect_stderr, redirect_stdout
from unittest.mock import patch

from check_sec_stack import STACK_BYTES, main, measure


def fixture(frame=32, call='bl 3000 <Helper>'):
    return f"""OppoSec.dll: file format elf64-littleaarch64
Disassembly of section .text:
0000000000001000 <OppoSecEntry>:
1000: 00000000 msr spsel, #0x1
1004: 00000000 adrp x9, 12000 <Data>
1008: 00000000 add x9, x9, #0x100
100c: 00000000 mov sp, x9
1010: 00000000 sub sp, sp, #0x40
1014: 00000000 bl 2000 <OppoSecMain>
0000000000002000 <OppoSecMain>:
2000: 00000000 stp x29, x30, [sp, #-16]!
2004: 00000000 mov x13, #{frame:#x}
2008: 00000000 sub sp, sp, x13
200c: 00000000 {call}
2010: 00000000 bl 4000 <SwitchStack.constprop.0>
2014: 00000000 mov x13, #{frame:#x}
2018: 00000000 add sp, sp, x13
201c: 00000000 ldp x29, x30, [sp], #16
2020: 00000000 ret
0000000000003000 <Helper>:
3000: 00000000 sub sp, sp, #0x40
3004: 00000000 add sp, sp, #0x40
3008: 00000000 ret
0000000000004000 <SwitchStack.constprop.0>:
4000: 00000000 stp x29, x30, [sp, #-32]!
4004: 00000000 bl 5000 <InternalSwitchStackAsm>
0000000000005000 <InternalSwitchStackAsm>:
5000: 00000000 mov sp, x3
5004: 00000000 br x0
"""


class SecStackTests(unittest.TestCase):
    def test_budget_includes_entry_and_switch_wrapper_only_on_its_path(self):
        peak, path, count = measure(fixture())
        self.assertEqual((peak, count), (64 + 16 + 32 + 64, 5))
        self.assertEqual(path, ('OppoSecEntry(64)', 'OppoSecMain(48)', 'Helper(64)'))
        self.assertEqual(measure(fixture(call='nop'))[0], 64 + 16 + 32 + 32)

    def test_cli_accepts_limit_and_rejects_one_more_aligned_slot(self):
        exact = STACK_BYTES - 64 - 16 - 64
        with patch('sys.argv', ['check_sec_stack.py', 'fixture.dis']), redirect_stdout(io.StringIO()):
            with patch('pathlib.Path.read_text', return_value=fixture(exact)):
                main()
            with patch('pathlib.Path.read_text', return_value=fixture(exact + 16)), redirect_stderr(io.StringIO()) as error:
                with self.assertRaises(SystemExit) as failure:
                    main()
                self.assertNotEqual(failure.exception.code, 0)
                self.assertIn('SEC stack budget exceeded', error.getvalue())

    def test_unresolved_call_or_sp_update_stops_the_check(self):
        for instruction in ('blr x2', 'br x9', 'bl 7000 <Unknown>', 'sub sp, sp, x6',
                            'mov sp, x7', 'sub sp, sp, #0x8', 'b 2008 <OppoSecMain+0x8>'):
            with self.subTest(instruction=instruction), self.assertRaises(ValueError):
                measure(fixture(call=instruction))
        for before, after in (('mov sp, x3', 'nop'), ('mov sp, x9', 'nop'),
                              ('x9, x9, #0x100', 'x9, x9, #0x101'), ('[sp], #16', '[sp], #32')):
            with self.subTest(before=before), self.assertRaises(ValueError):
                measure(fixture().replace(before, after))

    def test_two_scan_visitors_have_separate_call_sites_and_literal_arguments(self):
        raw = fixture(call='bl 3000 <Setup>') + """
0000000000006000 <Scan>:
6000: 00000000 sub sp, sp, #0x40
6004: 00000000 blr x2
6008: 00000000 blr x5
600c: 00000000 add sp, sp, #0x40
6010: 00000000 ret
0000000000007000 <CheckRankLinks>:
7000: 00000000 stp x29, x30, [sp, #-48]!
7004: 00000000 ldp x29, x30, [sp], #48
7008: 00000000 ret
0000000000008000 <VisitNode>:
8000: 00000000 stp x29, x30, [sp, #-16]!
8004: 00000000 ldp x29, x30, [sp], #16
8008: 00000000 ret
"""
        raw = raw.replace('3000 <Helper>:', '3000 <Setup>:')
        raw = raw.replace('3004: 00000000 add sp, sp, #0x40\n3008: 00000000 ret', """3004: 00000000 adr x0, 7000 <CheckRankLinks>
3008: 00000000 str x0, [sp, #8]
300c: 00000000 mov x5, #0x0
3010: 00000000 bl 6000 <Scan>
3014: 00000000 add sp, sp, #0x40
3018: 00000000 ret""")
        base = 64 + 16 + 32 + 64 + 64
        self.assertEqual(measure(raw)[0], base + 48)
        empty = raw.replace('str x0,', 'str xzr,')
        self.assertEqual(measure(empty)[0], base)
        node = 'adr x5, 8000 <VisitNode>'
        self.assertEqual(measure(empty.replace('mov x5, #0x0', node))[0], base + 16)
        for before, after in [('mov x5, #0x0', node), ('#8]', '#16]'), ('CheckRankLinks', 'Unknown'),
                              ('blr x5', 'blr x6'), ('str x0', 'str w0'), ('adr x0', 'adr x2'),
                              ('mov x5, #0x0', 'str xzr, [sp]')]:
            with self.subTest(before=before), self.assertRaises(ValueError):
                measure(raw.replace(before, after))

    def test_two_visitors_forwarded_via_callee_saved_register(self):
        raw = fixture().replace('3004: 00000000 add sp, sp, #0x40\n3008: 00000000 ret',
                                """3004: 00000000 adr x1, 7000 <CheckRankLinks>
3008: 00000000 bl 9000 <OppoFdtVisitProperties.constprop.0>
300c: 00000000 adr x1, 8000 <CheckPrefixLinks>
3010: 00000000 bl 9000 <OppoFdtVisitProperties.constprop.0>
3014: 00000000 add sp, sp, #0x40
3018: 00000000 ret""")
        raw += """0000000000006000 <Scan>:
6000: 00000000 stp x29, x30, [sp, #-64]!
6004: 00000000 blr x2
6008: 00000000 blr x5
600c: 00000000 ldp x29, x30, [sp], #64
6010: 00000000 ret
0000000000007000 <CheckRankLinks>:
7000: 00000000 ret
0000000000008000 <CheckPrefixLinks>:
8000: 00000000 stp x29, x30, [sp, #-48]!
8004: 00000000 ldp x29, x30, [sp], #48
8008: 00000000 ret
0000000000009000 <OppoFdtVisitProperties.constprop.0>:
9000: 00000000 sub sp, sp, #0x60
9004: 00000000 stp x19, x20, [sp, #32]
9008: 00000000 cbz x0, 9028 <OppoFdtVisitProperties.constprop.0+0x28>
900c: 00000000 mov x20, x1
9010: 00000000 bl a000 <OppoFdtOpen>
9014: 00000000 tbz w0, #0, 9028 <OppoFdtVisitProperties.constprop.0+0x28>
9018: 00000000 str x20, [sp, #8]
901c: 00000000 mov x5, #0x0
9020: 00000000 bl 6000 <Scan>
9024: 00000000 nop
9028: 00000000 ldp x19, x20, [sp, #32]
902c: 00000000 add sp, sp, #0x60
9030: 00000000 ret
000000000000a000 <OppoFdtOpen>:
a000: 00000000 ret
"""
        peak, path, _ = measure(raw)
        self.assertEqual(peak, 64 + 16 + 32 + 64 + 96 + 64 + 48)
        self.assertEqual(path[-1], 'CheckPrefixLinks(48)')
        for before, after in [('CheckRankLinks', 'Other'), ('CheckPrefixLinks', 'Other'),
                              ('mov x20, x1', 'mov x20, x2'), ('cbz x0, 9028', 'cbz x0, 9010'),
                              ('str x20', 'str x21'), ('bl a000', 'mov w20, #0x0 //'),
                              ('stp x19, x20, [sp, #32]', 'mov w1, #0x0')]:
            with self.subTest(before=before), self.assertRaises(ValueError):
                measure(raw.replace(before, after))

    def test_scan_charges_only_the_literal_callback_of_this_call_site(self):
        raw = fixture(call='bl 3000 <Scan>').replace('3000 <Helper>:', '3000 <Scan>:')
        raw = raw.replace('200c: 00000000', '200c: 00000000 adr x5, 6000 <VisitNode>\n2010: 00000000')
        raw = raw.replace('2010: 00000000 bl 4000 <SwitchStack.constprop.0>', '')
        raw = raw.replace('3004: 00000000 add sp, sp, #0x40\n3008: 00000000 ret',
                          '3004: 00000000 blr x2\n3008: 00000000 add sp, sp, #0x40\n300c: 00000000 ret')
        raw += """0000000000006000 <VisitNode>:
6000: 00000000 stp x29, x30, [sp, #-32]!
6004: 00000000 ldp x29, x30, [sp], #32
6008: 00000000 ret
"""
        self.assertEqual(measure(raw)[0], 64 + 16 + 32 + 64 + 32)
        self.assertEqual(measure(raw.replace('adr x5, 6000 <VisitNode>', 'mov x5, #0x0'))[0], 64 + 16 + 32 + 64)
        with self.assertRaisesRegex(ValueError, 'Unknown visitor'):
            measure(raw.replace('VisitNode', 'Unknown'))


if __name__ == '__main__':
    unittest.main()
