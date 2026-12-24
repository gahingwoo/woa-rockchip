# SPDX-License-Identifier: GPL-2.0-only
import os, struct, sys, tempfile, unittest, uuid
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import make_package as mp

B = mp.load_boards()


def image(tmp, name, stamp):
    p = os.path.join(tmp, name)
    with open(p, "wb") as f:
        f.write(b"\0" * 4096 + stamp.encode() + b"0.7.0\0" + b"\xff" * 4096)
    return p


def capsule(tmp, name, guid):
    body = b"payload" * 100
    p = os.path.join(tmp, name)
    with open(p, "wb") as f:
        f.write(uuid.UUID(guid).bytes_le + struct.pack("<III", 28, 0x50000, 28 + len(body)) + body)
    return p


class T(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()

    def test_version(self):
        self.assertEqual(mp.version_u32("0.7.0")[0], 0x000700FF)
        self.assertEqual(mp.version_u32("v0.7.1-rc2"), (0x00070102, "0.7.1.2"))
        self.assertLess(mp.version_u32("0.7.0-rc3")[0], mp.version_u32("0.7.0")[0])
        self.assertLess(mp.version_u32("0.7.0")[0], mp.version_u32("0.7.1-rc1")[0])
        for bad in ("0.7", "0.3.0-tspi3m.1", "300.0.0", "0.7.0-rc0"):
            self.assertRaises(mp.Refused, mp.version_u32, bad)

    def test_guids_differ(self):
        self.assertEqual(len({b["fw_class"] for b in B.values()}), len(B))

    def test_image_ok(self):
        out = os.path.join(self.tmp, "pkg")
        info = mp.make("tspi3m", "0.7.0", image(self.tmp, "TaishanPi3M-emmc-edk2-0.7.0.img", "rk3576-TaishanPi3M-"), out)
        inf = open(os.path.join(out, info["inf"]), newline="").read()
        g = B["tspi3m"]["fw_class"]
        self.assertIn("UEFI\\RES_{%s}" % g, inf)
        self.assertIn("HKR,,FirmwareVersion,%REG_DWORD%,0x000700FF", inf)
        self.assertIn("HKR,,FirmwareFilename,,%13%\\rkfw-tspi3m-0.7.0.bin", inf)
        self.assertIn("Class       = Firmware\r\n", inf)
        self.assertNotIn("@", inf)
        self.assertTrue(os.path.exists(os.path.join(out, info["payload"])))
        for other in B:
            if other != "tspi3m":
                self.assertNotIn(B[other]["fw_class"], inf)

    def test_other_board_refused(self):
        p = image(self.tmp, "CM5IO-emmc-edk2-0.7.0.img", "rk3576-CM5IO-")
        self.assertRaises(mp.Refused, mp.make, "tspi3m", "0.7.0", p, os.path.join(self.tmp, "o"))
        self.assertFalse(os.path.exists(os.path.join(self.tmp, "o")))

    def test_renamed_other_board_refused(self):
        p = image(self.tmp, "TaishanPi3M-emmc-edk2-0.7.0.img", "rk3576-CM5IO-")
        self.assertRaises(mp.Refused, mp.make, "tspi3m", "0.7.0", p, os.path.join(self.tmp, "o"))

    def test_no_stamp_and_unknown_refused(self):
        p = image(self.tmp, "TaishanPi3M-emmc-edk2-0.7.0.img", "nothing")
        self.assertRaises(mp.Refused, mp.make, "tspi3m", "0.7.0", p, os.path.join(self.tmp, "o"))
        self.assertRaises(mp.Refused, mp.make, "nope", "0.7.0", p, os.path.join(self.tmp, "o"))

    def test_capsule(self):
        ok = capsule(self.tmp, "fw.cap", B["cm5io"]["fw_class"])
        self.assertEqual(mp.make("cm5io", "0.7.0", ok, os.path.join(self.tmp, "c"))["payload_kind"], "capsule")
        self.assertRaises(mp.Refused, mp.make, "rock4d", "0.7.0", ok, os.path.join(self.tmp, "d"))

    def test_cli(self):
        p = image(self.tmp, "CM5IO-emmc-edk2-0.7.0.img", "rk3576-CM5IO-")
        self.assertEqual(mp.main(["--board", "tspi4m", "--version", "0.7.0", "--payload", p, "--out", os.path.join(self.tmp, "x")]), 2)
        self.assertEqual(mp.main(["--board", "cm5io", "--version", "0.7.0", "--payload", p, "--out", os.path.join(self.tmp, "y")]), 0)


if __name__ == "__main__":
    unittest.main()
