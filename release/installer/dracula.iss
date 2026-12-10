; Dracula: The Resurrection (PC, 2000) - Native Fix & Online Co-op: installer
; Build: release\build.sh, or ISCC release\installer\dracula.iss  (output: release\installer\Output\Dracula-Fix-Setup.exe)
; It installs into the player's own game folder (the one with Dracula.exe): our
; ddraw.dll and ddraw.ini, with or without online co-op, and moves the files of
; other fixes (dgVoodoo and the like) into "backup (before fix)"; uninstall puts
; them back. No game data is in the installer.
; Silent install: Dracula-Fix-Setup.exe /VERYSILENT /DIR="C:\Games\Dracula" [/TASKS="nocoop"]

#define AppName "Dracula: The Resurrection - Native Fix & Online Co-op"
#define AppVersion "1.0"
; GameSize: the Dracula.exe the fix was made and tested with
#define GameSize 1576960
#define Backup "backup (before fix)"

[Setup]
AppId={{6B1F3C8E-4D2A-4C1B-9A55-A55B5C000009}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=kingzmanh
DefaultDirName={autopf32}\Dracula
AppendDefaultDirName=no
DirExistsWarning=no
UsePreviousAppDir=yes
DefaultGroupName=Dracula Fix
DisableProgramGroupPage=yes
UninstallFilesDir={app}\Dracula Fix
; games from CD usually sit in Program Files; /CURRENTUSER installs without admin rights
; for a game in a folder the player owns
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=commandline
OutputBaseFilename=Dracula-Fix-Setup
SetupIconFile=Dracula.ico
UninstallDisplayIcon={app}\Dracula.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern

[Messages]
SelectDirLabel3=Pick the folder where Dracula: The Resurrection is installed: the one with Dracula.exe in it. The fix goes next to it.
SelectDirBrowseLabel=Click Next to use this folder, or Browse to pick another one.

[Tasks]
Name: coop; Description: "With online co-op (two players on two PCs)"; GroupDescription: "Which build:"; Flags: exclusive
Name: nocoop; Description: "Without co-op (single player, never uses the network)"; GroupDescription: "Which build:"; Flags: exclusive unchecked
Name: desktopicon; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"

[Files]
Source: "..\files\ddraw.dll"; DestDir: "{app}"; Flags: ignoreversion; Tasks: coop
Source: "..\files\ddraw_nocoop.dll"; DestDir: "{app}"; DestName: "ddraw.dll"; Flags: ignoreversion; Tasks: nocoop
; an existing ddraw.ini keeps the player's settings
Source: "..\files\ddraw.ini"; DestDir: "{app}"; Flags: onlyifdoesntexist; Tasks: coop
Source: "..\files\ddraw_nocoop.ini"; DestDir: "{app}"; DestName: "ddraw.ini"; Flags: onlyifdoesntexist; Tasks: nocoop
Source: "..\files\README.txt"; DestDir: "{app}"; DestName: "Dracula Fix README.txt"; Flags: ignoreversion; Tasks: coop
Source: "..\files\README_nocoop.txt"; DestDir: "{app}"; DestName: "Dracula Fix README.txt"; Flags: ignoreversion; Tasks: nocoop
; Dracula Update Server: shares this fix with friends' games (it serves its files\ folder)
Source: "..\Dracula Update Server.exe"; DestDir: "{app}\Dracula Fix"; Flags: ignoreversion
Source: "..\files\ddraw.dll"; DestDir: "{app}\Dracula Fix\files"; Flags: ignoreversion
Source: "..\files\ddraw_nocoop.dll"; DestDir: "{app}\Dracula Fix\files"; Flags: ignoreversion

[Icons]
Name: "{group}\Dracula"; Filename: "{app}\Dracula.exe"; WorkingDir: "{app}"
Name: "{group}\Dracula Update Server (share the fix with friends)"; Filename: "{app}\Dracula Fix\Dracula Update Server.exe"; WorkingDir: "{app}\Dracula Fix"
Name: "{group}\Read me"; Filename: "{app}\Dracula Fix README.txt"
Name: "{group}\Settings (ddraw.ini)"; Filename: "{app}\ddraw.ini"
Name: "{group}\Uninstall the fix"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Dracula"; Filename: "{app}\Dracula.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\Dracula.exe"; WorkingDir: "{app}"; Description: "Play Dracula now"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; what the fix and the game write next to it (the player's own saves stay)
Type: files; Name: "{app}\ddraw.ini"
Type: files; Name: "{app}\ddraw.log"
Type: files; Name: "{app}\ddraw.old"
Type: files; Name: "{app}\ddraw.new"
Type: dirifempty; Name: "{app}\Dracula Fix\files"
Type: dirifempty; Name: "{app}\Dracula Fix"

[Code]
const
  WrapperCount = 8;

var
  Wrappers: array[0..WrapperCount - 1] of String;

procedure InitWrappers;
begin
  { files of other fixes that our ddraw.dll replaces or makes unneeded }
  Wrappers[0] := 'DDraw.dll';       Wrappers[1] := 'D3D8.dll';
  Wrappers[2] := 'D3D9.dll';        Wrappers[3] := 'D3DImm.dll';
  Wrappers[4] := 'dgVoodoo.conf';   Wrappers[5] := 'dgVoodooCpl.exe';
  Wrappers[6] := 'OpenAL32.dll';    Wrappers[7] := 'wrap_oal.dll';
end;

{ is this ddraw.dll ours (an earlier version of the fix)? }
function IsOurs(const Path: String): Boolean;
var
  S: AnsiString;
begin
  Result := LoadStringFromFile(Path, S) and (Pos('DraculaFix ddraw.dll', S) > 0);
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Exe: String;
  Size: Integer;
begin
  Result := True;
  if CurPageID = wpSelectDir then begin
    Exe := AddBackslash(WizardDirValue) + 'Dracula.exe';
    if not FileExists(Exe) then begin
      SuppressibleMsgBox('There is no Dracula.exe in that folder.' + #13#10 +
        'Pick the folder where the game is installed.', mbError, MB_OK, IDOK);
      Result := False;
    end else if FileSize(Exe, Size) and (Size <> {#GameSize}) then
      Result := SuppressibleMsgBox('This Dracula.exe is not the one the fix was made for (another version or language).' + #13#10#13#10 +
        'It may still work, but for co-op both players need the same Dracula.exe.' + #13#10#13#10 +
        'Install anyway?', mbConfirmation, MB_YESNO, IDYES) = IDYES;
  end;
end;

function InitializeSetup: Boolean;
begin
  Result := True;
  { a silent install must be pointed at the game }
  if WizardSilent and not FileExists(AddBackslash(ExpandConstant('{param:DIR|}')) + 'Dracula.exe') then begin
    Log('Silent install needs /DIR= pointing at the folder with Dracula.exe.');
    Result := False;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  App, Src, Dst: String;
  I: Integer;
begin
  if CurStep = ssInstall then begin
    InitWrappers;
    App := ExpandConstant('{app}');
    for I := 0 to WrapperCount - 1 do begin
      Src := AddBackslash(App) + Wrappers[I];
      if not FileExists(Src) then Continue;
      if (I = 0) and IsOurs(Src) then Continue;   { ours is just replaced }
      ForceDirectories(AddBackslash(App) + '{#Backup}');
      Dst := AddBackslash(App) + '{#Backup}\' + Wrappers[I];
      if FileExists(Dst) then DeleteFile(Dst);
      if RenameFile(Src, Dst) then Log('moved ' + Wrappers[I] + ' to {#Backup}')
      else Log('could not move ' + Wrappers[I]);
    end;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  App, Src, Dst: String;
  I: Integer;
begin
  if CurUninstallStep = usPostUninstall then begin
    InitWrappers;
    App := ExpandConstant('{app}');
    for I := 0 to WrapperCount - 1 do begin
      Src := AddBackslash(App) + '{#Backup}\' + Wrappers[I];
      Dst := AddBackslash(App) + Wrappers[I];
      if FileExists(Src) and not FileExists(Dst) then RenameFile(Src, Dst);
    end;
    RemoveDir(AddBackslash(App) + '{#Backup}');
  end;
end;
