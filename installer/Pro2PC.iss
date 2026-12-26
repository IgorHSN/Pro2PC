; Gera dist\Pro2PC-<versão>-instalador.exe. Compile com: .\build.ps1 -Installer
#define AppExe "Pro2PC.exe"
#define FullVersion GetVersionNumbersString("..\dist\" + AppExe)
#define AppVersion Copy(FullVersion, 1, RPos(".", FullVersion) - 1)

[Setup]
; Identifica o app nas atualizações: nunca mude.
AppId={{7B0C4A52-3E1D-4F0B-9C58-2D6A81F4E7B3}
AppName=Pro2PC
AppVersion={#AppVersion}
AppVerName=Pro2PC {#AppVersion}
VersionInfoVersion={#FullVersion}
; Só para o usuário atual: dispensa administrador e deixa o app salvar o .ini ao lado do executável.
PrivilegesRequired=lowest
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
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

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

[Code]
function HasViGEmBus: Boolean;
begin
  Result := RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\ViGEmBus');
end;
