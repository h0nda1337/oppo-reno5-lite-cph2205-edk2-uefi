# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic fixtures only. Never commit device captures."""
import contextlib
import io
import struct
import unittest
from unittest.mock import patch

import inspect_dsp_memory as dsp


BUFFERS = {"logo_db_addr_pa": (0x7e800000, 0x7f800000), "scratch_addr_mb": (0x48000000, 0x48100000)}
RAMDISK = (0x51000000, 0x51001000)
LANGUAGE = """
[0] welcome to lk
[3] mblock_reserve-R start: 0x7e800000, sz: 0x1000000 map:0 name:logo_db_addr_pa
[9] set_boot_info_to_rpmb: secureboot_state:1 lock_state:1 boot_mode:2
[10] [PROFILE] ::: lvl(1) load recovery image takes 1 ms
[11] DISABLE SCP
[11] [PROFILE] ::: lvl(1) load scp takes 0 ms
[11] [ccci] recovery mode, no need load modem
[12] [PROFILE] ::: lvl(2) load modem image takes 1 ms
[12] [adsp] recovery mode, no need to load adsp
[12] [PROFILE] ::: lvl(2) load adsp takes 0 ms
""".lstrip()
PANIC = LANGUAGE + "[14] panic (caller 0x1000): decompress kernel image fail!!!\n"
COMPLETE = LANGUAGE + """[15] [SCP] set core status=disabled
[16] [adsp] set status=disabled
[20] mblock_create mblock start: 0x48000000 size: 0x100000 name: scratch_addr_mb
[20] mblock_create mblock start: 0x7e800000 size: 0x1000000 name: logo_db_addr_pa
[20] mblock_sanity_check:PASS
[21] booting linux @ 0x40080000, ramdisk @ 0x51000000 (4096)
"""


def check(text):
    return dsp.check_runs(text, BUFFERS, RAMDISK)


class RunTests(unittest.TestCase):
    def test_mixed_sequences(self):
        other = "\n".join(LANGUAGE.replace("boot_mode:2", "boot_mode:99").splitlines()[:3]) + "\n"
        other += "[10] load modem image in fastboot mode to get radio version\n"
        result = check(other + COMPLETE + "[PMIC]Preloader Start\n" + PANIC + COMPLETE)
        self.assertEqual(result, {"complete_recovery_sequences": 2, "aborted_before_handoff": 1})

    def test_missing_or_duplicated_event(self):
        lines = COMPLETE.splitlines(True)
        for index, line in enumerate(lines):
            with self.subTest(index=index):
                with self.assertRaises(ValueError):
                    check(COMPLETE.replace(line, ""))
                if index:
                    with self.assertRaises(ValueError):
                        check(COMPLETE.replace(line, line * 2))

    def test_no_splicing(self):
        for fragment in (PANIC, LANGUAGE, COMPLETE + LANGUAGE, COMPLETE + PANIC[:-9],
                         COMPLETE.replace("[12] [adsp]", "[0] welcome to lk\n[12] [adsp]"),
                         COMPLETE.replace("[12] [adsp]", "[PMIC]Preloader Start\n[12] [adsp]"),
                         COMPLETE.replace("[15]", "[4] ignored\n[15]"),
                         COMPLETE + "[25] ENABLE SCP\n", COMPLETE + "ENABLE SCP\n",
                         COMPLETE + "[bad] ENABLE SCP\n"):
            with self.subTest(length=len(fragment)), self.assertRaises(ValueError):
                check(fragment)

    def test_conflict(self):
        for before, after in (("boot_mode:2", "boot_mode:0"), ("load scp takes 0", "load scp takes 1"),
                              ("[16]", "[14]"), ("[15]", "[15] ENABLE SCP\n[15]"),
                              ("DISABLE SCP", "ENABLE SCP"), ("status=disabled", "status=okay"),
                              ("0x7e800000", "0x7e810000"), ("0x48000000", "0x48001000"),
                              ("0x40080000", "0x40090000"), ("4096", "8192"),
                              ("[15] [SCP]", "[15] [adsp] set status=disabled\n[15] [SCP]")):
            with self.subTest(before=before), self.assertRaises(ValueError):
                check(COMPLETE + COMPLETE.replace(before, after))

    def test_conflicting_loads_and_whitespace(self):
        for message in ("ENABLE  SCP", "[ccci] normal mode, load modem", "enable\tADSP",
                        "SCP core 1 enabled", "load modem image in fastboot mode to get radio version",
                        "[ccci]load_modem_image", "modem firmware loaded", "loading SCP firmware",
                        "[PROFILE] ::: lvl(1) load   adsp takes 0 ms", "  [ SCP ] set core status=enabled"):
            with self.subTest(message=message), self.assertRaises(ValueError):
                check(COMPLETE.replace("[15]", "[12] " + message + "\n[15]"))
        with self.assertRaises(ValueError):
            check(COMPLETE.replace("DISABLE SCP", "DISABLE   SCP"))
        with self.assertRaises(ValueError):
            check(COMPLETE.replace("[15]", "[12]\tload modem firmware\n[15]"))


