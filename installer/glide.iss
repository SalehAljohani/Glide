; Inno Setup script for Glide. Per-user install: no admin prompt.
; Build: iscc /DVersion=0.1.0 installer\glide.iss  (after build.cmd); output goes to dist\
#ifndef Version
  #define Version "0.0.0"
#endif

[Setup]
AppId={{6E3F2B1C-9A47-4D8E-B5C2-3F1A7D9E0C54}
AppName=Glide
AppVersion={#Version}
AppPublisher=Glide
AppPublisherURL=https://github.com/SalehAljohani/Glide
DefaultDirName={localappdata}\Programs\Glide
DisableProgramGroupPage=yes
DisableDirPage=yes
PrivilegesRequired=lowest
OutputDir=..\dist
OutputBaseFilename=Glide-{#Version}-setup
SetupIconFile=..\src\glide.ico
UninstallDisplayIcon={app}\Glide.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000

[Tasks]
Name: autostart; Description: "Start Glide when I sign in"

[Files]
Source: "..\Glide.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\GlideGuard.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"
Source: "..\LICENSE"; DestDir: "{app}"
Source: "..\THIRD-PARTY-NOTICES.md"; DestDir: "{app}"

[Icons]
; Same shortcut Glide makes for itself on first run
Name: "{userprograms}\Glide"; Filename: "{app}\Glide.exe"

[Registry]
; Same value Glide's own "Start with Windows" setting writes, so the two stay in step
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "Glide"; ValueData: """{app}\Glide.exe"""; Flags: uninsdeletevalue; Tasks: autostart

[Run]
Filename: "{app}\Glide.exe"; Description: "Start Glide now"; Flags: nowait postinstall

[UninstallDelete]
Type: dirifempty; Name: "{app}"

[Code]
// Quit a running Glide cleanly (it restores the Windows taskbar) before its exe is replaced or removed.
// --quit only posts WM_CLOSE, so wait up to 10 s for the dock's singleton mutex to go away,
// and for the guard's: it exits right after the dock.
procedure QuitGlide();
var Code, I: Integer;
begin
  if FileExists(ExpandConstant('{app}\Glide.exe')) then
    Exec(ExpandConstant('{app}\Glide.exe'), '--quit', '', SW_HIDE, ewWaitUntilTerminated, Code);
  I := 0;
  while CheckForMutexes('Local\Glide.Dock.Singleton,Local\Glide.Guard') and (I < 100) do begin
    Sleep(100);
    I := I + 1;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  QuitGlide();
  Result := '';
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then QuitGlide();
end;
