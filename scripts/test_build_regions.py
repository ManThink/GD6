import json
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from scripts import build_regions


class MergeFullImageTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def part(self, name, data):
        path = self.root / name
        path.write_bytes(data)
        return path

    def test_merges_at_offsets_and_fills_gaps(self):
        out = self.root / "full.bin"
        parts = [
            ("bootloader", self.part("boot.bin", b"BOOT"), 0x0),
            ("partition-table", self.part("part.bin", b"PART"), 0x20),
            ("otadata", self.part("ota.bin", b"OTA"), 0x30),
        ]
        build_regions.merge_full_image(parts, out, image_size=0x40)
        data = out.read_bytes()
        self.assertEqual(len(data), 0x40)
        self.assertEqual(data[0:4], b"BOOT")
        self.assertEqual(data[0x20:0x24], b"PART")
        self.assertEqual(data[0x30:0x33], b"OTA")
        self.assertEqual(data[4:0x20], b"\xff" * (0x20 - 4))

    def test_missing_input_removes_stale_output(self):
        out = self.root / "full.bin"
        out.write_bytes(b"stale")
        with self.assertRaises(SystemExit):
            build_regions.merge_full_image(
                [("firmware", self.root / "missing.bin", 0)], out, image_size=16
            )
        self.assertFalse(out.exists())

    def test_overlap_is_rejected_without_output(self):
        out = self.root / "full.bin"
        with self.assertRaises(SystemExit):
            build_regions.merge_full_image(
                [
                    ("a", self.part("a.bin", b"1234"), 0),
                    ("b", self.part("b.bin", b"5678"), 2),
                ],
                out,
                image_size=16,
            )
        self.assertFalse(out.exists())

    def test_out_of_bounds_is_rejected_without_output(self):
        out = self.root / "full.bin"
        with self.assertRaises(SystemExit):
            build_regions.merge_full_image(
                [("a", self.part("a.bin", b"1234"), 14)], out, image_size=16
            )
        self.assertFalse(out.exists())


class CollectArtifactsTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.build_dir = self.root / ".pio" / "build" / "test-env"
        self.build_dir.mkdir(parents=True)
        for rel, data in (
            ("bootloader.bin", b"BOOT"),
            ("partition_table/partition-table.bin", b"PART"),
            ("ota_data_initial.bin", b"OTA"),
            ("firmware.bin", b"FIRMWARE"),
            ("spiffs.bin", b"SPIFFS"),
        ):
            path = self.build_dir / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        active_conf = self.root / "data" / "global_conf.json"
        active_conf.parent.mkdir(parents=True)
        active_conf.write_text("{}\n", encoding="utf-8")

        self.root_patch = mock.patch.object(build_regions, "ROOT", self.root)
        self.conf_patch = mock.patch.object(build_regions, "ACTIVE_CONF", active_conf)
        self.root_patch.start()
        self.conf_patch.start()

    def tearDown(self):
        self.conf_patch.stop()
        self.root_patch.stop()
        self.tmp.cleanup()

    def test_collects_full_image_and_metadata(self):
        out = self.root / "out"
        full_dir = self.root / "full"

        copied = build_regions.collect_artifacts(
            "test-env", "EU868", "1.2.3", out, False, full_dir=full_dir
        )

        full_name = "GD6-1.2.3-EU868-full.bin"
        full_rel = "full/%s" % full_name
        self.assertIn(full_rel, copied)
        self.assertFalse((out / full_name).exists())
        full_image = (full_dir / full_name).read_bytes()
        self.assertEqual(len(full_image), 8 * 1024 * 1024)
        for offset, expected in (
            (0x0, b"BOOT"),
            (0x8000, b"PART"),
            (0xF000, b"OTA"),
            (0x20000, b"FIRMWARE"),
            (0x5A0000, b"SPIFFS"),
        ):
            self.assertEqual(full_image[offset:offset + len(expected)], expected)
        for gap_start in (0x4, 0x8004, 0xF003, 0x20008, 0x5A0006):
            self.assertEqual(full_image[gap_start:gap_start + 16], b"\xff" * 16)
        meta = json.loads((out / "build_info.json").read_text(encoding="utf-8"))
        self.assertEqual(meta["flash_size"], "8MB")
        self.assertEqual(meta["full_image"], full_rel)

    def test_missing_fresh_source_rejects_stale_destination(self):
        out = self.root / "out"
        full_dir = self.root / "full"
        out.mkdir()
        full_dir.mkdir()
        (self.build_dir / "bootloader.bin").unlink()
        stale_bootloader = out / "GD6-1.2.3-EU868-bootloader.bin"
        stale_bootloader.write_bytes(b"STALE")
        stale_full = full_dir / "GD6-1.2.3-EU868-full.bin"
        stale_full.write_bytes(b"STALE")

        with self.assertRaises(SystemExit):
            build_regions.collect_artifacts(
                "test-env", "EU868", "1.2.3", out, False, full_dir=full_dir
            )

        self.assertFalse((out / "GD6-1.2.3-EU868-full.bin").exists())
        self.assertFalse(stale_full.exists())

    def test_fs_only_does_not_create_full_image(self):
        out = self.root / "out"
        full_dir = self.root / "full"

        build_regions.collect_artifacts(
            "test-env", "EU868", "1.2.3", out, True, full_dir=full_dir
        )

        meta = json.loads((out / "build_info.json").read_text(encoding="utf-8"))
        self.assertIsNone(meta["full_image"])
        self.assertEqual(list(out.glob("*-full.bin")), [])
        self.assertEqual(list(full_dir.glob("*-full.bin")), [])

    def test_regions_share_one_full_image_directory(self):
        out_root = self.root / "dist"
        full_dir = out_root / "full"

        for region in ("EU868", "US915"):
            build_regions.collect_artifacts(
                "test-env",
                region,
                "1.2.3",
                out_root / region,
                False,
                full_dir=full_dir,
            )

        names = sorted(p.name for p in full_dir.glob("*-full.bin"))
        self.assertEqual(
            names,
            ["GD6-1.2.3-EU868-full.bin", "GD6-1.2.3-US915-full.bin"],
        )
        self.assertEqual(list((out_root / "EU868").glob("*-full.bin")), [])
        self.assertEqual(list((out_root / "US915").glob("*-full.bin")), [])


if __name__ == "__main__":
    unittest.main()
