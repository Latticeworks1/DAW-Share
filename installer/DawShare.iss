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

[Messages]
FinishedLabel=DAW Share has been installed. Rescan plugins in your DAW, or start DAW Share from the Start menu.
