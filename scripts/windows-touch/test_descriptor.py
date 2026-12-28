"""Check all fields as declared to the host, independently of the C report packer."""
# SPDX-License-Identifier: BSD-2-Clause
from pathlib import Path
import sys


def parse(buf):
    pos = 0
    local, collections, stack = [], [], []
    g = dict.fromkeys(range(10), 0)
    rows = []
    while pos < len(buf):
        opcode = buf[pos]
        size = (0, 1, 2, 4)[opcode & 3]
        kind, tag = (opcode >> 2) & 3, opcode >> 4
        assert pos + size < len(buf)
        val = int.from_bytes(buf[pos + 1:pos + 1 + size], "little")
        pos += size + 1
        if kind == 1:
            if tag == 10:
                stack.append(g.copy())
            elif tag == 11:
                g = stack.pop()
            else:
                assert tag in g
                g[tag] = val
        elif kind == 2:
            assert tag == 0
            local.append((g[0], val))
        else:
            assert not kind
            if tag == 10:
                assert len(local) == 1
                collections.append((*local[0], val))
            elif tag == 12:
                collections.pop()
            else:
                assert tag in (8, 11) and g[9] == 1 and len(local) <= 1
                assert collections[0] == (13, 4, 1)
                if len(collections) > 1:
                    assert collections[1:] == [(13, 34, 2)]
                assert g[1] == g[3] == 0
                rows.append((tag, g[8], len(collections), local[0] if local else None,
                             g[7], g[2], g[4], g[5], g[6], val))
            local.clear()
    assert not collections and not stack and not local
    return rows


def verify(data):
    finger = [
        (8, 1, 2, (13, 66), 1, 1, 0, 0, 0, 2),
        (8, 1, 2, None, 7, 1, 0, 0, 0, 3),
        (8, 1, 2, (13, 81), 8, 9, 0, 0, 0, 2),
        (8, 1, 2, (1, 48), 16, 4319, 671, 14, 17, 2),
        (8, 1, 2, (1, 49), 16, 9599, 1490, 14, 17, 2),
    ]
    rows = parse(data)
    assert rows == finger * 10 + [
        (8, 1, 1, (13, 86), 16, 65535, 65535, 12, 4097, 2),
        (8, 1, 1, (13, 84), 8, 10, 0, 0, 0, 2),
        (11, 2, 1, (13, 85), 8, 10, 0, 0, 0, 2),
    ]
    for report, size in [(1, 64), (2, 2)]:
        assert 8 + sum(r[4] for r in rows if r[1] == report) == 8 * size
    print("Descriptor: Touch Screen, 10 Fingers, 64-byte input, 2-byte Contact Count Maximum OK")


def verify_pointer(data):
    """Independently describe the mouse collection in short items."""
    mouse = bytes.fromhex("05 01 09 02 a1 01 85 01 09 01 a1 00")
    # Button range 1..1 and 7 constant bits. Absolute X,Y and a signed relative wheel.
    button = bytes.fromhex("05 09 19 01 29 01 15 00 25 01 75 01 95 01 81 02 75 07 81 03")
    axes = bytes.fromhex("05 01 09 30 09 31 15 00 26 ff 7f 75 10 95 02 81 02")
    wheel = bytes.fromhex("09 38 15 81 25 7f 75 08 95 01 81 06")
    assert data == mouse + button + axes + wheel + b'\xc0\xc0'
    print("Descriptor: one button, absolute pointer, relative wheel, 7-byte input OK")


if __name__ == "__main__":
    assert __debug__ and len(sys.argv) in (2, 3)
    verify(Path(sys.argv[1]).read_bytes())
    if len(sys.argv) == 3:
        verify_pointer(Path(sys.argv[2]).read_bytes())
