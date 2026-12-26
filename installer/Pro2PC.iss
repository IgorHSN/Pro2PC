; Builds dist\Pro2PC-<version>-setup.exe. Run with: .\build.ps1 -Release
#define AppExe "Pro2PC.exe"
; Identifies the app across updates: never change it.
#define AppGuid "{7B0C4A52-3E1D-4F0B-9C58-2D6A81F4E7B3}"
#define FullVersion GetVersionNumbersString("..\dist\" + AppExe)
#define AppVersion Copy(FullVersion, 1, RPos(".", FullVersion) - 1)

[Setup]
AppId={{#AppGuid}
AppName=Pro2PC
AppVersion={#AppVersion}
AppVerName=Pro2PC {#AppVersion}
VersionInfoVersion={#FullVersion}
; Always asks for administrator. The app does not need it: in Program Files it saves to the profile.
PrivilegesRequired=admin
; That is why the uninstaller also cleans the profile of whoever uninstalls.
UsedUserAreasWarning=no
DefaultDirName={autopf}\Pro2PC
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.15063
; If the app is open, asks to close it instead of failing to replace the file.
AppMutex=Pro2PC.SingleInstance
SetupIconFile=..\src\app.ico
UninstallDisplayIcon={app}\{#AppExe}
OutputDir=..\dist
OutputBaseFilename=Pro2PC-{#AppVersion}-setup
WizardStyle=modern
SolidCompression=yes

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"

[Files]
Source: "..\dist\{#AppExe}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\dist\pro2pc-cli.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[InstallDelete]
; README name up to 1.0.0.
Type: files; Name: "{app}\LEIAME.md"

[Icons]
Name: "{autoprograms}\Pro2PC"; Filename: "{app}\{#AppExe}"
Name: "{autodesktop}\Pro2PC"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Run]
Filename: "https://github.com/nefarius/ViGEmBus/releases"; Description: "Open the ViGEmBus driver page (required for games)"; Flags: shellexec postinstall nowait skipifsilent; Check: not HasViGEmBus
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,Pro2PC}"; Flags: postinstall nowait skipifsilent; Check: HasViGEmBus

[UninstallDelete]
Type: files; Name: "{app}\Pro2PC.ini"
Type: files; Name: "{app}\Pro2PC.log"
Type: files; Name: "{localappdata}\Pro2PC\Pro2PC.ini"
Type: files; Name: "{localappdata}\Pro2PC\Pro2PC.log"
Type: dirifempty; Name: "{localappdata}\Pro2PC"

[Code]
// Up to 0.2.0 the install was per user, which Windows treats as a separate program. Removes the old
// one, keeping the settings, so there are not two.
procedure RemoveUserInstall;
var
  Key, Uninstaller, Dir, Data: String;
  Code, Tries: Integer;
begin
  Key := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#AppGuid}_is1';
  if not RegQueryStringValue(HKCU, Key, 'UninstallString', Uninstaller) then
    Exit;
  Uninstaller := RemoveQuotes(Uninstaller);
  if not FileExists(Uninstaller) then
    Exit;
  Dir := ExtractFilePath(Uninstaller);
  Data := ExpandConstant('{localappdata}\Pro2PC');
  if FileExists(Dir + 'Pro2PC.ini') and ForceDirectories(Data) then
    CopyFile(Dir + 'Pro2PC.ini', Data + '\Pro2PC.ini', True);
  Exec(Uninstaller, '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART', '', SW_HIDE, ewWaitUntilTerminated, Code);
  // The uninstaller finishes from a temporary copy; wait for it to disappear (up to 10 s).
  for Tries := 1 to 50 do begin
    if not FileExists(Uninstaller) then
      Break;
    Sleep(200);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then
    RemoveUserInstall;
end;

function HasViGEmBus: Boolean;
begin
  Result := RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\ViGEmBus');
end;
