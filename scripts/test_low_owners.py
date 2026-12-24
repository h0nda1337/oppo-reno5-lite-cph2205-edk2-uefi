# SPDX-License-Identifier: BSD-2-Clause
"""Replay the public geometry independently of any private capture."""
import json
import unittest
from unittest.mock import patch

import inspect_low_owners as low
from inspect_lk_memory import DynamicRequest
from inspect_ram_budget import spans


def inputs():
    data = json.loads((low.EVIDENCE / 'low-owners-2026-12-24.json').read_text(encoding='ascii'))
    rows = data['requests']
    requests = [DynamicRequest(key, rows[name]['size_kib'] * 1024, rows[name]['alignment_kib'] * 1024,
                               spans([rows[name]['window']])[0]) for key, name in low.LABELS.items()]
    return data, spans(data['candidates']), spans(data['barriers']), requests


class LowOwnersTests(unittest.TestCase):
    def test_replay(self):
        data, candidates, protected, requests = inputs()
        model = low.classify(candidates, protected, requests)
        self.assertEqual(model, {k: data[k] for k in model})
        sec = low.isolation.report(low.rows(low.EVIDENCE / 'lk-isolation-cph2205-2026-12-24.txt'))
        self.assertEqual([low.trace.kib([r]) for r in candidates], sec['low_kib'])
        self.assertEqual(sec['fault_mask'], data['isolation_fault_mask'])
        self.assertEqual(data['candidate_kib'], 564800)
        self.assertEqual(sum(item['kib'] for item in model['groups']), 564800)
        self.assertEqual(model['requests']['SSPM']['reachable_kib'], 564800)
        self.assertEqual(model['requests']['SSPM']['size_kib'], 5184)
        self.assertEqual(spans(model['only_sspm']), [(0x47d80000, 0x47dd0000),
                                                     (0x47fd0000, 0x48000000),
                                                     (0x48600000, 0x48a00000)])
        self.assertEqual(low.trace.kib(spans(model['only_sspm'])), 4608)
        self.assertEqual((model['clear_kib'], data['observed_recovery_overlap_kib'], data['added_kib']),
                         (0, 0, 0))

    def test_guard_inside_claim_outside_candidate(self):
        # Keeping the barrier at an adjacent address can exclude the only
        # aligned base. The candidate itself never intersects that barrier.
        base = low.LOW[0]
        end = base + 0x20000
        request = DynamicRequest('test', 0x20000, 0x10000, (base, end))
        tail = [(end - 4096, end)]
        self.assertEqual(low.by_start(request, [(base, base + 4096)], tail), (0, []))
        self.assertEqual(low.by_start(request, [(end, end + 4096)], tail), (1, tail))
        self.assertEqual(low.by_start(request, [], [(end, end + 4096)]), (0, []))
        self.assertEqual(low.by_start(request._replace(window=(base, end - 1), size=0x1f000),
                                      [], tail), (0, []))

    def test_reject_invalid_evidence(self):
        _, windows, fixed, requests = inputs()
        for changed in ([], windows * 2, [fixed[0]], [low.rank.HIGH], [(low.LOW[0], low.LOW[0] + 1)]):
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                low.classify(changed, fixed, requests)
        for change in (dict(size=0), dict(alignment=0), dict(alignment=0x30000),
                       dict(window=(0, 0x50000000)), dict(size=4097)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                low.by_start(requests[0]._replace(**change), fixed, windows)
        with self.assertRaises(ValueError):
            low.classify(windows, fixed, requests[:-1] + [requests[0]])
        with patch.object(low.lk, 'possible_allocations', return_value=[low.LOW]), self.assertRaises(ValueError):
            low.classify(windows, fixed, requests)


if __name__ == '__main__':
    unittest.main()
