"""Clean-Windows integration test for the packaged ClamAV engine and app logic.

The EICAR test string is generated at runtime and is never stored in the repository.
"""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path

from app.database import database_dir, database_ready, download_and_install_database
from app.quarantine import delete_file, list_entries, quarantine_file, restore_file
from app.scanner import scan_directory


EICAR = b"X5O!P%@AP[4\\PZX54(P^)7CC)7}$EICAR-STANDARD-ANTIVIRUS-TEST-FILE!$H+H*"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise RuntimeError(message)
    print(f"PASS: {message}", flush=True)


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit("Usage: windows_package_smoke.py <bundled-clamscan.exe>")
    engine = Path(sys.argv[1]).resolve()
    require(engine.is_file(), f"bundled scanner exists: {engine}")
    import subprocess
    version = subprocess.run([str(engine), "--version"], capture_output=True, text=True, check=False)
    print(version.stdout.strip() or version.stderr.strip(), flush=True)
    require(version.returncode == 0, "bundled clamscan.exe --version succeeds")

    with tempfile.TemporaryDirectory(prefix="hexoshield-windows-package-") as temp:
        root = Path(temp)
        home = root / "user-home"
        home.mkdir()
        print("Updating signatures from the public GitHub database release...", flush=True)
        result = download_and_install_database(home=home, progress=lambda item: print(item, flush=True))
        db = database_dir(home)
        require(database_ready(home), "app updater verifies manifest, sizes and SHA-256 for all CVD files")
        for name in ("main.cvd", "daily.cvd", "bytecode.cvd"):
            require((db / name).is_file() and (db / name).stat().st_size > 0, f"verified database asset installed: {name}")
        require(result["directory"] == str(db), "updater installed into the user-writable database directory")

        infected = root / "infected"
        infected.mkdir()
        eicar_file = infected / "eicar.com"
        eicar_file.write_bytes(EICAR)
        print("Running the shared HexoShield scan code against the runtime EICAR test file...", flush=True)
        infected_code, detections = scan_directory(
            engine, infected, db, on_output=lambda line: print(f"CLAMAV: {line}", flush=True)
        )
        print(f"DETECTION_EXIT_CODE={infected_code}", flush=True)
        print(f"DETECTIONS={detections!r}", flush=True)
        matches = [item for item in detections if Path(item["path"]).name.lower() == "eicar.com" and "eicar" in item["threat"].lower()]
        require(infected_code == 1 and len(matches) == 1, "shared app scan code detects the EICAR test file with exit code 1")

        clean_dir = root / "clean"
        clean_dir.mkdir()
        clean_file = clean_dir / "clean.txt"
        clean_file.write_text("HexoShield clean-file smoke test.\n", encoding="utf-8")
        clean_code, clean_detections = scan_directory(
            engine, clean_dir, db, on_output=lambda line: print(f"CLAMAV: {line}", flush=True)
        )
        print(f"CLEAN_EXIT_CODE={clean_code}", flush=True)
        print(f"CLEAN_DETECTIONS={clean_detections!r}", flush=True)
        require(clean_code == 0 and not clean_detections, "shared app scan code scans a clean file with exit code 0")

        detection = matches[0]
        entry = quarantine_file(eicar_file, detection["threat"], home=home)
        require(not eicar_file.exists() and len(list_entries(home)) == 1, "quarantine moves detected file and records its integrity metadata")
        restored = restore_file(entry["id"], home=home)
        require(restored.is_file() and restored.read_bytes() == EICAR and not list_entries(home), "restore returns the exact detected test file")
        second = quarantine_file(restored, detection["threat"], home=home)
        delete_file(second["id"], home=home)
        require(not restored.exists() and not list_entries(home), "permanent delete removes the quarantined test file and index entry")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
