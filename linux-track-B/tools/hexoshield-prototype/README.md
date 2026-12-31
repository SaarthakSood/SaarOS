# HexoShield Desktop

The Windows installer bundles the PyInstaller desktop application and the official ClamAV 1.5.5 x64 distribution. End users do not need to install Python or ClamAV separately.

## Windows users

Use the generated `HexoShield-Setup.exe` installer. It installs per-user under `%LOCALAPPDATA%\Programs\HexoShield`, creates a Start Menu entry, and optionally creates a desktop shortcut. The installer can be removed from Windows Installed Apps or its Start Menu uninstall entry.

After launch:
1. Click **Update signatures** and wait for the three ClamAV databases to download and pass manifest size/SHA-256 verification.
2. Choose a folder and start a scan.
3. Review detections. HexoShield never quarantines files automatically.
4. Select files and confirm **Move selected to quarantine** when appropriate.
5. Restore quarantined items when needed. Restore refuses to overwrite an existing file.

## Developer build

From the repository root:

```powershell
python -m pip install -r HexoShield/prototype_app/requirements-build.txt
pyinstaller --noconfirm --clean --onedir --windowed --name HexoShield --paths HexoShield/prototype_app/app HexoShield/prototype_app/app/hexoshield.py
```

The Windows installer is compiled from `installer/windows/HexoShield.iss` by `.github/workflows/windows-installer.yml`. It includes the verified ClamAV engine and its licence notice.

Run desktop tests from the repository root:

```powershell
$env:PYTHONPATH = "HexoShield/prototype_app"
python -m unittest discover -s HexoShield/prototype_app/tests -v
```

## Data locations

- Signature database: `%USERPROFILE%\.hexoshield-db`
- Quarantine: `%USERPROFILE%\.hexoshield-quarantine`

## Scope and safety

HexoShield is an on-demand scanner. It does not provide real-time monitoring, kernel protection, scheduled scans, or automatic remediation. Keep Windows Security / Microsoft Defender enabled. Review detections before quarantining because antivirus detections can be false positives.

ClamAV is a third-party dependency. Its required notices are shipped with the application.
