#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Bound CPH2205 SEC stack depth before InternalSwitchStackAsm, from GNU objdump -d.

Use the unstripped AArch64 OppoSec.dll of the selected release build. This is a
host check of SP adjustments. It does not measure actual hardware usage.
Assumes compiler ABI compliance (no stores below SP), intact control flow,
the reviewed visitor ABI and debug guards below, and no asynchronous handlers.
Entry.S provides 16 KiB including its 64-byte handoff. ContinueBoot uses a
different stack and is deliberately outside this check.
"""
import argparse
from functools import cache
from pathlib import Path
import re

STACK_BYTES = 16 * 1024
LABEL = re.compile(r'^([0-9a-f]+) <([^>]+)>:$')
INSTRUCTION = re.compile(r'^\s*([0-9a-f]+):\s+[0-9a-f]{8}\s+(\S+)\s*(.*)$')
DIRECT = re.compile(r'(?:b|bl|b\.\w+|cbnz|cbz|tbz|tbnz)$')
TARGET = re.compile(r'([0-9a-f]+) <[^>]+>$')
VISITORS = {
    # Callback argument register, indirect branch register, accepted symbols.
    'Scan': ('x5', 'x2', {'VisitNode'}),
    'OppoVisitLkFreePages': ('x3', 'x3', {'CountLinuxMatches', 'Collect', 'CountSspmBand', 'CountConsumerPages', 'CountLowWindows'}),
}


def measure(text):
    """Return peak bytes, a path to that peak, and the number of functions visited."""
    if 'file format elf64-littleaarch64' not in text:
        raise ValueError('Expected AArch64 ELF disassembly')
    code, labels, targets = {}, {}, set()
    owner = None
    for line in text.splitlines():
        if line.startswith('Disassembly of section '):
            owner = None
        if match := LABEL.match(line):
            owner = int(match[1], 16)
            if owner in labels:
                raise ValueError(f'Duplicate symbol address {owner:x}')
            labels[owner] = match[2]
        elif owner is not None and (match := INSTRUCTION.match(line.partition('//')[0].strip())):
            pc, op, operands = int(match[1], 16), match[2], match[3].strip()
            if pc in code:
                raise ValueError(f'Duplicate instruction at {pc:x}')
            code[pc] = owner, op, operands
            if DIRECT.fullmatch(op) and (dest := TARGET.search(operands)):
                targets.add(int(dest[1], 16))

    def literal(site, register):
        # Only constant materializations in the same straight-line block.
        # GCC uses MOV for large frames and ADRP + ADD for visitor pointers.
        pc, offset = site, 0
        while pc not in targets and pc - 4 in code and code[pc - 4][0] == code[site][0]:
            pc -= 4
            _, op, args = code[pc]
            if DIRECT.fullmatch(op) or op in ('blr', 'br', 'ret'):
                break
            if not re.search(r'\b[wx]' + register[1:] + r'\b', args):
                continue
            if op == 'mov' and (m := re.fullmatch(rf'{register}, #(0x[0-9a-f]+)', args)):
                return int(m[1], 16) + offset
            if op in ('adr', 'adrp') and args.startswith(register + ', ') and (m := TARGET.search(args)):
                return int(m[1], 16) + offset
            if op == 'add' and (m := re.fullmatch(rf'{register}, {register}, #(0x[0-9a-f]+)', args)):
                offset += int(m[1], 16)
                continue
            break
        raise ValueError(f'Unknown {register} at {site:x}')

    def adjustment(pc, op, args):
        if op in ('sub', 'add') and args.startswith('sp, sp, '):
            value = args.removeprefix('sp, sp, ')
            if re.fullmatch(r'x\d+', value):
                delta = literal(pc, value)
            elif m := re.fullmatch(r'#(0x[0-9a-f]+)(, lsl #12)?', value):
                delta = int(m[1], 16) << (12 if m[2] else 0)
            else:
                raise ValueError(f'Unknown SP delta at {pc:x}')
            return delta if op == 'sub' else -delta
        if op in ('stp', 'str') and (m := re.search(r'\[sp, #-(\d+)\]!$', args)):
            return int(m[1])
        if op in ('ldp', 'ldr') and (m := re.search(r'\[sp\], #(\d+)$', args)):
            return -int(m[1])
        if (re.match(r'w?sp\b', args) or re.search(r'\[sp(?:, [^]]+)?\][!,]|\[sp, #-', args)
                or op.startswith(('.', 'br', 'blr', 'eret', 'ret')) or args.startswith(('spsel,', 'sp_el'))):
            raise ValueError(f'Unsupported code at {pc:x}: {op} {args}')
        return 0

    # The ten-argument Scan has the node visitor in x5 and the property
    # visitor in the second outgoing stack slot. Older builds have no
    # property call. A register or layout change requires fresh ABI review.
    scan_calls = [args for owner, op, args in code.values() if labels[owner] == 'Scan' and op == 'blr']
    two_visitors = 'x5' in scan_calls
    if two_visitors and sorted(scan_calls) != ['x2', 'x5']:
        raise ValueError('Unexpected Scan visitor call sites')

    def forwarded_property(store, incoming):
        # GCC may share the wrapper between two reviewed visitors. Follow
        # its x1 argument into callee-saved x20 on *every* path to the
        # outgoing slot. A BL can clobber x1 but must preserve x20 (AAPCS64).
        entry = code[store][0]
        if not incoming or not incoming[1] or labels[entry].split('.')[0] != 'OppoFdtVisitProperties':
            raise ValueError(f'Unknown forwarded visitor at {store:x}')
        pending = [(entry, True, False)]
        visited, reached = set(), False
        while pending:
            pc, arg, saved = pending.pop()
            if (pc, arg, saved) in visited:
                continue
            visited.add((pc, arg, saved))
            if pc == store:
                if not saved:
                    raise ValueError(f'Unproven forwarded visitor at {pc:x}')
                reached = True
                continue
            if pc not in code or code[pc][0] != entry:
                raise ValueError(f'Invalid visitor wrapper at {pc:x}')
            _, op, args = code[pc]
            if op == 'ret':
                continue
            if op == 'bl':
                arg = False
            elif DIRECT.fullmatch(op):
                match = TARGET.search(args)
                if not match:
                    raise ValueError(f'Unknown forwarding branch at {pc:x}')
                pending.append((int(match[1], 16), arg, saved))
                if op == 'b':
                    continue
            elif op == 'mov' and args == 'x20, x1':
                saved = arg
            elif op == 'stp' and re.fullmatch(r'x19, x20, \[sp, #\d+\]', args):
                pass  # Spill before the move, no writeback.
            else:
                if re.search(r'\b[wx]1\b', args):
                    arg = False
                if re.search(r'\b[wx]20\b', args):
                    saved = False
                if op in ('br', 'blr'):
                    raise ValueError(f'Indirect branch in visitor wrapper at {pc:x}')
            pending.append((pc + 4, arg, saved))
        if not reached:
            raise ValueError(f'Unreachable visitor slot at {store:x}')
        return incoming[1]

    def property_at(site, incoming):
        pc = site
        while pc not in targets and pc - 4 in code and code[pc - 4][0] == code[site][0]:
            pc -= 4
            _, op, args = code[pc]
            if op == 'str' and (match := re.fullmatch(r'(xzr|x\d+), \[sp, #8\]', args)):
                if match[1] == 'xzr':
                    return 0
                address = (forwarded_property(pc, incoming) if match[1] == 'x20' else literal(pc, match[1]))
                if labels.get(address) not in ('CheckRankLinks', 'CheckPrefixLinks'):
                    raise ValueError(f'Unknown property visitor at {site:x}')
                return address
            # Do not search across branches, calls, intervening writes,
            # stack changes or indirect addressing of the outgoing slot.
            if (DIRECT.fullmatch(op) or op in ('br', 'blr', 'ret') or op.startswith('st') or
                    re.match(r'w?sp\b', args) or '[sp' in args):
                break
        raise ValueError(f'Unknown property visitor argument at {site:x}')

    def visitor_at(pc, callee, incoming):
        if callee.split('.')[0] == 'OppoFdtVisitProperties':
            prop = literal(pc, 'x1')
            if not two_visitors or labels.get(prop) not in ('CheckRankLinks', 'CheckPrefixLinks'):
                raise ValueError(f'Unknown wrapper argument at {pc:x}')
            return 0, prop
        if callee not in VISITORS:
            return None
        reg, _, allowed = VISITORS[callee]
        callback = literal(pc, reg)
        if callback and labels.get(callback) not in allowed:
            raise ValueError(f'Unknown visitor at {pc:x}')
        prop = property_at(pc, incoming) if callee == 'Scan' and two_visitors else 0
        if callback and prop:
            raise ValueError(f'Conflicting Scan visitors at {pc:x}')
        return callback, prop

    seen, active = set(), set()

    @cache
    def analyze(entry, visitor=None, debug=frozenset()):
        name = labels[entry]
        key = entry, visitor, debug
        if key in active:
            raise ValueError(f'Unexpected recursion in {name}')
        active.add(key)
        seen.add(name)
        # OppoDebugLib suppresses nested assertions and printing. EDK2 PrintLib
        # expands GUID, time and status via one inner integer-only format.
        kind = name.split('.')[0]
        nested = kind in debug
        if kind in ('DebugPrint', 'DebugAssert', 'BasePrintLibSPrint', 'Character'):
            debug = debug | {kind}
        peak, path = 0, (name,)
        stack_initialized = False
        pending, depths = [(entry, 0)], {}
        while pending:
            pc, depth = pending.pop()
            if pc in depths:
                if depth != depths[pc]:
                    raise ValueError(f'Inconsistent stack height at {pc:x}')
                continue
            if pc not in code or code[pc][0] != entry:
                raise ValueError(f'Unexpected fallthrough or missing instruction at {pc:x} in {name}')
            depths[pc] = depth
            _, op, args = code[pc]
            if op == 'ret':
                if args or depth:
                    raise ValueError(f'Unexpected return at {pc:x}')
                continue
            if op == 'mov' and args == 'sp, x3' and name == 'InternalSwitchStackAsm':
                stack_initialized = True
                continue
            if name == 'OppoSecEntry' and (op, args) in (('msr', 'spsel, #0x1'), ('mov', 'sp, x9')):
                if depth or stack_initialized:
                    raise ValueError('Unexpected SEC stack initialization')
                stack_initialized = op == 'mov'
                if stack_initialized:
                    top = literal(pc, 'x9')
                    if top < STACK_BYTES or top % 16:
                        raise ValueError('Invalid SEC stack top')
                pending.append((pc + 4, depth))
                continue
            if op == 'blr':
                property_call = name == 'Scan' and two_visitors and args == 'x5'
                if visitor is None or name not in VISITORS or (not property_call and args != VISITORS[name][1]):
                    raise ValueError(f'Unknown indirect call at {pc:x} in {name}')
                dest = visitor[1 if property_call else 0]
                if not dest:  # NULL callback, the call is guarded by the visitor API.
                    pending.append((pc + 4, depth))
                    continue
            elif DIRECT.fullmatch(op):
                if not (m := TARGET.search(args)):
                    raise ValueError(f'Unresolved branch at {pc:x}')
                dest = int(m[1], 16)
                if op != 'bl' and dest in code and code[dest][0] == entry:
                    pending.append((dest, depth))
                    if op != 'b':
                        pending.append((pc + 4, depth))
                    continue
            else:
                depth += adjustment(pc, op, args)
                if depth < 0 or depth % 16:
                    raise ValueError(f'Invalid stack height at {pc:x}')
                if depth > peak:
                    peak, path = depth, (f'{name}({depth})',)
                pending.append((pc + 4, depth))
                continue

            # A direct call, an indirect visitor or a tail branch into a callee.
            if dest not in labels:
                raise ValueError(f'Unknown call target {dest:x} at {pc:x}')
            callee = labels[dest]
            if name == 'OppoSecEntry' and op == 'bl' and (callee != 'OppoSecMain' or depth != 64):
                raise ValueError('Unexpected SEC handoff')
            # The only recursion in Character expands a tab as spaces.
            if callee == name and kind == 'Character' and literal(pc, 'w0') != 32:
                raise ValueError(f'Unknown Character recursion at {pc:x}')
            called = callee.split('.')[0]
            suppressed = (nested and kind == 'DebugAssert' and called in ('DebugPrint', 'CpuDeadLoop') or
                          nested and kind == 'DebugPrint' and called in ('BasePrintLibSPrintMarker', 'Write') or
                          nested and kind == 'Character' and callee == name or
                          called == 'BasePrintLibSPrint' and 'BasePrintLibSPrint' in debug)
            if not suppressed:
                used, chain = analyze(dest, visitor_at(pc, callee, visitor), debug)
                if depth + used > peak:
                    peak, path = depth + used, (f'{name}({depth})', *chain)
            if op == 'b' or (op == 'bl' and (name == 'OppoSecEntry' or
                             callee in ('InternalSwitchStackAsm', 'ObserveAndReset', 'EntryProbe'))):
                continue
            pending.append((pc + 4, depth))
        if name in ('OppoSecEntry', 'InternalSwitchStackAsm') and not stack_initialized:
            raise ValueError(f'Stack initialization missing in {name}')
        active.remove(key)
        return peak, path

    entries = [addr for addr, name in labels.items() if name == 'OppoSecEntry']
    if len(entries) != 1:
        raise ValueError('Expected one OppoSecEntry')
    peak, path = analyze(entries[0])
    if 'OppoSecMain' not in seen:
        raise ValueError('SEC entry did not call OppoSecMain')
    return peak, path, len(seen)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('disassembly', type=Path, nargs='+')
    args = parser.parse_args()
    for source in args.disassembly:
        try:
            peak, path, count = measure(source.read_text(encoding='utf-8'))
        except ValueError as error:
            parser.error(f'{source}: {error}')
        print(f'{source}: {count} functions, {peak}/{STACK_BYTES} bytes, {STACK_BYTES-peak} bytes spare')
        print(' -> '.join(path))
        if peak > STACK_BYTES:
            parser.error('SEC stack budget exceeded')


if __name__ == '__main__':
    main()
