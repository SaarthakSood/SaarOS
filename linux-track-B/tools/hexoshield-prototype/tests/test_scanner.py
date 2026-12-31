import os
import tempfile
import unittest
from pathlib import Path

from app.scanner import find_clamav_engine, parse_detection


class ScannerTests(unittest.TestCase):
    def test_parse_detection(self):
        self.assertEqual(
            parse_detection(r"C:\\sample\\eicar.com: Win.Test.EICAR FOUND"),
            {"path": r"C:\\sample\\eicar.com", "threat": "Win.Test.EICAR"},
        )
        self.assertIsNone(parse_detection("Scanned files: 1"))
        self.assertIsNone(parse_detection("file: FOUND"))

    def test_frozen_build_finds_engine_beside_onedir_executable(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            engine_dir = root / "clamav" / "win64"
            engine_dir.mkdir(parents=True)
            engine = engine_dir / ("clamscan.exe" if os.name == "nt" else "clamscan")
            engine.write_text("test")
            found = find_clamav_engine(executable=root / "HexoShield.exe", frozen=True)
            self.assertTrue(Path(found).samefile(engine))

    def test_frozen_build_checks_meipass_and_never_falls_back_to_path(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            bundle = root / "bundle"
            bundle.mkdir()
            engine = bundle / ("clamscan.exe" if os.name == "nt" else "clamscan")
            engine.write_text("test")
            found = find_clamav_engine(executable=root / "HexoShield.exe", meipass=bundle, frozen=True)
            self.assertTrue(Path(found).samefile(engine))
            self.assertIsNone(
                find_clamav_engine(executable=root / "HexoShield.exe", meipass=root / "empty", frozen=True)
            )


if __name__ == "__main__":
    unittest.main()
