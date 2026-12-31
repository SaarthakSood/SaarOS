import os
import tempfile
import unittest
from unittest.mock import patch
from pathlib import Path

from app.quarantine import _unlink_source, delete_file, list_entries, quarantine_file, restore_file


class QuarantineTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.home = Path(self.temp.name) / "home"
        self.home.mkdir()
        self.source_dir = Path(self.temp.name) / "source"
        self.source_dir.mkdir()
        self.source = self.source_dir / "sample.txt"
        self.source.write_bytes(b"safe test payload")

    def tearDown(self):
        self.temp.cleanup()

    def test_unlink_retries_windows_sharing_violation(self):
        error = PermissionError("sharing violation")
        error.winerror = 32
        with patch.object(Path, "unlink", side_effect=[error, None]) as unlink:
            _unlink_source(self.source)
        self.assertEqual(unlink.call_count, 2)

    def test_quarantine_moves_and_records_file(self):
        entry = quarantine_file(self.source, "Test.Detection", home=self.home)
        self.assertFalse(self.source.exists())
        self.assertEqual(len(list_entries(self.home)), 1)
        self.assertEqual(entry["threat"], "Test.Detection")

    def test_restore_returns_file_without_overwriting(self):
        entry = quarantine_file(self.source, "Test.Detection", home=self.home)
        restored = restore_file(entry["id"], home=self.home)
        self.assertEqual(restored.read_bytes(), b"safe test payload")
        self.assertEqual(list_entries(self.home), [])

    def test_restore_refuses_existing_destination(self):
        entry = quarantine_file(self.source, "Test.Detection", home=self.home)
        self.source.write_bytes(b"do not overwrite")
        with self.assertRaises(FileExistsError):
            restore_file(entry["id"], home=self.home)
        self.assertEqual(self.source.read_bytes(), b"do not overwrite")

    def test_corrupted_quarantine_object_cannot_be_restored_or_deleted(self):
        entry = quarantine_file(self.source, "Test.Detection", home=self.home)
        stored = self.home / ".hexoshield-quarantine" / f'{entry["id"]}.q'
        stored.write_bytes(b"tampered")
        with self.assertRaisesRegex(ValueError, "integrity"):
            restore_file(entry["id"], home=self.home)
        with self.assertRaisesRegex(ValueError, "integrity"):
            delete_file(entry["id"], home=self.home)

    def test_symlink_is_rejected(self):
        link = self.source_dir / "link.txt"
        try:
            link.symlink_to(self.source)
        except (OSError, NotImplementedError):
            self.skipTest("Symlinks are unavailable on this platform.")
        with self.assertRaisesRegex(ValueError, "regular"):
            quarantine_file(link, "Test.Detection", home=self.home)

    def test_hard_link_is_rejected(self):
        link = self.source_dir / "hard.txt"
        try:
            os.link(self.source, link)
        except (OSError, NotImplementedError):
            self.skipTest("Hard links are unavailable on this platform.")
        with self.assertRaisesRegex(ValueError, "hard links"):
            quarantine_file(self.source, "Test.Detection", home=self.home)

    def test_permanent_delete_removes_quarantine_object(self):
        entry = quarantine_file(self.source, "Test.Detection", home=self.home)
        delete_file(entry["id"], home=self.home)
        self.assertEqual(list_entries(self.home), [])
        self.assertFalse((self.home / ".hexoshield-quarantine" / f'{entry["id"]}.q').exists())


if __name__ == "__main__":
    unittest.main()
