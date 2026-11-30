"""Contract tests for the GD6 Flasher Desktop bilingual illustrated manuals.

Verifies:
- Markdown manuals (MANUAL.md & MANUAL.en.md) contain all chapters and only
  valid, existing, high-resolution local PNG image references.
- All 14 annotated diagrams/screenshots exist under docs/images/{zh,en}/.
- Word manuals (docs/GD6_Flasher桌面端使用说明书.docx &
  docs/GD6_Flasher_Desktop_User_Manual_EN.docx) open cleanly with python-docx,
  embed the cover icon + all 7 manual figures, enforce fixed table widths, and
  include running headers and PAGE/NUMPAGES footer fields.
"""
from __future__ import annotations

import re
import unittest
from pathlib import Path

from docx import Document
from docx.oxml.ns import qn
from PIL import Image

REPO_ROOT = Path(__file__).resolve().parent.parent
DESKTOP_ROOT = REPO_ROOT / "tools" / "flasher-desktop"
DOCS_DIR = REPO_ROOT / "docs"

EXPECTED_IMAGES = (
    "01-workflow-hardware.png",
    "02-main-overview.png",
    "03-connect-chip.png",
    "04-full-flash.png",
    "05-partition-flash.png",
    "06-flashing-gateway-id.png",
    "07-serial-monitor.png",
)

MANUAL_CASES = (
    (
        "zh",
        DESKTOP_ROOT / "MANUAL.md",
        DOCS_DIR / "GD6_Flasher桌面端使用说明书.docx",
        "GD6 Flasher Windows 桌面端使用说明书",
        "常见问题排查",
    ),
    (
        "en",
        DESKTOP_ROOT / "MANUAL.en.md",
        DOCS_DIR / "GD6_Flasher_Desktop_User_Manual_EN.docx",
        "GD6 Flasher Desktop User Manual (Windows)",
        "Troubleshooting (FAQ)",
    ),
)

MD_IMAGE_RE = re.compile(r"!\[[^\]]*\]\(([^)]+)\)")


class FlasherDesktopManualTests(unittest.TestCase):
    def test_all_expected_images_exist_and_are_high_resolution(self) -> None:
        for lang in ("zh", "en"):
            img_dir = DESKTOP_ROOT / "docs" / "images" / lang
            for name in EXPECTED_IMAGES:
                path = img_dir / name
                self.assertTrue(path.is_file(), f"Missing image: {path}")
                with Image.open(path) as im:
                    w, h = im.size
                    self.assertGreaterEqual(w, 1000, f"Image too narrow ({w}px): {path}")
                    self.assertGreaterEqual(h, 400, f"Image too short ({h}px): {path}")

    def test_markdown_manuals_structure_and_links(self) -> None:
        for lang, md_path, _docx_path, title, faq_marker in MANUAL_CASES:
            with self.subTest(lang=lang):
                self.assertTrue(md_path.is_file(), f"Missing Markdown manual: {md_path}")
                text = md_path.read_text(encoding="utf-8")
                self.assertIn(f"# {title}", text)
                self.assertIn(faq_marker, text)

                refs = MD_IMAGE_RE.findall(text)
                self.assertEqual(len(refs), len(EXPECTED_IMAGES))
                for rel in refs:
                    self.assertTrue(
                        rel.startswith(f"docs/images/{lang}/"),
                        f"Unexpected image path {rel} in {md_path}",
                    )
                    resolved = (md_path.parent / rel).resolve()
                    self.assertTrue(resolved.is_file(), f"Broken image link {rel} in {md_path}")

    def test_docx_manuals_embedded_images_tables_and_headers(self) -> None:
        for lang, _md_path, docx_path, title, faq_marker in MANUAL_CASES:
            with self.subTest(lang=lang):
                self.assertTrue(docx_path.is_file(), f"Missing Word manual: {docx_path}")
                doc = Document(str(docx_path))

                # Cover icon (1) + 7 full-width annotated figures = 8 embedded images
                self.assertEqual(
                    len(doc.inline_shapes),
                    1 + len(EXPECTED_IMAGES),
                    f"Expected 8 inline images in {docx_path}, got {len(doc.inline_shapes)}",
                )

                full_text = "\n".join(p.text for p in doc.paragraphs)
                self.assertIn(title, full_text)
                self.assertIn(faq_marker, full_text)

                # Running header & footer with PAGE / NUMPAGES fields
                sec = doc.sections[0]
                self.assertTrue(sec.different_first_page_header_footer)
                header_text = "\n".join(p.text for p in sec.header.paragraphs)
                self.assertIn("GD6 Flasher", header_text)

                footer_xml = sec.footer._element.xml
                self.assertIn("PAGE", footer_xml)
                self.assertIn("NUMPAGES", footer_xml)

                # Every table uses fixed layout with explicit total width
                self.assertGreaterEqual(len(doc.tables), 10)
                for idx, tbl in enumerate(doc.tables):
                    tbl_pr = tbl._tbl.tblPr
                    layout = tbl_pr.find(qn("w:tblLayout"))
                    self.assertIsNotNone(layout, f"Table {idx} missing w:tblLayout in {docx_path}")
                    self.assertEqual(layout.get(qn("w:type")), "fixed")

    def test_raw_temp_directory_cleaned(self) -> None:
        self.assertFalse(
            (DESKTOP_ROOT / ".manual-raw").exists(),
            "Temporary .manual-raw directory should be removed after manual generation",
        )


if __name__ == "__main__":
    unittest.main()
