; HEM CounterWave - Windows installer (Inno Setup 6). Built by CI from the packaged files:
;   iscc /DAppVersion=1.0.0 /DSourceDir=<pkg folder> /DOutputDir=<out> installer\HEM_CounterWave.iss
; Installs for the current user only (no administrator rights, nothing outside the user's profile), adds Start menu
; shortcuts, an optional desktop shortcut and an "Open with HEM CounterWave" entry for audio files. Nothing is
; downloaded and the programs never go online. The uninstaller removes exactly what was installed; songs, restored
; files and reports the user saved elsewhere are never touched.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\pkg"
#endif
#ifndef OutputDir
  #define OutputDir "..\installer-out"
#endif

[Setup]
AppId={{6E3C1B52-9D0A-4C1E-9A8E-48454D435756}
AppName=HEM CounterWave
AppVersion={#AppVersion}
AppVerName=HEM CounterWave {#AppVersion}
AppPublisher=The Hybrid Elite Mafia
AppCopyright=Copyright (c) 2026 Steven Reliford / The Hybrid Elite Mafia. All rights reserved.
DefaultDirName={localappdata}\Programs\HEM CounterWave
DefaultGroupName=HEM CounterWave
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir={#OutputDir}
OutputBaseFilename=HEM_CounterWave_{#AppVersion}_Setup_x64
SetupIconFile=..\assets\hem_counterwave.ico
UninstallDisplayIcon={app}\HEM_CounterWave_Studio.exe
UninstallDisplayName=HEM CounterWave {#AppVersion}
LicenseFile=..\LICENSE
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"
Name: "openwith"; Description: "Add ""Open with HEM CounterWave"" for WAV, FLAC and MP3 files (does not change your default player)"; GroupDescription: "Shortcuts:"

[Files]
Source: "{#SourceDir}\HEM_CounterWave_Studio.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\counterwave_cli.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\*.bat"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\*.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\LICENSE.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\LICENSES\*"; DestDir: "{app}\LICENSES"; Flags: ignoreversion recursesubdirs
Source: "{#SourceDir}\AI_PACK\*"; DestDir: "{app}\AI_PACK"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{group}\HEM CounterWave Studio"; Filename: "{app}\HEM_CounterWave_Studio.exe"; WorkingDir: "{app}"
Name: "{group}\User Manual"; Filename: "{app}\USER_MANUAL.md"
Name: "{group}\Uninstall HEM CounterWave"; Filename: "{uninstallexe}"
Name: "{autodesktop}\HEM CounterWave Studio"; Filename: "{app}\HEM_CounterWave_Studio.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Registry]
; "Open with" list only (per-user); the user's default program for these files is left alone.
Root: HKCU; Subkey: "Software\Classes\Applications\HEM_CounterWave_Studio.exe"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "HEM CounterWave Studio"; Flags: uninsdeletekey; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\Applications\HEM_CounterWave_Studio.exe\shell\open\command"; ValueType: string; ValueData: """{app}\HEM_CounterWave_Studio.exe"" ""%1"""; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\Applications\HEM_CounterWave_Studio.exe\SupportedTypes"; ValueType: string; ValueName: ".wav"; ValueData: ""; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\Applications\HEM_CounterWave_Studio.exe\SupportedTypes"; ValueType: string; ValueName: ".flac"; ValueData: ""; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\Applications\HEM_CounterWave_Studio.exe\SupportedTypes"; ValueType: string; ValueName: ".mp3"; ValueData: ""; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\.wav\OpenWithList\HEM_CounterWave_Studio.exe"; Flags: uninsdeletekey; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\.flac\OpenWithList\HEM_CounterWave_Studio.exe"; Flags: uninsdeletekey; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\.mp3\OpenWithList\HEM_CounterWave_Studio.exe"; Flags: uninsdeletekey; Tasks: openwith

[Run]
Filename: "{app}\HEM_CounterWave_Studio.exe"; Description: "Start HEM CounterWave Studio"; Flags: nowait postinstall skipifsilent
