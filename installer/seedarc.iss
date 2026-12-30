; SPDX-License-Identifier: GPL-3.0-or-later
;
; SeedArc's installer (SHELL-001, step 3). Compile it with build.ps1, which collects the files and
; passes StageDir, AppVersion and the four CLSIDs of shell/shell_verbs.hpp.
;
; HKA is HKCU for a per-user installation (the default) and HKLM for a per-machine one.
; Everything written to the registry is removed again; keys shared with others only when empty.

#ifndef StageDir
  #error Compile with installer/build.ps1
#endif

#define AppExe "seedarc_gui.exe"
#define ProgId "SeedArc.Archive"

[Setup]
AppId={{6C0F8E5B-3A57-4E0B-9C1D-7B0E5D3E21A4}
AppName=SeedArc
AppVersion={#AppVersion}
AppVerName=SeedArc {#AppVersion}
AppPublisher=SeedArc
AppPublisherURL=https://github.com/vusiif/SeedArc
DefaultDirName={autopf}\SeedArc
DefaultGroupName=SeedArc
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Qt 6.12 needs Windows 10 1809.
MinVersion=10.0.17763
ChangesAssociations=yes
ChangesEnvironment=yes
SetupIconFile=..\gui\resources\seedarc.ico
UninstallDisplayIcon={app}\{#AppExe}
; Dark when Windows is. The pictures come from images\make_images.py.
WizardStyle=modern dynamic
WizardImageFile=images\panel-100.png,images\panel-150.png,images\panel-250.png
WizardImageFileDynamicDark=images\panel-dark-100.png,images\panel-dark-150.png,images\panel-dark-250.png
WizardSmallImageFile=images\icon-100.png,images\icon-150.png,images\icon-250.png
WizardSmallImageFileDynamicDark=images\icon-100.png,images\icon-150.png,images\icon-250.png
DisableWelcomePage=no
; Told, not asked: the GPL needs no consent for using the program.
InfoBeforeFile={#StageDir}\..\notice.rtf
Compression=lzma2/max
SolidCompression=yes
OutputBaseFilename=SeedArc-{#AppVersion}-x64-setup

[Languages]
Name: "zh"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"

[LangOptions]
; Segoe UI has no Chinese: Windows takes the missing characters from fonts of uneven weight.
DialogFontName=Microsoft YaHei UI
WelcomeFontName=Microsoft YaHei UI

[Messages]
WelcomeLabel2=即将在您的计算机上安装 [name/ver]。%n%nSeedArc 是免费的压缩软件，可以压缩成 .sarc、zip、7z、tar 等格式，也能解压 RAR。
WizardInfoBefore=声明
InfoBeforeLabel=关于许可、担保、数据和隐私。

[Tasks]
Name: "menu"; Description: "在资源管理器的右键菜单里加入压缩与解压"; GroupDescription: "资源管理器："
Name: "assoc"; Description: "双击 .sarc 归档时用 SeedArc 打开"; GroupDescription: "资源管理器："
Name: "desktop"; Description: "在桌面上放快捷方式"; GroupDescription: "其他："; Flags: unchecked
Name: "path"; Description: "把命令行程序 seedarc 加入 PATH"; GroupDescription: "其他："; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\SeedArc"; Filename: "{app}\{#AppExe}"
Name: "{autodesktop}\SeedArc"; Filename: "{app}\{#AppExe}"; Tasks: desktop

[Run]
Filename: "{app}\{#AppExe}"; Description: "启动 SeedArc"; Flags: nowait postinstall skipifsilent

[Registry]
; ---- .sarc, opened in the main window. Another program's claim on it is left alone.
Root: HKA; Subkey: "Software\Classes\{#ProgId}"; Flags: deletekey dontcreatekey; Tasks: not assoc
Root: HKA; Subkey: "Software\Classes\.sarc\OpenWithProgids"; ValueType: none; ValueName: "{#ProgId}"; Flags: deletevalue dontcreatekey; Tasks: not assoc
Root: HKA; Subkey: "Software\Classes\.sarc"; Flags: uninsdeletekeyifempty; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\.sarc"; ValueType: string; ValueData: "{#ProgId}"; Check: SarcIsFree; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\.sarc\OpenWithProgids"; Flags: uninsdeletekeyifempty; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\.sarc\OpenWithProgids"; ValueType: string; ValueName: "{#ProgId}"; Flags: uninsdeletevalue; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\{#ProgId}"; ValueType: string; ValueData: "SeedArc 归档"; Flags: uninsdeletekey; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\{#ProgId}\DefaultIcon"; ValueType: string; ValueData: "{app}\{#AppExe},0"; Tasks: assoc
Root: HKA; Subkey: "Software\Classes\{#ProgId}\shell\open\command"; ValueType: string; ValueData: """{app}\{#AppExe}"" --open ""%1"""; Tasks: assoc

; ---- The menu's tables. Everything is defined before the first #for: a #sub does not see what is
; defined after one (Inno Setup 6.7.2).
; SystemFileAssociations adds items to a file type whatever program it belongs to and leaves its
; double click alone.
#dim Verbs[4] {"SeedArc.1ExtractQuick", "SeedArc.2ExtractDialog", "SeedArc.3CompressQuick", "SeedArc.4CompressDialog"}
#dim Labels[4] {"SeedArc 解压到同名文件夹(&Y)", "SeedArc 解压到…(&J)", "SeedArc 直接压缩(&Q)", "SeedArc 压缩…(&K)"}
#dim Clsids[4] {ClsidExtractQuick, ClsidExtractDialog, ClsidCompressQuick, ClsidCompressDialog}
#dim Classes[16] {"*", "Directory", ".sarc", ".zip", ".7z", ".rar", ".tar", ".gz", ".tgz", ".bz2", ".tbz2", ".tbz", ".xz", ".txz", ".zst", ".tzst"}
#define Key(int c) (c < 2 ? "" : "SystemFileAssociations\") + Classes[c]
; Two commands per class: compressing for the first two classes, extracting for archives.
#define Verb(int i) (i < 4 ? 2 : 0) + i % 2
#define I
#define FindHandle
#define FindResult

; ---- The COM server behind the menu: one class per command.
#sub ComClass
Root: HKA; Subkey: "Software\Classes\CLSID\{{{#Clsids[I]}}"; ValueType: string; ValueData: "{#Verbs[I]}"; Flags: uninsdeletekey; Tasks: menu
Root: HKA; Subkey: "Software\Classes\CLSID\{{{#Clsids[I]}}\LocalServer32"; ValueType: string; ValueData: """{app}\seedarc_shell.exe"""; Tasks: menu
Root: HKA; Subkey: "Software\Classes\CLSID\{{{#Clsids[I]}}"; Flags: deletekey dontcreatekey; Tasks: not menu
#endsub
#for {I = 0; I < DimOf(Clsids); I++} ComClass

; ---- The menu.
; Parents first: uninstalling goes backwards.
Root: HKA; Subkey: "Software\Classes\SystemFileAssociations"; Flags: uninsdeletekeyifempty; Tasks: menu
#sub MenuParents
Root: HKA; Subkey: "Software\Classes\{#Key(I)}"; Flags: uninsdeletekeyifempty; Tasks: menu
Root: HKA; Subkey: "Software\Classes\{#Key(I)}\shell"; Flags: uninsdeletekeyifempty; Tasks: menu
#endsub
#for {I = 0; I < DimOf(Classes); I++} MenuParents

; The items are ordered by key name. MultiSelectModel=Player: also shown for more than 15 items.
; A double click or Enter must never run one of them. NeverDefault keeps them from becoming the
; default command of a file type; with several types selected Explorer runs the first item of the
; menu regardless, so they also have to be at the bottom (seen in Windows Sandbox, 2026-12-22).
#sub MenuItem
Root: HKA; Subkey: "Software\Classes\{#Key(I / 2)}\shell\{#Verbs[Verb(I)]}"; ValueType: string; ValueName: "MUIVerb"; ValueData: "{#Labels[Verb(I)]}"; Flags: uninsdeletekey; Tasks: menu
Root: HKA; Subkey: "Software\Classes\{#Key(I / 2)}\shell\{#Verbs[Verb(I)]}"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#AppExe},0"; Tasks: menu
Root: HKA; Subkey: "Software\Classes\{#Key(I / 2)}\shell\{#Verbs[Verb(I)]}"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"; Tasks: menu
Root: HKA; Subkey: "Software\Classes\{#Key(I / 2)}\shell\{#Verbs[Verb(I)]}"; ValueType: string; ValueName: "NeverDefault"; ValueData: ""; Tasks: menu
Root: HKA; Subkey: "Software\Classes\{#Key(I / 2)}\shell\{#Verbs[Verb(I)]}"; ValueType: string; ValueName: "Position"; ValueData: "Bottom"; Tasks: menu
Root: HKA; Subkey: "Software\Classes\{#Key(I / 2)}\shell\{#Verbs[Verb(I)]}\DropTarget"; ValueType: string; ValueName: "CLSID"; ValueData: "{{{#Clsids[Verb(I)]}}"; Tasks: menu
Root: HKA; Subkey: "Software\Classes\{#Key(I / 2)}\shell\{#Verbs[Verb(I)]}"; Flags: deletekey dontcreatekey; Tasks: not menu
#endsub
#for {I = 0; I < 2 * DimOf(Classes); I++} MenuItem
[Code]
const
  SarcKey = 'Software\Classes\.sarc';
  OwnKey = 'Software\SeedArc';
  UserEnvironment = 'Environment';
  MachineEnvironment = 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment';

function SarcIsFree: Boolean;
var
  Owner: String;
begin
  Result := not RegQueryStringValue(HKCR, '.sarc', '', Owner) or (Owner = '') or
    (Owner = '{#ProgId}');
end;

// Gives .sarc up if it is still ours.
procedure ReleaseSarc;
var
  Owner: String;
begin
  if RegQueryStringValue(HKA, SarcKey, '', Owner) and (Owner = '{#ProgId}') then begin
    RegDeleteValue(HKA, SarcKey, '');
    RegDeleteKeyIfEmpty(HKA, SarcKey + '\OpenWithProgids');
    RegDeleteKeyIfEmpty(HKA, SarcKey);
  end;
end;

function EnvironmentKey: String;
begin
  if IsAdminInstallMode then
    Result := MachineEnvironment
  else
    Result := UserEnvironment;
end;

// Adds Dir to PATH or takes it out; every other entry keeps its text and place. True if PATH was
// changed.
function ChangePath(Dir: String; Add: Boolean): Boolean;
var
  Old, Rest, Entry, Kept: String;
  Position: Integer;
  Found: Boolean;
begin
  Result := False;
  if not RegQueryStringValue(HKA, EnvironmentKey, 'Path', Old) then begin
    // No value, or one that cannot be read as text: only the first may be replaced.
    if RegValueExists(HKA, EnvironmentKey, 'Path') then
      exit;
    Old := '';
  end;
  Rest := Old;
  Kept := '';
  Found := False;
  while Rest <> '' do begin
    Position := Pos(';', Rest);
    if Position = 0 then
      Position := Length(Rest) + 1;
    Entry := Copy(Rest, 1, Position - 1);
    if CompareText(RemoveBackslashUnlessRoot(Entry), Dir) = 0 then
      Found := True
    else
      Kept := Kept + Copy(Rest, 1, Position);
    Delete(Rest, 1, Position);
  end;
  if Add and not Found then begin
    if (Old <> '') and (Old[Length(Old)] <> ';') then
      Old := Old + ';';
    Result := RegWriteExpandStringValue(HKA, EnvironmentKey, 'Path', Old + Dir);
  end else if not Add and Found then begin
    // Ours was the last entry: the separator in front of it was added with it.
    if (Old[Length(Old)] <> ';') and (Kept <> '') and (Kept[Length(Kept)] = ';') then
      Delete(Kept, Length(Kept), 1);
    if Kept = '' then
      Result := RegDeleteValue(HKA, EnvironmentKey, 'Path')
    else
      Result := RegWriteExpandStringValue(HKA, EnvironmentKey, 'Path', Kept);
  end;
end;

// The tasks and install location of the installation this one replaces, read before Setup writes
// its own.
var
  PreviousTasks: String;
  PreviousDir: String;

procedure ReadPreviousTasks;
var
  UninstallKey: String;
begin
  UninstallKey := 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{#Copy(SetupSetting("AppId"), 2)}_is1';
  if not RegQueryStringValue(HKA, UninstallKey, 'Inno Setup: Selected Tasks', PreviousTasks) then
    PreviousTasks := '';
  PreviousTasks := ',' + PreviousTasks + ',';
  if not RegQueryStringValue(HKA, UninstallKey, 'InstallLocation', PreviousDir) then
    PreviousDir := '';
  PreviousDir := RemoveBackslashUnlessRoot(PreviousDir);
end;

// OwnKey's PathEntry is the PATH entry Setup added, or empty when it added none: an entry the user
// had before stays theirs. Versions up to 1.1.2 did not note it. With their "path" task the entry
// counts as ours; without it they took every one out, so one that is there now is the user's.
procedure UpdatePath(Wanted: Boolean);
var
  Ours, App: String;
begin
  App := ExpandConstant('{app}');
  if not RegQueryStringValue(HKA, OwnKey, 'PathEntry', Ours) then begin
    Ours := '';
    if Pos(',path,', PreviousTasks) > 0 then begin
      if PreviousDir <> '' then
        Ours := PreviousDir
      else
        Ours := App;
    end;
  end;
  if (Ours <> '') and (not Wanted or (CompareText(Ours, App) <> 0)) then begin
    ChangePath(Ours, False);
    Ours := '';
  end;
  if Wanted and ChangePath(App, True) then
    Ours := App;
  RegWriteStringValue(HKA, OwnKey, 'PathEntry', Ours);
end;

// The desktop shortcut of an earlier installation, if it still starts this program.
procedure RemoveDesktopShortcut;
var
  Link, Target: String;
  Shell: Variant;
begin
  Link := ExpandConstant('{autodesktop}\SeedArc.lnk');
  if (Pos(',desktop,', PreviousTasks) = 0) or not FileExists(Link) then
    exit;
  try
    Shell := CreateOleObject('WScript.Shell');
    Target := Shell.CreateShortcut(Link).TargetPath;
    if (CompareText(Target, ExpandConstant('{app}\{#AppExe}')) = 0) or
       ((PreviousDir <> '') and (CompareText(Target, PreviousDir + '\{#AppExe}') = 0)) then
      DeleteFile(Link);
  except
    Log('The desktop shortcut was left: ' + GetExceptionMessage);
  end;
end;

#sub CheckClash
  if FileExists(Dir + '\{#FindGetFileName(FindHandle)}') then
    Result := '{#FindGetFileName(FindHandle)}';
#endsub
// A file of another program that Setup would replace in Dir and the uninstaller then delete, or
// empty. Where one of our programs is, the folder is ours.
function Clash(Dir: String): String;
begin
  Result := '';
  if FileExists(Dir + '\seedarc_gui.exe') or FileExists(Dir + '\seedarc_shell.exe') or
    FileExists(Dir + '\seedarc.exe') then
    exit;
  if FileExists(Dir + '\platforms\qwindows.dll') then
    Result := 'platforms\qwindows.dll';
#for {FindHandle = FindResult = FindFirst(StageDir + "\*", 0); FindResult; FindResult = FindNext(FindHandle)} CheckClash
end;

function ClashMessage: String;
begin
  Result := Clash(RemoveBackslashUnlessRoot(WizardDirValue));
  if Result <> '' then
    Result := '这个文件夹里有别的程序的文件（' + Result + '），装进去会把它盖掉。请换一个文件夹。';
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Message: String;
begin
  Result := True;
  if (CurPageID = wpSelectDir) and not WizardSilent then begin
    Message := ClashMessage;
    if Message <> '' then begin
      MsgBox(Message, mbError, MB_OK);
      Result := False;
    end;
  end;
end;

// Asked again here for a silent installation, which stops.
function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := ClashMessage;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then
    ReadPreviousTasks;
  if CurStep = ssPostInstall then begin
    if not WizardIsTaskSelected('assoc') then
      ReleaseSarc;
    if not WizardIsTaskSelected('desktop') then
      RemoveDesktopShortcut;
    UpdatePath(WizardIsTaskSelected('path'));
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Ours: String;
begin
  if CurUninstallStep = usPostUninstall then begin
    ReleaseSarc;
    if RegQueryStringValue(HKA, OwnKey, 'PathEntry', Ours) and (Ours <> '') then
      ChangePath(Ours, False);
    RegDeleteValue(HKA, OwnKey, 'PathEntry');
    RegDeleteKeyIfEmpty(HKA, OwnKey);
  end;
end;
