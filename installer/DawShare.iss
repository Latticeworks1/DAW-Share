; Inno Setup script for the DAW Share Windows installer (VST3 and standalone app).
;   ISCC /DAppVersion=<x.y.z> /DSourceDir=<dir with DAW Share.vst3 and DAW Share.exe> /DRepoDir=<repo root> /O<outdir> installer\DawShare.iss

#ifndef AppVersion
  #error AppVersion must be defined
#endif
#ifndef SourceDir
  #error SourceDir must be defined
#endif
#ifndef RepoDir
  #error RepoDir must be defined
#endif

[Setup]
AppId={{7A1D6C52-3B0E-4E0B-9C55-2F4B8D1A6E90}
AppName=DAW Share
AppVersion={#AppVersion}
AppVerName=DAW Share {#AppVersion}
AppPublisher=Latticeworks1
AppPublisherURL=https://github.com/Latticeworks1/DAW-Share
AppSupportURL=https://github.com/Latticeworks1/DAW-Share/issues
DefaultDirName={autopf}\DAW Share
DisableDirPage=yes
DisableProgramGroupPage=yes
; A DAW that has the plugin open keeps it from being replaced. Setup looks only at .exe, .dll and .chm files unless told.
CloseApplicationsFilter=*.exe,*.dll,*.vst3
UninstallDisplayName=DAW Share {#AppVersion}
LicenseFile={#RepoDir}\LICENSE
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputBaseFilename=DAW-Share-windows-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "{#SourceDir}\DAW Share.vst3\*"; DestDir: "{commoncf64}\VST3\DAW Share.vst3"; Flags: recursesubdirs createallsubdirs ignoreversion
Source: "{#SourceDir}\DAW Share.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\DAW Share"; Filename: "{app}\DAW Share.exe"

[UninstallDelete]
Type: filesandordirs; Name: "{commoncf64}\VST3\DAW Share.vst3"

[Code]
const
  UninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{7A1D6C52-3B0E-4E0B-9C55-2F4B8D1A6E90}_is1';

function InstalledVersion: String;
begin
  if not RegQueryStringValue(HKLM64, UninstallKey, 'DisplayVersion', Result) then
    Result := '';
end;

{ A copy in the per-user folder is loaded by some DAWs instead of the one installed here. }
function PersonalCopy: String;
begin
  Result := ExpandConstant('{localappdata}\Programs\Common\VST3\DAW Share.vst3');
  if not (DirExists(Result) or FileExists(Result)) then
    Result := '';
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  if InstalledVersion <> '' then
    Result := 'DAW Share ' + InstalledVersion + ' is already on this computer and will be replaced by {#AppVersion}.'
  else
    Result := 'DAW Share {#AppVersion} will be installed.';
  Result := Result + NewLine + NewLine + 'Your saved connection and received files are kept.';
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Other: String;
begin
  if CurStep <> ssPostInstall then
    exit;
  Other := PersonalCopy;
  if Other = '' then
    exit;
  if SuppressibleMsgBox('Another copy of DAW Share was found:' + #13#10 + Other + #13#10#13#10
      + 'Your DAW may load it instead of the new one. Remove it?', mbConfirmation, MB_YESNO, IDYES) = IDYES then
    if not (DelTree(Other, True, True, True)) then
      SuppressibleMsgBox('It could not be removed. Close your DAW and delete it yourself:' + #13#10 + Other, mbError, MB_OK, IDOK);
end;

[Messages]
FinishedLabel=DAW Share has been installed. Restart your DAW to use it, or start DAW Share from the Start menu.
