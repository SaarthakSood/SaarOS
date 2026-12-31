"""Shared ClamAV discovery and scan execution used by the GUI and release tests."""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Callable


def parse_detection(line: str) -> dict | None:
    clean = line.rstrip()
    if not clean.endswith(" FOUND"):
        return None
    payload = clean[:-6]
    if ": " not in payload:
        return None
    path, threat = payload.rsplit(": ", 1)
    if not path or not threat:
        return None
    return {"path": path, "threat": threat}


def find_clamav_engine(
    *,
    app_file: str | Path | None = None,
    executable: str | Path | None = None,
    meipass: str | Path | None = None,
    frozen: bool | None = None,
) -> str | None:
    """Find the bundled engine beside an onedir executable or in PyInstaller's bundle.

    Frozen builds never fall back to PATH: the Windows portable package must be
    self-contained. Source/developer runs may still use a system ClamAV install.
    """
    is_frozen = bool(getattr(sys, "frozen", False)) if frozen is None else frozen
    names = ("clamscan.exe", "clamscan") if os.name == "nt" else ("clamscan",)
    roots: list[Path] = []

    if is_frozen:
        exe = Path(executable or sys.executable).resolve()
        roots.append(exe.parent)
        bundle_root = meipass if meipass is not None else getattr(sys, "_MEIPASS", None)
        if bundle_root:
            roots.append(Path(bundle_root).resolve())
    else:
        source = Path(app_file or __file__).resolve()
        roots.append(source.parent.parent if source.name == "hexoshield.py" else source.parent)

    seen: set[str] = set()
    for root in roots:
        key = os.path.normcase(str(root))
        if key in seen:
            continue
        seen.add(key)
        for name in names:
            for candidate in (root / "bin" / name, root / name):
                if candidate.is_file():
                    return str(candidate)
        bundled = root / "clamav"
        if bundled.is_dir():
            for candidate in bundled.rglob(names[0]):
                if candidate.is_file():
                    return str(candidate)
            if names[1] != names[0]:
                for candidate in bundled.rglob(names[1]):
                    if candidate.is_file():
                        return str(candidate)

    if is_frozen:
        return None
    return shutil.which("clamscan") or shutil.which("clamscan.exe")


def scan_directory(
    engine: str | Path,
    target: str | Path,
    database: str | Path,
    *,
    on_output: Callable[[str], None] | None = None,
    on_process: Callable[[subprocess.Popen], None] | None = None,
) -> tuple[int, list[dict]]:
    """Run the same recursive scan command used by HexoShield's desktop UI."""
    engine_path = Path(engine).resolve()
    command = [
        str(engine_path),
        "--recursive",
        "--infected",
        "--no-summary",
        f"--database={Path(database)}",
        str(Path(target)),
    ]
    run_env = os.environ.copy()
    engine_dir = str(engine_path.parent)
    if os.name == "nt":
        # This is only for Windows DLL resolution. Engine discovery never relies on PATH.
        run_env["PATH"] = engine_dir + os.pathsep + run_env.get("PATH", "")
    else:
        bundled_lib = engine_path.parent / "lib"
        if bundled_lib.is_dir():
            run_env["LD_LIBRARY_PATH"] = str(bundled_lib) + os.pathsep + run_env.get("LD_LIBRARY_PATH", "")

    proc = subprocess.Popen(
        command,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
        env=run_env,
    )
    if on_process:
        on_process(proc)

    detections: list[dict] = []
    assert proc.stdout is not None
    for line in proc.stdout:
        clean = line.rstrip()
        if not clean:
            continue
        if on_output:
            on_output(clean)
        detection = parse_detection(clean)
        if detection and detection not in detections:
            detections.append(detection)
    return proc.wait(), detections
