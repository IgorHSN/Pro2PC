; Gera dist\Pro2PC-<versão>-instalador.exe. Compile com: .\build.ps1 -Release
#define AppExe "Pro2PC.exe"
; Identifica o app nas atualizações: nunca mude.
#define AppGuid "{7B0C4A52-3E1D-4F0B-9C58-2D6A81F4E7B3}"
#define FullVersion GetVersionNumbersString("..\dist\" + AppExe)
#define AppVersion Copy(FullVersion, 1, RPos(".", FullVersion) - 1)

[Setup]
AppId={{#AppGuid}
AppName=Pro2PC
AppVersion={#AppVersion}
AppVerName=Pro2PC {#AppVersion}
VersionInfoVersion={#FullVersion}
; Sempre pede administrador. O app não precisa: em Arquivos de Programas ele salva no perfil.
PrivilegesRequired=admin
; Por isso o desinstalador também limpa o perfil de quem desinstala.
UsedUserAreasWarning=no
DefaultDirName={autopf}\Pro2PC
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.15063
; Se o app estiver aberto, pede para fechar em vez de falhar ao trocar o arquivo.
AppMutex=Pro2PC.SingleInstance
SetupIconFile=..\src\app.ico
UninstallDisplayIcon={app}\{#AppExe}
OutputDir=..\dist
OutputBaseFilename=Pro2PC-{#AppVersion}-instalador
WizardStyle=modern
SolidCompression=yes

[Languages]
Name: "ptbr"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"

[Files]
Source: "..\dist\{#AppExe}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\dist\pro2pc-cli.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; DestName: "LEIAME.md"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Pro2PC"; Filename: "{app}\{#AppExe}"
Name: "{autodesktop}\Pro2PC"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Run]
Filename: "https://github.com/nefarius/ViGEmBus/releases"; Description: "Abrir a página do driver ViGEmBus (necessário para os jogos)"; Flags: shellexec postinstall nowait skipifsilent; Check: not HasViGEmBus
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,Pro2PC}"; Flags: postinstall nowait skipifsilent; Check: HasViGEmBus

[UninstallDelete]
Type: files; Name: "{app}\Pro2PC.ini"
Type: files; Name: "{app}\Pro2PC.log"
Type: files; Name: "{localappdata}\Pro2PC\Pro2PC.ini"
Type: files; Name: "{localappdata}\Pro2PC\Pro2PC.log"
Type: dirifempty; Name: "{localappdata}\Pro2PC"

[Code]
// Até a 0.2.0 a instalação era por usuário, e o Windows a trata como outro programa. Remove a antiga,
// guardando as configurações, para não ficarem duas.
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
  // O desinstalador termina o trabalho em uma cópia temporária; espera ele sumir (até 10 s).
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
