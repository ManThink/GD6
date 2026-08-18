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

        copied = build_regions.collect_artifacts(
            "test-env", "EU868", "1.2.3", out, False
        )

        full_rel = "full/GD6-1.2.3-EU868-full.bin"
        self.assertIn(full_rel, copied)
        self.assertIn("firmware/GD6-1.2.3-EU868-firmware.bin", copied)
        self.assertIn("spiffs/GD6-1.2.3-EU868-spiffs.bin", copied)
        self.assertIn("bootloader/GD6-1.2.3-EU868-bootloader.bin", copied)
        self.assertIn("partition-table/GD6-1.2.3-EU868-partition-table.bin", copied)
        self.assertIn("otadata/GD6-1.2.3-EU868-otadata.bin", copied)
        self.assertIn("global_conf/GD6-1.2.3-EU868-global_conf.json", copied)
        self.assertFalse((out / "EU868").exists())
        full_image = (out / "full" / "GD6-1.2.3-EU868-full.bin").read_bytes()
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
        meta = json.loads(
            (out / "build_info" / "GD6-1.2.3-EU868-build_info.json").read_text(
                encoding="utf-8"
            )
        )
        self.assertEqual(meta["flash_size"], "8MB")
        self.assertEqual(meta["full_image"], full_rel)

    def test_missing_fresh_source_rejects_stale_destination(self):
        out = self.root / "out"
        (self.build_dir / "bootloader.bin").unlink()
        stale_bootloader = out / "bootloader" / "GD6-1.2.3-EU868-bootloader.bin"
        stale_bootloader.parent.mkdir(parents=True)
        stale_bootloader.write_bytes(b"STALE")
        stale_full = out / "full" / "GD6-1.2.3-EU868-full.bin"
        stale_full.parent.mkdir(parents=True)
        stale_full.write_bytes(b"STALE")

        with self.assertRaises(SystemExit):
            build_regions.collect_artifacts(
                "test-env", "EU868", "1.2.3", out, False
            )

        self.assertFalse(stale_bootloader.exists())
        self.assertFalse(stale_full.exists())

    def test_fs_only_does_not_create_full_image(self):
        out = self.root / "out"

        copied = build_regions.collect_artifacts(
            "test-env", "EU868", "1.2.3", out, True
        )

        meta = json.loads(
            (out / "build_info" / "GD6-1.2.3-EU868-build_info.json").read_text(
                encoding="utf-8"
            )
        )
        self.assertIsNone(meta["full_image"])
        self.assertIn("spiffs/GD6-1.2.3-EU868-spiffs.bin", copied)
        self.assertFalse((out / "full").exists())
        self.assertFalse((out / "firmware").exists())

    def test_regions_share_type_directories(self):
        out = self.root / "dist"

        for region in ("EU868", "US915"):
            build_regions.collect_artifacts(
                "test-env", region, "1.2.3", out, False
            )

        self.assertEqual(
            sorted(p.name for p in (out / "full").glob("*-full.bin")),
            ["GD6-1.2.3-EU868-full.bin", "GD6-1.2.3-US915-full.bin"],
        )
        self.assertEqual(
            sorted(p.name for p in (out / "firmware").glob("*-firmware.bin")),
            ["GD6-1.2.3-EU868-firmware.bin", "GD6-1.2.3-US915-firmware.bin"],
        )
        self.assertFalse((out / "EU868").exists())
        self.assertFalse((out / "US915").exists())

    def test_removes_legacy_region_directory_artifacts(self):
        out = self.root / "dist"
        legacy = out / "EU868"
        legacy.mkdir(parents=True)
        (legacy / "GD6-1.2.3-EU868-firmware.bin").write_bytes(b"OLD")
        (legacy / "build_info.json").write_text("{}\n", encoding="utf-8")

        build_regions.collect_artifacts("test-env", "EU868", "1.2.3", out, False)

        self.assertFalse(legacy.exists())
        self.assertTrue((out / "firmware" / "GD6-1.2.3-EU868-firmware.bin").is_file())


if __name__ == "__main__":
    unittest.main()
