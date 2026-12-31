"""Local, user-controlled quarantine storage for HexoShield."""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import stat
import tempfile
import time
import uuid
from datetime import datetime, timezone
from pathlib import Path

MANIFEST = "index.json"
MAX_ENTRIES = 200


def quarantine_dir(home: str | Path | None = None) -> Path:
    return Path(home or Path.home()).expanduser() / ".hexoshield-quarantine"


def _digest(path: Path) -> tuple[str, int]:
    h = hashlib.sha256()
    size = 0
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
            size += len(chunk)
    return h.hexdigest(), size


def _unlink_source(path: Path) -> None:
    """Remove a verified source, retrying transient Windows sharing violations."""
    for attempt in range(6):
        try:
            path.unlink()
            return
        except PermissionError as exc:
            if getattr(exc, "winerror", None) != 32 or attempt == 5:
                raise
            # Windows Defender and indexers can briefly hold a just-read file.
            time.sleep(0.05 * (2 ** attempt))


def _load(root: Path) -> dict:
    path = root / MANIFEST
    if not path.exists():
        return {"schema_version": 1, "entries": []}
    data = json.loads(path.read_text(encoding="utf-8"))
    if data.get("schema_version") != 1 or not isinstance(data.get("entries"), list):
        raise ValueError("The quarantine index is invalid. Do not modify its files manually.")
    return data


def _save(root: Path, data: dict) -> None:
    root.mkdir(parents=True, exist_ok=True)
    try:
        os.chmod(root, 0o700)
    except OSError:
        pass
    fd, name = tempfile.mkstemp(prefix=".index-", suffix=".tmp", dir=str(root))
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            json.dump(data, stream, indent=2)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
        try:
            os.chmod(name, 0o600)
        except OSError:
            pass
        os.replace(name, root / MANIFEST)
    finally:
        if os.path.exists(name):
            os.unlink(name)


def list_entries(home: str | Path | None = None) -> list[dict]:
    root = quarantine_dir(home)
    if not root.exists():
        return []
    return list(_load(root)["entries"])


def _entry_file(root: Path, entry: dict) -> Path:
    ident = entry.get("id", "")
    if not isinstance(ident, str) or len(ident) != 32 or any(c not in "0123456789abcdef" for c in ident):
        raise ValueError("Invalid quarantine entry identifier.")
    return root / f"{ident}.q"


