"""GitHub-hosted ClamAV database updater for the HexoShield desktop prototype."""
from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import tempfile
from pathlib import Path
from urllib.request import Request, urlopen

RELEASE_BASE = "https://github.com/SaarthakSood/hexosheild-db/releases/download/db"
REQUIRED_FILES = ("main.cvd", "daily.cvd", "bytecode.cvd")
MAX_FILE_BYTES = 256 * 1024 * 1024


def database_dir(home: str | Path | None = None) -> Path:
    return Path(home or Path.home()).expanduser() / ".hexoshield-db"


def database_ready(home: str | Path | None = None) -> bool:
    """Return true only when every installed database matches its manifest."""
    folder = database_dir(home)
    try:
        manifest = json.loads((folder / "database-manifest.json").read_text(encoding="utf-8"))
        if manifest.get("schema_version") != 1 or manifest.get("release_tag") != "db":
            return False
        files = manifest["files"]
        for name in REQUIRED_FILES:
            path = folder / name
            entry = files[name]
            expected_size = entry["size"]
            expected_hash = entry["sha256"]
            if (
                not path.is_file()
                or not isinstance(expected_size, int)
                or isinstance(expected_size, bool)
                or expected_size <= 0
                or path.stat().st_size != expected_size
                or not isinstance(expected_hash, str)
                or not re.fullmatch(r"[0-9a-f]{64}", expected_hash)
            ):
                return False
            digest = hashlib.sha256()
            with path.open("rb") as stream:
                for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                    digest.update(chunk)
            if digest.hexdigest() != expected_hash:
                return False
        return True
    except (OSError, ValueError, TypeError, KeyError):
        return False


def _request(url: str) -> Request:
    return Request(url, headers={"User-Agent": "HexoShield/0.3", "Accept": "application/octet-stream"})


def _open(opener, url: str, timeout: int):
    response = opener(_request(url), timeout=timeout)
    final_url = response.geturl()
    if not final_url.startswith("https://"):
        response.close()
        raise ValueError("The database server redirected to a non-HTTPS address.")
    return response


def download_and_install_database(
    home: str | Path | None = None,
    progress=None,
    opener=None,
) -> dict:
    """Download, verify and transactionally install the three CVD assets."""
    opener = opener or urlopen
    home_path = Path(home or Path.home()).expanduser()
    home_path.mkdir(parents=True, exist_ok=True)

    if progress:
        progress("Downloading GitHub database manifest...")
    with _open(opener, f"{RELEASE_BASE}/database-manifest.json", 45) as response:
        raw_manifest = response.read(64 * 1024 + 1)
    if len(raw_manifest) > 64 * 1024:
        raise ValueError("The database manifest is unexpectedly large.")

    manifest = json.loads(raw_manifest.decode("utf-8"))
    if manifest.get("schema_version") != 1 or manifest.get("release_tag") != "db":
        raise ValueError("The GitHub database manifest has an unsupported schema or release tag.")
    if not isinstance(manifest.get("generated_at"), str) or not manifest["generated_at"]:
        raise ValueError("The database manifest is missing its generation timestamp.")
    entries = manifest.get("files")
    if not isinstance(entries, dict):
        raise ValueError("The database manifest has no file list.")

    validated = {}
    for name in REQUIRED_FILES:
        entry = entries.get(name)
        if not isinstance(entry, dict):
            raise ValueError(f"The manifest is missing {name}.")
        size = entry.get("size")
        digest = entry.get("sha256")
        if not isinstance(size, int) or isinstance(size, bool) or not 0 < size <= MAX_FILE_BYTES:
            raise ValueError(f"The manifest contains an invalid size for {name}.")
        if not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest):
            raise ValueError(f"The manifest contains an invalid SHA-256 for {name}.")
        validated[name] = {"size": size, "sha256": digest}

    stage = Path(tempfile.mkdtemp(prefix=".hexoshield-db-stage-", dir=str(home_path)))
    live = database_dir(home_path)
    backup = home_path / f".hexoshield-db-backup-{os.getpid()}"
    moved_old = False
    try:
        for name in REQUIRED_FILES:
            target = stage / name
            digest = hashlib.sha256()
            total = 0
            if progress:
                progress(f"Downloading and verifying {name}...")
            with _open(opener, f"{RELEASE_BASE}/{name}", 120) as response, target.open("wb") as output:
                while True:
                    chunk = response.read(1024 * 1024)
                    if not chunk:
                        break
                    total += len(chunk)
                    if total > validated[name]["size"]:
                        raise ValueError(f"{name} is larger than its manifest size.")
                    digest.update(chunk)
                    output.write(chunk)
            if total != validated[name]["size"]:
                raise ValueError(f"Size verification failed for {name}.")
            if digest.hexdigest() != validated[name]["sha256"]:
                raise ValueError(f"SHA-256 verification failed for {name}.")
            if progress:
                progress(f"{name} verified.")

        (stage / "database-manifest.json").write_text(
            json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
        )

        if backup.exists():
            shutil.rmtree(backup)
        if live.exists():
            os.replace(live, backup)
            moved_old = True
        try:
            os.replace(stage, live)
        except Exception:
            if moved_old and backup.exists() and not live.exists():
                os.replace(backup, live)
                moved_old = False
            raise

        if moved_old:
            shutil.rmtree(backup, ignore_errors=True)
        if progress:
            progress("All three databases verified and installed.")
        return {
            "directory": str(live),
            "generated_at": manifest["generated_at"],
            "files": validated,
        }
    finally:
        if stage.exists():
            shutil.rmtree(stage, ignore_errors=True)
