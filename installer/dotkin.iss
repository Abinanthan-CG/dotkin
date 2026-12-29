; Dotkin 2.0 Inno Setup 6 Installer Script
; Build binaries first with build.ps1, then compile with:
;   iscc.exe /DAppVersion=2.0.0 installer\dotkin.iss
; Defaults to dotkin-standard.exe (works on every Windows PC without a paid code-signing cert).
; For signed UIAccess releases, sign build\dotkin-uiaccess.exe first and compile with /DUseUIAccess=1.

#ifndef AppVersion
  #define AppVersion "2.0.1"
#endif

#define AppName "Dotkin"
#define AppPublisher "Dotkin"
#define AppExeName "dotkin.exe"

[Setup]
AppId={{4E8B2C91-3F5D-4A16-9C74-8D2F1E6B50A3}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher={#AppPublisher}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
#ifdef UseUIAccess
PrivilegesRequired=admin
#else
PrivilegesRequired=lowest
#endif
OutputDir=..\dist
OutputBaseFilename=Dotkin-Setup-{#AppVersion}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\src\dotkin.ico
LicenseFile=..\LICENSE
UninstallDisplayIcon={app}\{#AppExeName}
CloseApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "startup"; Description: "Start {#AppName} automatically when Windows starts"; GroupDescription: "Additional options:"; Flags: unchecked

[Files]
#ifdef UseUIAccess
; Requires dotkin-uiaccess.exe to be signed with a trusted code-signing certificate.
Source: "..\build\dotkin-uiaccess.exe"; DestDir: "{app}"; DestName: "{#AppExeName}"; Flags: ignoreversion
#else
Source: "..\build\dotkin-standard.exe"; DestDir: "{app}"; DestName: "{#AppExeName}"; Flags: ignoreversion
#endif
Source: "..\build\dotkin-guard.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\dotkin-launch-guard.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\restore-cursor.ps1"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\deps\webview2\LICENSE.txt"; DestDir: "{app}"; DestName: "WebView2-LICENSE.txt"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExeName}"
Name: "{autoprograms}\Restore Windows Cursor"; Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\restore-cursor.ps1"""; IconFilename: "{sys}\shell32.dll"; IconIndex: 131

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "{#AppName}"; ValueData: """{app}\{#AppExeName}"""; Flags: uninsdeletevalue; Tasks: startup

[Run]
#ifdef UseUIAccess
Filename: "{app}\{#AppExeName}"; Description: "Launch {#AppName}"; Flags: nowait postinstall skipifsilent runasoriginaluser
#else
Filename: "{app}\{#AppExeName}"; Description: "Launch {#AppName}"; Flags: nowait postinstall skipifsilent
#endif

[Code]
const
  SPI_SETCURSORS = $0057;

function SystemParametersInfo(uiAction, uiParam: UINT; pvParam: LongInt; fWinIni: UINT): Boolean;
  external 'SystemParametersInfoW@user32.dll stdcall';

procedure StopRunningDotkin();
var
  ResultCode: Integer;
begin
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM dotkin.exe /IM dotkin-guard.exe /IM dotkin-launch-guard.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Sleep(250);
  SystemParametersInfo(SPI_SETCURSORS, 0, 0, 0);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  StopRunningDotkin();
  Result := '';
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then
  begin
    StopRunningDotkin();
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    SystemParametersInfo(SPI_SETCURSORS, 0, 0, 0);
  end;
end;
