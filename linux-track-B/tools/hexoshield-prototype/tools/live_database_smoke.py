#!/usr/bin/env python3
"""Live integration smoke test for the published HexoShield signature database."""
import json
import shutil
import subprocess
import tempfile
from pathlib import Path

from app.database import database_dir, database_ready, download_and_install_database


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="hexoshield-live-db-") as temp:
        home = Path(temp)
        download_and_install_database(home=home)
        if not database_ready(home):
            raise RuntimeError("Downloaded database did not pass local manifest/hash verification")

        installed = database_dir(home)
        summary = {
            "status": "download_and_hash_verification_passed",
            "directory": str(installed),
            "files": {},
        }
        manifest = json.loads((installed / "database-manifest.json").read_text(encoding="utf-8"))
        for name, metadata in manifest["files"].items():
            summary["files"][name] = {
                "size": metadata["size"],
                "sha256": metadata["sha256"],
            }

        scanner = shutil.which("clamscan")
        if scanner:
            sample = home / "hexoshield-clean-smoke.txt"
            sample.write_text("HexoShield clean database smoke test.\n", encoding="utf-8")
            scan = subprocess.run(
                [scanner, "--database", str(installed), str(sample)],
                capture_output=True,
                text=True,
                check=False,
            )
            summary["clamscan_exit_code"] = scan.returncode
            if scan.returncode != 0:
                raise RuntimeError(
                    "ClamAV failed to scan a clean smoke-test file: "
                    + (scan.stderr or scan.stdout)[-2000:]
                )
            summary["scan"] = "passed"
        else:
            summary["scan"] = "skipped_clamav_not_installed"

        print(json.dumps(summary, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
