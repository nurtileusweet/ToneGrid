; ToneGrid Studio v2.0.0 — Inno Setup 6 Windows Installer Script
; Registers .psim project file association and installs static-CRT ToneGrid.exe + assets.

#define MyAppName "ToneGrid Studio"
#define MyAppVersion "2.0.0"
#define MyAppPublisher "ToneGrid Audio"
#define MyAppURL "https://github.com/nurtileusweet/ToneGrid"
#define MyAppExeName "ToneGrid.exe"

[Setup]
AppId={{8D4F63B2-6C5B-4D7E-9A43-4F2C10B2E8A1}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
AllowNoIcons=yes
LicenseFile=..\THIRD_PARTY_NOTICES.md
OutputDir=..\dist\installer
OutputBaseFilename=ToneGrid_Studio_v{#MyAppVersion}_Setup_Win64
SetupIconFile=..\app_ui\resources\tonegrid.ico
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesInstallIn64BitMode=x64compatible
ChangesAssociations=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "assocpsim"; Description: "Associate .psim circuit project files with ToneGrid Studio"; GroupDescription: "File Associations:"

[Files]
Source: "..\build\release\app_ui\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\assets\*"; DestDir: "{app}\assets"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\examples\*"; DestDir: "{app}\examples"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{group}\{cm:UninstallProgram,{#MyAppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Classes\.psim"; ValueType: string; ValueName: ""; ValueData: "ToneGrid.PsimProject"; Flags: uninsdeletevalue; Tasks: assocpsim
Root: HKA; Subkey: "Software\Classes\ToneGrid.PsimProject"; ValueType: string; ValueName: ""; ValueData: "ToneGrid Circuit Project (.psim)"; Flags: uninsdeletekey; Tasks: assocpsim
Root: HKA; Subkey: "Software\Classes\ToneGrid.PsimProject\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#MyAppExeName},0"; Tasks: assocpsim
Root: HKA; Subkey: "Software\Classes\ToneGrid.PsimProject\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: assocpsim

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
