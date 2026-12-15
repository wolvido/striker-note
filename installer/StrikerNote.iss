#ifndef AppVersion
  #error AppVersion is required
#endif
#ifndef AppExe
  #error AppExe is required
#endif

[Setup]
AppId={{43610E09-EC74-4AA9-A4DA-7CEFED0B15F4}
AppName=Striker Note
AppVersion={#AppVersion}
AppPublisher=Striker Note
AppPublisherURL=https://github.com/wolvido/striker-note
AppUpdatesURL=https://github.com/wolvido/striker-note/releases
DefaultDirName={localappdata}\Programs\Striker Note
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
CloseApplications=yes
RestartApplications=no
; Ask Explorer to invalidate its icon cache after updating the app artwork.
ChangesAssociations=yes
UninstallDisplayIcon={app}\StrikerNote.ico
SetupIconFile=..\src\striker.ico
WizardStyle=modern
OutputBaseFilename=StrikerNoteSetup
Compression=lzma2
SolidCompression=yes

[Files]
Source: "{#AppExe}"; DestDir: "{app}"; DestName: "StrikerNote.exe"; Flags: ignoreversion
Source: "..\src\striker.ico"; DestDir: "{app}"; DestName: "StrikerNote.ico"; Flags: ignoreversion
Source: "..\licenses\Scintilla.txt"; DestDir: "{app}\licenses"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Striker Note"; Filename: "{app}\StrikerNote.exe"; IconFilename: "{app}\StrikerNote.ico"

[Run]
Filename: "{app}\StrikerNote.exe"; WorkingDir: "{app}"; Description: "Launch Striker Note"; Flags: nowait postinstall

[Code]
function InitializeSetup: Boolean;
begin
  Result := not WizardSilent;
end;
