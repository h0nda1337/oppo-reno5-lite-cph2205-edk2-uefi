# SPDX-License-Identifier: BSD-2-Clause
import struct
import unittest

from inspect_lk_memory import (BOOT_BUFFERS, CMA_NAME, DynamicRequest, account_candidates, check_lk_release_log,
                               corroborate_scp, descending_layout, final_lk_owners, historical_ssmr, intersect,
                               linux_ram, lk_layout, low_cma_only_ranges, possible_allocations, replay_layouts, subtract)


def fixture():
    ranks = bytearray(72)
    blocks = bytearray(22552)
    struct.pack_into("<I", ranks, 0, 2)
    struct.pack_into("<QQQQ", ranks, 8, 0x40000000, 0x80000000, 0xc0000000, 0x100000000)
    struct.pack_into("<I", blocks, 0, 2)
    struct.pack_into("<QQI", blocks, 8, 0x50000000, 0x2000, 0)
    struct.pack_into("<QQI", blocks, 32, 0x120000000, 0x8000, 1)
    struct.pack_into("<III", blocks, 3080, 0x99999999, 2, 1)
    struct.pack_into("<QQ", blocks, 3096, 0x120008000, 0x1000)
    return {"orig_dram_info": ranks, "mblock_info": blocks}


class LkMemoryTests(unittest.TestCase):
    def test_first_rank_cma_comparison_keeps_full_pages_outside_both_exclusions(self):
        page = 4096
        candidates = [(0, 2 * page), (3 * page + 1, 5 * page), (6 * page, 14 * page)]
        excluded = [(6 * page + 1, 9 * page), (11 * page, 12 * page)]
        result = low_cma_only_ranges(candidates, [(page, 15 * page)], (0, 13 * page), excluded)
        self.assertEqual(result, [(page, 2 * page), (4 * page, 5 * page),
                                  (9 * page, 11 * page), (12 * page, 13 * page)])

    def test_scp_observation_must_identify_one_matching_mapping(self):
        replay = {"matching_layouts": 1, "placements": [
            {"request": "reserve-memory-scp_share", "base": "0x1000", "end_exclusive": "0x3000"}]}
        msg = b"[SCP] scp_reserve_memory_ioremap is called, 0x1000, 0x2000"
        self.assertEqual(corroborate_scp(msg + b"\n" + msg + b"\0", replay)["end_exclusive"], "0x3000")
        for bad in [b"", msg.replace(b"[SCP]", b"[other]"), msg.replace(b"0x2000", b"0x2001"),
                    msg + b"\n" + msg.replace(b"0x1000", b"0x1001")]:
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                corroborate_scp(bad, replay)
        with self.assertRaises(ValueError):
            corroborate_scp(msg, {**replay, "matching_layouts": 2})

    def test_dynamic_coverage_against_independent_byte_enumeration(self):
        # Adjacent ranks form one continuous allocation domain. A fixed hole
        # breaks that domain even when it removes a single byte.
        ranks = [(0, 24), (24, 80)]
        for holes in ([], [(18, 19)], [(22, 26)], [(5, 54)], [(3, 7), (36, 47)]):
            available = subtract(ranks, holes)
            for window in [(0, 80), (2, 77), (16, 64)]:
                for size in (1, 4, 7, 16, 25):
                    for alignment in (1, 4, 16):
                        expected = set()
                        for base in range(0, 80, alignment):
                            if window[0] <= base and base + size <= window[1] and all(
                                    base + size <= a or b <= base for a, b in holes):
                                expected.update(range(base, base + size))
                        ranges = possible_allocations(available, [window], size, alignment)
                        self.assertEqual({p for a, b in ranges for p in range(a, b)}, expected)
        for size, alignment in [(0, 4), (1, 0), (1, 3)]:
            with self.assertRaises(ValueError):
                possible_allocations(ranks, ranks, size, alignment)

    def test_candidate_accounting_preserves_holes_and_charges_each_byte_once(self):
        ranks = [(0, 8), (12, 20)]
        exclusions = [("fixed", [(0, 3), (1, 4)]), ("owners", [(2, 5), (7, 13)])]
        totals = account_candidates(ranks, exclusions, [(5, 7), (16, 20)])
        self.assertEqual(totals, {"fixed": 4, "owners": 3, "other_boot_or_linux_exclusions": 3, "candidate": 6})
        self.assertEqual(sum(totals.values()), 16)
        with self.assertRaises(ValueError):
            account_candidates(ranks, exclusions, [(10, 14)])

    def test_replay_top_down_with_hole_and_overlap(self):
        requests = [DynamicRequest("wifi", 6, 8, (0, 32)), DynamicRequest("conn", 4, 8, (0, 32)),
                    DynamicRequest(CMA_NAME, 10, 8, (0, 96))]
        available = [(4, 30), (32, 75), (80, 85)]
        # The last aligned fit for CMA is 64..74. It cannot cross the hole.
        holes = [(16, 20), (24, 30)]
        report, matches, _ = replay_layouts(available, requests, holes, [(64, 74)], (64, 74))
        self.assertEqual(report, {"orders": 6, "complete_orders": 6, "distinct_layouts": 2,
                                  "matching_layouts": 1})
        self.assertEqual(dict(matches[0]), {"wifi": (24, 30), "conn": (16, 20), CMA_NAME: (64, 74)})
        for removed, reserved, named in [(holes[:-1], [(64, 74)], None), (holes, [(64, 73)], None),
                                         (holes, [(64, 74)], (56, 66))]:
            self.assertFalse(replay_layouts(available, requests, removed, reserved, named)[1])
        self.assertIsNone(descending_layout(available, [DynamicRequest("big", 48, 1, (0, 96))]))
        # Swapping two equally sized claims cannot be resolved from holes alone.
        requests[0] = DynamicRequest("wifi", 4, 8, (0, 32))
        report, matches, _ = replay_layouts(available, requests, [(16, 20), (24, 28)], [(64, 74)])
        self.assertEqual(len(matches), 2)

    def test_above_four_gib_and_kernel_children(self):
        ranks, free, owners = lk_layout(fixture())
        self.assertEqual(sum(b-a for a, b in ranks), 6 << 30)
        ram = linux_ram("120000000-12000ffff : System RAM\n  120002000-120002fff : Kernel code")
        self.assertEqual(subtract(intersect(free, ram), owners),
                         [(0x120000000, 0x120002000), (0x120003000, 0x120008000)])

    def test_rejects_unknown_versions_counts_and_conflicts(self):
        cases = ((3084, "<I", 3), (0, "<I", 129), (3088, "<I", 129),
                 (48, "<I", 0), (3096, "<Q", 0x120000000), (32, "<Q", (1 << 64)-4096))
        for off, fmt, value in cases:
            with self.subTest(offset=off, value=value):
                props = fixture()
                struct.pack_into(fmt, props["mblock_info"], off, value)
                with self.assertRaises(ValueError):
                    lk_layout(props)

    def test_ssmr_requires_named_log_and_full_reserved_ram_coverage(self):
        props = {"size": (0x2000).to_bytes(8, "big"), "alignment": (4096).to_bytes(8, "big")}
        banks = [(0x100000000, 0x110000000)]
        log = "[0:swapper]memory-ssmr: resource base=0x100001000, size=0x2000"
        iomem = "100000000-10fffffff : System RAM\n  100001000-100002fff : reserved"
        report = historical_ssmr(log, props, iomem, banks)
        self.assertEqual(report["end_exclusive"], "0x100003000")
        for bad_log, bad_map in ((log.replace("memory-ssmr", "other"), iomem),
                                 (log + "\n" + log.replace("100001000", "100004000"), iomem),
                                 (log.replace("0x2000", "0x4000"), iomem),
                                 (log.replace("100001000", "100001001"), iomem),
                                 (log, iomem.replace("100002fff", "100002ffe")),
                                 (log, iomem.replace("System RAM", "reserved"))):
            with self.assertRaises(ValueError):
                historical_ssmr(bad_log, props, bad_map, banks)

    def test_ssmr_driver_attachment_needs_matching_log_pair_and_consumer(self):
        handle = struct.pack(">I", 15)
        path = "/reserved-memory/" + CMA_NAME
        pool = {"size": struct.pack(">Q", 0x2000), "alignment": struct.pack(">Q", 0x1000),
                "compatible": b"shared-dma-pool\0", "phandle": handle, "reusable": b""}
        consumer = {"compatible": b"mediatek,trusted_mem\0", "memory-region": handle}
        nodes = {"/reserved-memory": {}, path: pool, "/ssmr": consumer}
        banks = [(0x100000000, 0x110000000)]
        iomem = "100000000-10fffffff : System RAM\n  100001000-100002fff : reserved"
        resource = "[ 1.000001] (0)[1:swapper/0]memory-ssmr: resource base=0x100001000, size=0x2000"
        assigned = "[ 1.000002] (0)[1:swapper/0]trusted_mem ssmr: assigned reserved memory node " + CMA_NAME
        pair = resource + "\n" + assigned

        def observed(log=pair, tree=nodes):
            return historical_ssmr(log, tree[path], iomem, banks, nodes=tree)["stock_consumer_attachment_observed"]

        self.assertTrue(observed())
        self.assertTrue(observed(tree={**nodes, path: {**pool, "linux,phandle": handle}}))
        for log in (resource, assigned + "\n" + resource, pair.replace("]trusted_mem", "]untrusted_mem"),
                    pair.replace("]trusted_mem", "]other: trusted_mem"), pair + "\n" + resource,
                    pair.replace("\n", "\nnew boot\n"), pair.replace(CMA_NAME, "other_pool")):
            with self.subTest(log=log):
                self.assertFalse(observed(log=log))
        for changes in ({"/ssmr": {**consumer, "status": b"disabled\0"}},
                        {"/ssmr": {**consumer, "memory-region": handle + handle}},
                        {"/reserved-memory": {"status": b"disabled\0"}},
                        {path: {**pool, "no-map": b""}}, {path: {**pool, "linux,phandle": b"1234"}},
                        {"/other": {"phandle": handle}}, {"/other": {"linux,phandle": handle}}):
            with self.subTest(changes=changes):
                self.assertFalse(observed(tree={**nodes, **changes}))

    def test_lk_checkpoint_binds_releases_to_the_following_handoff(self):
        buffers = {"one": (0x1000, 0x2000), "two": (0x3000, 0x3800)}
        first = "[10] mblock_create mblock start: 0x1000 size: 0x1000 name: one"
        second = "[11] mblock_create mblock start: 0x3000 size: 0x800 name: two"
        checkpoint = "[11] mblock_sanity_check:PASS"
        boot = "[15] booting linux @ 0x1000, ramdisk @ 0x3200 (256)"

        def check(lines):
            return check_lk_release_log("\n".join(lines), buffers, 0x1000, (0x3200, 0x3300))

        good = [first, second, checkpoint, "[12] continuing", boot]
        self.assertEqual(check(good), 1)
        self.assertEqual(check(good + good), 2)
        for lines in ([first, second, boot], [first, checkpoint, boot],
                      [first, first, checkpoint, boot], [first, *good],
                      [first, second.replace("0x800", "0x400"), checkpoint, boot],
                      [first, second, checkpoint.replace("PASS", "FAIL"), boot],
                      [*good[:-1], boot.replace("256", "255")],
                      [*good[:-1], boot.replace("0x1000", "0x1800")],
                      [*good[:-1], "[1] next run", boot]):
            with self.subTest(lines=lines), self.assertRaises(ValueError):
                check(lines)

    def test_final_lk_nodes_require_matching_fixed_owners(self):
        names = ["retained", *sorted(BOOT_BUFFERS)]
        owners = [(i * 4096, (i+1) * 4096) for i in range(len(names))]
        block = bytearray(3096 + len(names) * 152)
        for index, name in enumerate(names):
            offset = 3096 + index * 152
            struct.pack_into("<QQI", block, offset, owners[index][0], 4096, 0)
            block[offset+20:offset+20+len(name)] = name.encode()
        memory = {"/memory": {"mblock_info": block}}
        props = {"reg": struct.pack(">QQ", 0, 4096), "no-map": b""}
        path = "/reserved-memory/mblock-1-retained"
        self.assertEqual(final_lk_owners({**memory, path: props}, owners), dict(zip(names[1:], owners[1:])))
        for changed in ({}, {path: {"reg": props["reg"]}}, {path: {**props, "status": b"disabled\0"}},
                        {path: {**props, "reg": struct.pack(">QQ", 4096, 4096)}},
                        {path.replace("-1-", "-2-"): props},
                        {path: props, path.replace("retained", "unexpected"): props}):
            with self.subTest(nodes=changed), self.assertRaises(ValueError):
                final_lk_owners({**memory, **changed}, owners)

    def test_rejects_inaccessible_or_damaged_map(self):
        for text in ("", "bad line", "00000000-00000000 : reserved",
                     "10-1f : System RAM\n18-20 : System RAM"):
            with self.subTest(text=text), self.assertRaises(ValueError):
                linux_ram(text)
