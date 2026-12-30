[Setup]
AppId={{8C1B7E52-6E0B-4C3D-9B1A-2F6D5A90C7E4}
AppName=z-native
AppVersion=1.1.0
AppPublisher=z4trox
DefaultDirName={autopf}\z-native
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir=..\out
OutputBaseFilename=z-native-setup
SetupIconFile=..\src\app.ico
UninstallDisplayIcon={app}\z-native.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes

[Languages]
Name: "french"; MessagesFile: "compiler:Languages\French.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"

[Files]
Source: "..\publish\z-native.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\z-native"; Filename: "{app}\z-native.exe"
Name: "{autodesktop}\z-native"; Filename: "{app}\z-native.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\z-native.exe"; Description: "{cm:LaunchProgram,z-native}"; Flags: nowait postinstall skipifsilent
