import hashlib
import json
import tempfile
import unittest
from io import BytesIO
from pathlib import Path

from app.database import RELEASE_BASE, REQUIRED_FILES, database_dir, database_ready, download_and_install_database


class FakeResponse(BytesIO):
    def __init__(self, data, url):
        super().__init__(data)
        self.url = url

    def geturl(self):
        return self.url


class FakeGitHub:
    def __init__(self, assets, redirect="https://objects.githubusercontent.com/asset"):
        self.assets = assets
        self.redirect = redirect

    def __call__(self, request, timeout=0):
        url = request.full_url
        name = url.rsplit("/", 1)[-1]
        return FakeResponse(self.assets[name], self.redirect)


class DatabaseUpdaterTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.home = Path(self.temp.name)
        self.assets = {
            "main.cvd": b"ClamAV-VDB:18 Dec 2026:62:6900000:90:test\n",
            "daily.cvd": b"ClamAV-VDB:18 Dec 2026:27901:1700000:90:test\n",
            "bytecode.cvd": b"ClamAV-VDB:18 Dec 2026:335:80:90:test\n",
        }
        files = {
            name: {
                "size": len(data),
                "sha256": hashlib.sha256(data).hexdigest(),
            }
            for name, data in self.assets.items()
        }
        self.manifest = {
            "schema_version": 1,
            "release_tag": "db",
            "generated_at": "2026-12-18T00:00:00+00:00",
            "files": files,
        }
        self.assets["database-manifest.json"] = json.dumps(self.manifest).encode()

    def tearDown(self):
        self.temp.cleanup()

    def test_download_verifies_and_installs_all_databases(self):
        result = download_and_install_database(
            home=self.home,
            opener=FakeGitHub(self.assets),
        )
        folder = database_dir(self.home)
        self.assertTrue(database_ready(self.home))
        self.assertEqual(result["directory"], str(folder))
        for name in REQUIRED_FILES:
            self.assertEqual((folder / name).read_bytes(), self.assets[name])
        self.assertTrue((folder / "database-manifest.json").is_file())

    def test_database_ready_rejects_same_size_local_tampering(self):
        download_and_install_database(home=self.home, opener=FakeGitHub(self.assets))
        folder = database_dir(self.home)
        target = folder / "daily.cvd"
        original = target.read_bytes()
        target.write_bytes(b"X" + original[1:])
        self.assertEqual(target.stat().st_size, len(original))
        self.assertFalse(database_ready(self.home))

    def test_corrupt_asset_does_not_replace_existing_database(self):
        download_and_install_database(home=self.home, opener=FakeGitHub(self.assets))
        folder = database_dir(self.home)
        old_main = (folder / "main.cvd").read_bytes()
        corrupt = dict(self.assets)
        corrupt["daily.cvd"] = b"corrupted"
        with self.assertRaisesRegex(ValueError, "Size verification failed"):
            download_and_install_database(home=self.home, opener=FakeGitHub(corrupt))
        self.assertEqual((folder / "main.cvd").read_bytes(), old_main)
        self.assertTrue(database_ready(self.home))

    def test_rejects_non_https_redirect(self):
        with self.assertRaisesRegex(ValueError, "non-HTTPS"):
            download_and_install_database(
                home=self.home,
                opener=FakeGitHub(self.assets, redirect="http://bad.example/file"),
            )


if __name__ == "__main__":
    unittest.main()
