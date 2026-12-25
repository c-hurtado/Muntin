param([string[]]$Scenes = @('all'), [string]$Effects = 'yes')
$ErrorActionPreference = 'Stop'
function T($m) { "[{0:HH:mm:ss}] {1}" -f (Get-Date), $m }
New-Item -ItemType Directory out, apps -Force | Out-Null
T 'tools'
if ($Scenes -contains 'settings') { $runtimes = Start-Job { # What the settings window needs: the x64 .NET 9 runtime and Windows App Runtime, both from Microsoft
  $ProgressPreference = 'SilentlyContinue'; Set-Location $env:TEMP
  Invoke-WebRequest https://dot.net/v1/dotnet-install.ps1 -OutFile di.ps1; ./di.ps1 -Channel 9.0 -Runtime dotnet -Architecture x64 -InstallDir 'C:\Program Files\dotnet\x64' | Select-Object -Last 1
  Invoke-WebRequest https://aka.ms/windowsappsdk/2.2/latest/windowsappruntimeinstall-x64.exe -OutFile war.exe; $p = Start-Process ./war.exe '--quiet' -PassThru; "Windows App Runtime done: $($p.WaitForExit(150000)) $($p.ExitCode)"
} }
$choco = Start-Job { choco install ffmpeg -y --no-progress | Select-Object -Last 2 }
dotnet build demo/DemoApp -c Release -o apps --nologo -v q; if ($LASTEXITCODE) { exit 1 }
foreach ($n in 'Editor','Terminal','Charts','Canvas','Notes','Music','Backdrop') { Copy-Item apps/DemoApp.exe "apps/$n.exe" }
Copy-Item demo/DemoApp/views apps/views -Recurse -Force; Copy-Item demo/wallpaper.png apps
dotnet build demo/Director -c Release -o director --nologo -v q; if ($LASTEXITCODE) { exit 1 }
Receive-Job $choco -Wait
$env:Path = [Environment]::GetEnvironmentVariable('Path','Machine') + ';C:\ProgramData\chocolatey\bin;' + $env:Path
T 'desktop'
$ErrorActionPreference = 'Continue'
# Something on the runner keeps starting wsl.exe, which opens a console window: it starts nothing instead
$ifeo = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\wsl.exe'; New-Item $ifeo -Force | Out-Null; Set-ItemProperty $ifeo Debugger 'C:\Windows\System32\systray.exe'
# Rounded corners and see-through surfaces, which Windows turns off on a machine without a graphics card
New-Item 'HKLM:\SOFTWARE\Microsoft\Windows\Dwm' -Force -ErrorAction SilentlyContinue | Out-Null
Set-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\Dwm' ForceEffectMode 2 -Type DWord
if ($Effects -eq 'yes') { Stop-Process -Name dwm -Force -ErrorAction SilentlyContinue; Start-Sleep 4 }
# The first sign-in page of a new Windows covers the desktop: closed unanswered, and not shown again
$oobe = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\OOBE'; New-Item $oobe -Force | Out-Null; Set-ItemProperty $oobe DisablePrivacyExperience 1
Get-Process | Where-Object SessionId -eq (Get-Process -Id $PID).SessionId | Group-Object Name | ForEach-Object Name | Join-String -Separator ' '
Stop-Process -Name WWAHost, CloudExperienceHostBroker, UserOOBEBroker, FirstLogonAnim, msoobe -Force -ErrorAction SilentlyContinue
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class D {
 [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] public struct DEVMODE { [MarshalAs(UnmanagedType.ByValTStr, SizeConst=32)] public string n; public short sv, dv, sz, ex; public int f; public int px, py, o, fo; public short c, d, y, t, co; [MarshalAs(UnmanagedType.ByValTStr, SizeConst=32)] public string fn; public short lp; public int bpp, w, h, fl, hz, a,b,c2,d2,e,g,i,j; }
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern bool EnumDisplaySettingsW(string d, int m, ref DEVMODE v);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int ChangeDisplaySettingsW(ref DEVMODE v, int f);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern bool SystemParametersInfoW(uint a, uint b, string c, uint d);
 public static int Set(int w,int h){ var v=new DEVMODE(); v.sz=(short)Marshal.SizeOf(typeof(DEVMODE)); EnumDisplaySettingsW(null,-1,ref v); v.w=w; v.h=h; v.f=0x80000|0x100000; return ChangeDisplaySettingsW(ref v,0); }
}
'@
"display: $([D]::Set(1920,1080))"
$adv = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'
Set-ItemProperty $adv HideIcons 1; Set-ItemProperty $adv ShowTaskViewButton 0
Set-ItemProperty $adv TaskbarDa 0 -ErrorAction SilentlyContinue
New-Item 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Search' -Force | Out-Null
Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Search' SearchboxTaskbarMode 0
New-Item 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\Windows Search' -Force | Out-Null; Set-ItemProperty 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\Windows Search' SearchOnTaskbarMode 0
$p = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize'
Set-ItemProperty $p AppsUseLightTheme 0; Set-ItemProperty $p SystemUsesLightTheme 0; Set-ItemProperty $p EnableTransparency 0
[void][D]::SystemParametersInfoW(20, 0, "$PWD\demo\wallpaper.png", 3)
Stop-Process -Name explorer -Force; Start-Sleep 3; if (!(Get-Process explorer -ErrorAction SilentlyContinue)) { Start-Process explorer }
Start-Sleep 6
Get-Process | Where-Object { $_.MainWindowTitle } | ForEach-Object { "open: $($_.Name) '$($_.MainWindowTitle)'" }
Get-Process hosted-compute-agent, wsl -ErrorAction SilentlyContinue | Where-Object MainWindowHandle | ForEach-Object { [void]$_.MainWindowHandle }
Add-Type 'using System; using System.Runtime.InteropServices; public static class S { [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c); }'
Get-Process | Where-Object { $_.MainWindowTitle -and $_.Name -ne 'explorer' } | ForEach-Object { [void][S]::ShowWindow($_.MainWindowHandle, 0) } # The runner's own consoles, out of the picture
T 'Muntin'
$setup = (Get-ChildItem muntin -Filter *setup.exe)[0].FullName
$home2 = "$env:LOCALAPPDATA\Muntin"; New-Item -ItemType Directory $home2 -Force | Out-Null
Copy-Item demo/settings.json $home2\settings.json
$x = Start-Process $setup '/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART' -PassThru; [void]$x.WaitForExit(60000)
if (!(Get-Process Muntin -ErrorAction SilentlyContinue)) { Start-Process "$home2\Muntin.exe" }
Start-Sleep 3
# Its tray icon on the taskbar, not in the overflow
Get-ChildItem 'HKCU:\Control Panel\NotifyIconSettings' -ErrorAction SilentlyContinue | Where-Object { $_.GetValue('ExecutablePath') -like '*Muntin*' } | ForEach-Object { "promoted $($_.PSChildName)"; Set-ItemProperty $_.PSPath IsPromoted 1 }
if ($runtimes) { [void](Wait-Job $runtimes -Timeout 200); Receive-Job $runtimes }
# The runner's own windows: a paging file notice and a WSL notice
Stop-Process -Name SystemPropertiesPerformance, wsl, WindowsTerminal, OpenConsole -Force -ErrorAction SilentlyContinue
Start-Sleep 2
T 'record'
& ./director/Director.exe @Scenes
T 'done'
Get-ChildItem $home2 -Recurse -Filter *.log | ForEach-Object { Copy-Item $_.FullName "out/muntin-$($_.Name)" }
Get-ChildItem out | Format-Table Name, Length
exit 0
