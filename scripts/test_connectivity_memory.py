#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic recovery connectivity checks. No private capture is required."""
from copy import deepcopy
import struct
import unittest

import inspect_connectivity_memory as connectivity
from inspect_platform import parse_fdt
import test_lk_memory as fixtures


def cell(n):
    return struct.pack(">I", n)


def small_tree(entries):
    # A minimal FDT that can represent duplicate properties and node names,
    # unlike the decoded dictionaries used by the other tests.
    root = cell(1) + bytes(4)
    body = root + entries + cell(2) + cell(9)
    strings = b"phandle\0"
    start = 56
    offset = start + len(body)
    return (struct.pack(">10I", 0xd00dfeed, offset + len(strings), start, offset,
                        40, 17, 16, 0, len(strings), len(body)) + bytes(16) + body + strings)


class ConnectivityTests(unittest.TestCase):
    def setUp(self):
        fixture = fixtures.PrefixTests()
        fixture.setUp()
        self.ranks = fixture.inputs["ranks"]
        self.nodes = fixture.nodes
        self.plan = fixture.report()[fixture.key]
        self.nodes["/"] = {"#address-cells": cell(2), "#size-cells": cell(2)}
        self.nodes["/soc"] = {**self.nodes["/"], "ranges": b""}
        self.wifi = "/soc/wifi@18000000"
        self.consys = "/soc/consys@18002000"
        self.pool = "/reserved-memory/wifi-reserve-memory"
        self.other = "/reserved-memory/consys-reserve-memory"
        self.nodes[self.pool]["phandle"] = cell(100)
        self.nodes[self.other]["phandle"] = cell(101)
        self.nodes[self.wifi] = {"compatible": b"mediatek,wifi\0", "memory-region": cell(100)}
        self.nodes[self.consys] = {"compatible": b"mediatek,mt6779-consys\0",
                                   "memory-region": cell(101), "status": b"okay\0"}
        self.replay = {"matching_layouts": 1, "placements": [
            {"request": "wifi-reserve-memory", "base": "0xbf000000", "end_exclusive": "0xbf600000"},
            {"request": "consys-reserve-memory", "base": "0xbe000000", "end_exclusive": "0xbe400000"}]}

    def compare(self):
        return connectivity.compare(self.nodes, self.ranks, self.plan, self.replay)

    def test_union_and_one_missing_guard_per_consumer(self):
        report = self.compare()["consumers"]
        self.assertEqual(set(report), {"wifi", "consys"})
        for key, before, single in (("wifi", 182400, 6080), ("consys", 120960, 4032)):
            result = report[key]
            self.assertEqual(result["before_overlap_bytes"], before * 1024)
            self.assertEqual(result["after_overlap_bytes"], 0)
            self.assertEqual(result["single_guard_loss_overlap_bytes"], single * 1024)
            self.assertEqual(result["guards_checked"], 30)
        self.nodes[self.pool]["linux,phandle"] = cell(100)
        self.assertEqual(self.compare()["consumers"], report)

    def test_rejects_duplicate_tokens_even_if_identical(self):
        prop = cell(3) + cell(4) + cell(0) + cell(100)
        node = cell(1) + b"x\0\0\0" + cell(2)
        with self.assertRaises(ValueError):
            connectivity.parse_recovery_fdt(small_tree(node + prop))
        for token in (node, prop):
            connectivity.parse_recovery_fdt(small_tree(token))
            self.assertEqual(parse_fdt(small_tree(token)), parse_fdt(small_tree(token * 2)))
            with self.assertRaises(ValueError):
                connectivity.parse_recovery_fdt(small_tree(token * 2))

    def test_compact_rules_are_specific_to_recovery(self):
        raw = small_tree(b"")
        older = raw[:20] + cell(16) + raw[24:]
        named_root = raw[:60] + b"x" + raw[61:]
        early_end = small_tree(cell(2) + cell(9))
        for tree in (older, named_root, early_end, raw + bytes(4), small_tree(cell(4)),
                     small_tree(cell(1) + b"a/b\0" + cell(2)),
                     small_tree(cell(1) + bytes(4) + cell(2))):
            self.assertIn("/", parse_fdt(tree))
            with self.assertRaises(ValueError):
                connectivity.parse_recovery_fdt(tree)

    def test_rejects_ambiguous_or_malformed_owners_and_references(self):
        for path, changes in [
                ("/chosen@1", {"atag,boot": bytes(16)}), ("/alias", {"ccci,modem_info": b""}),
                ("/alias", {"ccci,modem_info_v2": bytes(48)}), ("/alias", {"atag,mdinfo": bytes(12)}),
                (self.pool, {"linux,phandle": cell(101)}), (self.other, {"phandle": cell(100)}),
                (self.pool, {"phandle": cell(0)}), (self.other, {"phandle": cell(0xffffffff)}),
                (self.other, {"phandle": b"\x65"}), ("/alias", {"linux,phandle": cell(101)}),
                ("/alias", {"phandle": cell(100), "status": b"disabled\0"}),
                ("/alias", {"memory-region": cell(15) + cell(100)}),
                ("/alias", {"compatible": b"other\0mediatek,wifi\0"}),
                (self.wifi, {"memory-region": cell(101)}), (self.consys, {"memory-region": cell(102)}),
                (self.wifi, {"memory-region": cell(100) * 2}), (self.consys, {"memory-region": b"\x65"}),
                (self.consys, {"compatible": b"mediatek,wifi\0"}), (self.pool, {"compatible": b"other\0"}),
                (self.other, {"reusable": b""}), (self.pool, {"reg": bytes(16)}),
                (self.pool, {"size": struct.pack(">Q", 4 << 20)}),
                (self.other, {"alignment": struct.pack(">Q", 8 << 20)}),
                (self.other, {"alloc-ranges": struct.pack(">QQ", 0x40000000, 0x60000000)})]:
            with self.subTest(path=path, changes=changes), self.assertRaises(ValueError):
                connectivity.compare({**self.nodes, path: {**self.nodes.get(path, {}), **changes}},
                                     self.ranks, self.plan, self.replay)

    def test_rejects_missing_or_disabled_paths(self):
        for path in ("/", "/soc", "/reserved-memory", self.wifi, self.consys, self.pool, self.other):
            for replacement in ({}, {path: {**self.nodes[path], "status": b"disabled\0"}}):
                nodes = {k: v for k, v in self.nodes.items() if k != path}
                with self.subTest(path=path), self.assertRaises(ValueError):
                    connectivity.compare({**nodes, **replacement}, self.ranks, self.plan, self.replay)

    def test_rejects_incomplete_or_divergent_model(self):
        for field in ("guards", "historical_exclusions", "ranges"):
            plan = deepcopy(self.plan)
            plan[field].pop()
            with self.assertRaises(ValueError):
                connectivity.compare(self.nodes, self.ranks, plan, self.replay)
        with self.assertRaises(ValueError):
            connectivity.compare(self.nodes, self.ranks, None, self.replay)
        for count in (0, 2):
            with self.assertRaises(ValueError):
                connectivity.compare(self.nodes, self.ranks, self.plan, {**self.replay, "matching_layouts": count})
        self.replay["placements"][0]["base"] = "0xbe000000"
        with self.assertRaises(ValueError):
            self.compare()


if __name__ == "__main__":
    unittest.main()
