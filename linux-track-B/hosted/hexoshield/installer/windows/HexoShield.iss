#define MyAppName "HexoShield"
#define MyAppVersion "0.4.0"
#define MyAppPublisher "SaarthakSood"
#define MyAppExeName "HexoShield.exe"
#define RepoRoot AddBackslash(SourcePath) + "..\.."

[Setup]
AppId={{9B1C9E35-8E5B-4C73-9C19-3D3B6E2C7A41}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={localappdata}\Programs\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
OutputDir={#RepoRoot}\dist
OutputBaseFilename=HexoShield-Setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\{#MyAppExeName}
SetupLogging=yes
CloseApplications=yes
RestartApplications=no
Uninstallable=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional shortcuts:"; Flags: unchecked

[Files]
Source: "{#RepoRoot}\dist\HexoShield\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\HexoShield"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\HexoShield"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "Launch HexoShield"; Flags: postinstall nowait skipifsilent
