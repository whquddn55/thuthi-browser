; The installer for Windows, made with Inno Setup:
;   iscc /DVersion=0.6.0 /DSource=C:\path\to\thuthi-browser packaging\windows.iss
; For this user only, so it needs no administrator. The browser is in the folder
; "app", which it exchanges for the next version by itself (updater.cpp). The
; path stays the same, and with it what the firewall allows.

[Setup]
; Also in updater.cpp.
AppId={{8D0F5B7E-3C1B-4B0B-9C53-6E2B1B0E7A41}
AppName=thuthi-browser
AppVersion={#Version}
AppVerName=thuthi-browser
AppPublisher=thuthi-browser
AppPublisherURL=https://github.com/whquddn55/thuthi-browser
DefaultDirName={localappdata}\Programs\thuthi-browser
PrivilegesRequired=lowest
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17134
OutputBaseFilename=thuthi-browser-windows-setup
OutputDir=.
SetupIconFile=..\host\views\icon\thuthi-browser.ico
UninstallDisplayIcon={app}\app\thuthi_browser_views.exe
WizardStyle=modern
Compression=lzma2/fast
SolidCompression=yes
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "korean"; MessagesFile: "compiler:Languages\Korean.isl"

[InstallDelete]
; Not a mix of two versions.
Type: filesandordirs; Name: "{app}\app"
Type: filesandordirs; Name: "{app}\.app.update"

[Files]
Source: "{#Source}\*"; DestDir: "{app}\app"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{userprograms}\뚜띠 브라우저"; Filename: "{app}\app\thuthi_browser_views.exe"; AppUserModelID: "thuthi-browser"
Name: "{userdesktop}\뚜띠 브라우저"; Filename: "{app}\app\thuthi_browser_views.exe"; AppUserModelID: "thuthi-browser"

[Registry]
; What Windows needs to offer it as the default browser.
#define Root "Software\Clients\StartMenuInternet\thuthi-browser"
#define Program "{app}\app\thuthi_browser_views.exe"
Root: HKCU; Subkey: "{#Root}"; ValueType: string; ValueData: "thuthi-browser"; Flags: uninsdeletekey
Root: HKCU; Subkey: "{#Root}\DefaultIcon"; ValueType: string; ValueData: "{#Program},0"
Root: HKCU; Subkey: "{#Root}\shell\open\command"; ValueType: string; ValueData: """{#Program}"""
Root: HKCU; Subkey: "{#Root}\Capabilities"; ValueType: string; ValueName: "ApplicationName"; ValueData: "thuthi-browser"
Root: HKCU; Subkey: "{#Root}\Capabilities"; ValueType: string; ValueName: "ApplicationIcon"; ValueData: "{#Program},0"
Root: HKCU; Subkey: "{#Root}\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "thuthi-browser"
Root: HKCU; Subkey: "{#Root}\Capabilities\URLAssociations"; ValueType: string; ValueName: "http"; ValueData: "ThuthiBrowserHTML"
Root: HKCU; Subkey: "{#Root}\Capabilities\URLAssociations"; ValueType: string; ValueName: "https"; ValueData: "ThuthiBrowserHTML"
Root: HKCU; Subkey: "{#Root}\Capabilities\FileAssociations"; ValueType: string; ValueName: ".html"; ValueData: "ThuthiBrowserHTML"
Root: HKCU; Subkey: "{#Root}\Capabilities\FileAssociations"; ValueType: string; ValueName: ".htm"; ValueData: "ThuthiBrowserHTML"
Root: HKCU; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "thuthi-browser"; ValueData: "{#Root}\Capabilities"; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Classes\ThuthiBrowserHTML"; ValueType: string; ValueData: "thuthi-browser"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\ThuthiBrowserHTML\DefaultIcon"; ValueType: string; ValueData: "{#Program},0"
Root: HKCU; Subkey: "Software\Classes\ThuthiBrowserHTML\shell\open\command"; ValueType: string; ValueData: """{#Program}"" ""%1"""

[Run]
Filename: "{app}\app\thuthi_browser_views.exe"; Description: "{cm:LaunchProgram,thuthi-browser}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; The files of later versions are not the ones that were installed.
Type: filesandordirs; Name: "{app}\app"
Type: filesandordirs; Name: "{app}\.app.update"