def consumers():
    bus = {"ranges": b"", "#size-cells": struct.pack(">I", 2), "#address-cells": struct.pack(">I", 2)}
    nodes = {
        "/soc": bus, "/reserved-memory": bus.copy(),
        "/chosen": {"atag,boot": struct.pack("<4I", 3, 0x41000802, 2, 2),
                    "atag,mdinfo": struct.pack("<3I", 3, 0x41000806, 0),
                    "ccci,modem_info_v2": bytes(48)},
        "/mddriver": {"ccci,modem_info_v2": bytes(48)},
        dsp.ADSP_NODE: {"compatible": b"mediatek,audio_dsp\0", "status": b"disabled",
                        "reg": struct.pack(">QQ", 0x10600000, 0x10000)},
        dsp.SCP_NODE: {"compatible": b"mediatek,scp\0", "status": b"disabled",
                       "reg": struct.pack(">QQ", 0x10500000, 0x80000),
                       "core_1": b"enable\0", "scp_mem_key": b"mediatek,reserve-memory-scp_share\0"},
        "/snd_audio_dsp": {"compatible": b"mediatek,snd_audio_dsp\0"}}
    for name, size, align, span in (
            ("reserve-memory-adsp_share", 0x1000000, 0x10000, 0x40000000),
            ("reserve-memory-scp_share", 0x380000, 0x1000000, 0x50000000)):
        nodes["/reserved-memory/" + name] = {
            "compatible": b"mediatek," + name.encode() + b"\0", "no-map": b"",
            "alignment": struct.pack(">Q", align), "size": struct.pack(">Q", size),
            "alloc-ranges": struct.pack(">QQ", 0x40000000, span)}
    return nodes


def blob(copies=1, children=0):
    prop = struct.pack(">3I", 3, 0, 0)
    child = struct.pack(">I4sI", 1, b"abc\0", 2)
    body = struct.pack(">II", 1, 0) + prop * copies + child * children + struct.pack(">II", 2, 9)
    header = struct.pack(">10I", 0xd00dfeed, 58 + len(body), 56, 56 + len(body),
                         40, 17, 16, 0, 2, len(body))
    return header + bytes(16) + body + b"x\0"


class TreeTests(unittest.TestCase):
    def test_active_requests_with_disabled_consumers(self):
        dsp.check_fdt(consumers())

    def test_binding_changes(self):
        for path, key, value in ((dsp.SCP_NODE, "status", b"okay\0"), (dsp.ADSP_NODE, "status", None),
                                 (dsp.SCP_NODE, "scp_mem_key", b"wrong\0"),
                                 ("/chosen", "atag,boot", bytes(16)), ("/mddriver", "ccci,modem_info_v2", None),
                                 ("/reserved-memory/" + dsp.SCP_REQUEST, "reg", bytes(16)),
                                 ("/reserved-memory/" + dsp.ADSP_REQUEST, "status", b"disabled"),
                                 ("/reserved-memory/" + dsp.ADSP_REQUEST, "size", bytes(8)),
                                 ("/reserved-memory/" + dsp.SCP_REQUEST, "no-map", None),
                                 ("/soc", "ranges", bytes(8)), ("/chosen@0", "atag,boot", b""),
                                 ("/alias", "compatible", b"strange\0mediatek,scp\0"),
                                 ("/alias", "scp_mem_key", b"wrong\0"),
                                 ("/soc/test", "reg", struct.pack(">QQ", 0x10600010, 0x20)),
                                 ("/soc/test", "reg", struct.pack(">QQ", (1 << 64)-1, 2))):
            nodes = consumers()
            if value is None:
                del nodes[path][key]
            else:
                nodes.setdefault(path, {})[key] = value
            with self.subTest(path=path, key=key), self.assertRaises(ValueError):
                dsp.check_fdt(nodes)

    def test_dictionary_collisions(self):
        self.assertEqual(dsp.parse_recovery_fdt(blob()), {"/": {"x": b""}})
        for raw in (blob(2), blob(children=2), blob() + bytes(4), blob()[:-1]):
            with self.assertRaises(ValueError):
                dsp.parse_recovery_fdt(raw)


def replay():
    other = ["wifi-reserve-memory", "consys-reserve-memory", "reserve-memory-sspm_share",
             "ssmr-reserved-cma_memory"]
    return {"orders": 720, "complete_orders": 720, "distinct_layouts": 2, "matching_layouts": 1,
            "placements": [
                {"request": dsp.ADSP_REQUEST, "base": "0x7e800000", "end_exclusive": "0x7f800000",
                 "lk_owner_bytes": 16777216, "lk_free_bytes": 0},
                {"request": dsp.SCP_REQUEST, "base": "0x8f000000", "end_exclusive": "0x8f380000",
                 "lk_owner_bytes": 0, "lk_free_bytes": 3670016},
                *({"request": name} for name in other)]}


class ReplayTests(unittest.TestCase):
    def test_unique_geometry(self):
        result = dsp.check_replay(replay())
        self.assertEqual(result[dsp.ADSP_REQUEST]["lk_owner_bytes"], 16 << 20)
        self.assertEqual(result[dsp.SCP_REQUEST]["lk_free_bytes"], 0x380000)

    def test_ambiguous_or_different(self):
        for key in ("orders", "complete_orders", "distinct_layouts", "matching_layouts"):
            report = replay()
            report[key] += 1
            with self.assertRaises(ValueError):
                dsp.check_replay(report)
        for index, key, value in ((1, "request", dsp.ADSP_REQUEST), (0, "lk_owner_bytes", 0),
                                  (0, "base", "0x7d800000"), (1, "lk_free_bytes", 0)):
            report = replay()
            report["placements"][index][key] = value
            with self.assertRaises(ValueError):
                dsp.check_replay(report)

    def test_redacted_errors(self):
        error = io.StringIO()
        with patch("sys.argv", ["tool", "never-print", "io", "log"]), \
                patch.object(dsp.Path, "read_bytes", side_effect=OSError("never-print")), \
                contextlib.redirect_stderr(error), self.assertRaises(SystemExit) as result:
            dsp.main()
        self.assertEqual(result.exception.code, 1)
        self.assertNotIn("never-print", error.getvalue())


if __name__ == "__main__":
    unittest.main()
