; Windows installer of the staged package (the directory the .zip holds), per user and without administrator rights.
;   ISCC /DAppVersion=1.2.3 /DPackageDir=<stage\Segarecomp> /DOutputDir=<dist> /DOutputName=<name> segarecomp.iss
; The player's library, settings and saves are not inside the installation and uninstalling does not touch them.

[Setup]
; AppId ties an update to the installation it replaces: never change it.
AppId={{8C6B2E54-6E0B-4E57-9D1E-5B7C3A1F9D42}
AppName=Segarecomp
AppVersion={#AppVersion}
AppPublisher=segarecomp
AppPublisherURL=https://github.com/marinocg/segarecomp
DefaultDirName={autopf}\Segarecomp
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutputDir}
OutputBaseFilename={#OutputName}
SetupIconFile=Segarecomp.ico
UninstallDisplayIcon={app}\Segarecomp.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern

[Tasks]
Name: desktopicon; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[InstallDelete]
; An update leaves no file of the earlier release among the product's own folders.
Type: filesandordirs; Name: "{app}\runtime"; Check: IsUpdate
Type: filesandordirs; Name: "{app}\toolchain"; Check: IsUpdate
Type: filesandordirs; Name: "{app}\sdl3"; Check: IsUpdate
Type: filesandordirs; Name: "{app}\assets"; Check: IsUpdate

[Files]
Source: "{#PackageDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Icons]
Name: "{autoprograms}\Segarecomp"; Filename: "{app}\Segarecomp.exe"
Name: "{autodesktop}\Segarecomp"; Filename: "{app}\Segarecomp.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\Segarecomp.exe"; Description: "{cm:LaunchProgram,Segarecomp}"; Flags: nowait postinstall skipifsilent

[Code]
function IsUpdate: Boolean;
begin
  Result := FileExists(ExpandConstant('{app}\Segarecomp.exe'));
end;
