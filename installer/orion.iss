; Inno Setup script for a test installer of the community build.
; Build it with make_installer.bat, which passes:
;   AppVersion  contents of VERSION
;   SourceDir   the Release build output (Orion\bin\x64\Release\...\win-x64)
;   CrtDir      the MSVC runtime DLLs (VC\Redist\MSVC\<ver>\x64\Microsoft.VC*.CRT)
;
; Installs per user (no administrator rights) into
; %LOCALAPPDATA%\Programs\Cassini. The build output is self-contained (.NET and
; the Windows App SDK ship with it); the MSVC runtime is copied next to each
; executable that needs it, so testers do not need the VC++ Redistributable.
; Profiles and settings live in %LOCALAPPDATA%\com.kagi.orion and are kept on
; uninstall.

#ifndef AppVersion
  #error Run make_installer.bat (AppVersion is not defined)
#endif
#ifndef SourceDir
  #error Run make_installer.bat (SourceDir is not defined)
#endif
#ifndef CrtDir
  #error Run make_installer.bat (CrtDir is not defined)
#endif

[Setup]
AppId={{1D3C372A-EE4C-4E72-8742-3CF4784885BF}
AppName=Cassini
AppVersion={#AppVersion}
AppVerName=Cassini {#AppVersion}
AppPublisher=Cassini (community build of Orion)
DefaultDirName={localappdata}\Programs\Cassini
DefaultGroupName=Cassini
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir=Output
OutputBaseFilename=Cassini-Setup-{#AppVersion}
SetupIconFile=..\Orion\Assets\cassini.ico
UninstallDisplayIcon={app}\Cassini.exe
UninstallDisplayName=Cassini
WizardStyle=modern
Compression=lzma2
SolidCompression=yes
ShowLanguageDialog=auto

[Languages]
#if FileExists(AddBackslash(CompilerPath) + "Languages\Slovak.isl")
Name: "slovak"; MessagesFile: "compiler:Languages\Slovak.isl"
#endif
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
; Debug symbols, logs and link-time files are left out (the WebKit symbols
; alone are over 1.5 GB). The Orion.* files are leftovers from builds made
; before the exe was renamed to Cassini.exe.
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "*.pdb,*.ilk,*.lib,*.exp,*.log,*.iobj,*.ipdb,\Orion.exe,\Orion.dll,\Orion.pri,\Orion.deps.json,\Orion.runtimeconfig.json"; Flags: ignoreversion recursesubdirs createallsubdirs
; MSVC runtime beside Cassini.exe and beside each engine's helper processes.
Source: "{#CrtDir}\*.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#CrtDir}\*.dll"; DestDir: "{app}\engines\blink"; Flags: ignoreversion
Source: "{#CrtDir}\*.dll"; DestDir: "{app}\engines\webkit"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Cassini"; Filename: "{app}\Cassini.exe"
Name: "{autodesktop}\Cassini"; Filename: "{app}\Cassini.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\Cassini.exe"; Description: "{cm:LaunchProgram,Cassini}"; Flags: nowait postinstall skipifsilent

[InstallDelete]
; The exe was renamed from Orion.exe; an upgrade over an older install
; removes the old entry point.
Type: files; Name: "{app}\Orion.exe"
Type: files; Name: "{app}\Orion.dll"
Type: files; Name: "{app}\Orion.pri"
Type: files; Name: "{app}\Orion.deps.json"
Type: files; Name: "{app}\Orion.runtimeconfig.json"

[UninstallDelete]
; Written next to Cassini.exe at run time.
Type: files; Name: "{app}\cef_debug.log"
Type: files; Name: "{app}\adblock.log"