def quarantine_file(path: str | Path, threat: str, home: str | Path | None = None) -> dict:
    source = Path(path).expanduser()
    try:
        info = source.lstat()
    except OSError as exc:
        raise ValueError(f"Cannot access detected file: {exc}") from exc
    if stat.S_ISLNK(info.st_mode) or not stat.S_ISREG(info.st_mode):
        raise ValueError("Only regular, non-symlink files can be quarantined.")
    if getattr(info, "st_nlink", 1) != 1:
        raise ValueError("Files with multiple hard links cannot be quarantined.")
    source = source.resolve(strict=True)
    root = quarantine_dir(home).resolve()
    try:
        source.relative_to(root)
        raise ValueError("A file already inside quarantine cannot be quarantined again.")
    except ValueError as exc:
        if str(exc).startswith("A file already"):
            raise
    flags = os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0)
    fd = os.open(str(source), flags)
    try:
        opened = os.fstat(fd)
        current = source.lstat()
        if (opened.st_dev, opened.st_ino) != (current.st_dev, current.st_ino):
            raise ValueError("The file changed while quarantine was starting.")
        if not stat.S_ISREG(opened.st_mode) or getattr(opened, "st_nlink", 1) != 1:
            raise ValueError("The detected file is not a safe single-link regular file.")
        root.mkdir(parents=True, exist_ok=True)
        data = _load(root)
        if len(data["entries"]) >= MAX_ENTRIES:
            raise ValueError("Quarantine is full. Delete old items before adding more.")
        ident = uuid.uuid4().hex
        stored = root / f"{ident}.q"
        digest = hashlib.sha256()
        size = 0
        out_fd = os.open(str(stored), os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        try:
            with os.fdopen(os.dup(fd), "rb") as inp, os.fdopen(out_fd, "wb") as out:
                for chunk in iter(lambda: inp.read(1024 * 1024), b""):
                    out.write(chunk)
                    digest.update(chunk)
                    size += len(chunk)
                out.flush()
                os.fsync(out.fileno())
        except Exception:
            try:
                stored.unlink()
            except OSError:
                pass
            raise
        after_copy = os.fstat(fd)
        actual_hash, actual_size = _digest(stored)
        if (after_copy.st_size != opened.st_size or after_copy.st_mtime_ns != opened.st_mtime_ns
                or size != opened.st_size or actual_size != size or digest.hexdigest() != actual_hash):
            stored.unlink(missing_ok=True)
            raise ValueError("Quarantine copy verification failed.")
        entry = {
            "id": ident,
            "created_at": datetime.now(timezone.utc).isoformat(),
            "original_path": str(source),
            "threat": str(threat)[:256],
            "size": size,
            "sha256": actual_hash,
            "mode": stat.S_IMODE(opened.st_mode),
        }
        data["entries"].append(entry)
        _save(root, data)
        os.close(fd)
        fd = None
        try:
            latest = source.lstat()
            if ((latest.st_dev, latest.st_ino) != (opened.st_dev, opened.st_ino)
                    or latest.st_size != opened.st_size
                    or latest.st_mtime_ns != opened.st_mtime_ns):
                raise ValueError("The original file changed before it could be moved.")
            _unlink_source(source)
        except Exception:
            data["entries"] = [item for item in data["entries"] if item.get("id") != ident]
            try:
                _save(root, data)
            finally:
                stored.unlink(missing_ok=True)
            raise
        return entry
    finally:
        if fd is not None:
            os.close(fd)


def restore_file(ident: str, home: str | Path | None = None) -> Path:
    root = quarantine_dir(home).resolve()
    data = _load(root)
    entry = next((item for item in data["entries"] if item.get("id") == ident), None)
    if entry is None:
        raise ValueError("Quarantine item was not found.")
    stored = _entry_file(root, entry)
    info = stored.lstat()
    if stat.S_ISLNK(info.st_mode) or not stat.S_ISREG(info.st_mode):
        raise ValueError("Quarantine object is not a regular file.")
    digest, size = _digest(stored)
    if size != entry.get("size") or digest != entry.get("sha256"):
        raise ValueError("Quarantine integrity check failed. Restore was blocked.")
    destination = Path(entry["original_path"])
    if destination.exists() or destination.is_symlink():
        raise FileExistsError(f"Restore destination already exists: {destination}")
    if not destination.parent.is_dir():
        raise FileNotFoundError(f"Original folder no longer exists: {destination.parent}")
    fd, temp_name = tempfile.mkstemp(prefix=".hexoshield-restore-", dir=str(destination.parent))
    try:
        with os.fdopen(fd, "wb") as out, stored.open("rb") as inp:
            shutil.copyfileobj(inp, out)
            out.flush()
            os.fsync(out.fileno())
        os.chmod(temp_name, entry.get("mode", 0o600) & 0o777)
        # A hard link creates the destination only if it does not already exist.
        os.link(temp_name, destination)
        os.unlink(temp_name)
        stored.unlink()
        data["entries"] = [item for item in data["entries"] if item.get("id") != ident]
        _save(root, data)
        return destination
    finally:
        if os.path.exists(temp_name):
            os.unlink(temp_name)


def delete_file(ident: str, home: str | Path | None = None) -> None:
    root = quarantine_dir(home).resolve()
    data = _load(root)
    entry = next((item for item in data["entries"] if item.get("id") == ident), None)
    if entry is None:
        raise ValueError("Quarantine item was not found.")
    stored = _entry_file(root, entry)
    info = stored.lstat()
    if stat.S_ISLNK(info.st_mode) or not stat.S_ISREG(info.st_mode):
        raise ValueError("Quarantine object is not a regular file.")
    digest, size = _digest(stored)
    if size != entry.get("size") or digest != entry.get("sha256"):
        raise ValueError("Quarantine integrity check failed. Delete was blocked.")
    stored.unlink()
    data["entries"] = [item for item in data["entries"] if item.get("id") != ident]
    _save(root, data)
