$ErrorActionPreference = 'Continue'
New-Item -ItemType Directory out -Force | Out-Null
"PS $($PSVersionTable.PSVersion) session $((Get-Process -Id $PID).SessionId) user $env:USERNAME cores $env:NUMBER_OF_PROCESSORS arch $env:PROCESSOR_ARCHITECTURE"
Get-CimInstance Win32_VideoController | Format-List Name,CurrentHorizontalResolution,CurrentVerticalResolution,CurrentRefreshRate,DriverVersion
query session
(Get-CimInstance Win32_OperatingSystem).Caption
Add-Type @'
using System; using System.Runtime.InteropServices; using System.Collections.Generic;
public static class D {
 [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] public struct DEVMODE {
  [MarshalAs(UnmanagedType.ByValTStr, SizeConst=32)] public string n; public short sv, dv, sz, ex; public int f; public int px, py, o, fo; public short c, d, y, t, co;
  [MarshalAs(UnmanagedType.ByValTStr, SizeConst=32)] public string fn; public short lp; public int bpp, w, h, fl, hz, a,b,c2,d2,e,g,i,j; }
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern bool EnumDisplaySettingsW(string d, int m, ref DEVMODE v);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int ChangeDisplaySettingsW(ref DEVMODE v, int f);
 public static List<string> Modes(){ var l=new List<string>(); var v=new DEVMODE(); v.sz=(short)Marshal.SizeOf(typeof(DEVMODE)); for(int i=0;EnumDisplaySettingsW(null,i,ref v);i++) l.Add(v.w+"x"+v.h+"@"+v.hz+" "+v.bpp); return l; }
 public static int Set(int w,int h){ var v=new DEVMODE(); v.sz=(short)Marshal.SizeOf(typeof(DEVMODE)); EnumDisplaySettingsW(null,-1,ref v); v.w=w; v.h=h; v.f=0x80000|0x100000; return ChangeDisplaySettingsW(ref v,0); }
}
'@
"modes: " + (([D]::Modes() | Select-Object -Unique) -join ', ')
foreach ($m in @(3840,2160),@(2560,1440),@(1920,1080)) { "set $($m[0])x$($m[1]) -> $([D]::Set($m[0],$m[1]))"; Start-Sleep 1; $v=New-Object D+DEVMODE; $v.sz=[Runtime.InteropServices.Marshal]::SizeOf($v); [void][D]::EnumDisplaySettingsW($null,-1,[ref]$v); " now $($v.w)x$($v.h)"; if ($v.w -eq $m[0]) { break } }
"t $(Get-Date -Format HH:mm:ss)"; choco install ffmpeg -y --no-progress | Select-Object -Last 3
$env:Path = [Environment]::GetEnvironmentVariable('Path','Machine') + ';' + $env:Path
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Get-Process | Where-Object MainWindowTitle | Format-Table Name, MainWindowTitle
Get-Process explorer, dwm, WindowsTerminal -ErrorAction SilentlyContinue | Format-Table Name, SessionId
"apps: "; Get-Command wt, notepad, code, msedge -ErrorAction SilentlyContinue | Format-Table Name, Source
Start-Process notepad; Start-Process explorer 'C:\Windows'
Start-Sleep 4
Start-Process "$PWD\muntin\$((Get-ChildItem muntin -Recurse -Filter *setup.exe)[0].Name)" -ArgumentList '/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART' -PassThru | ForEach-Object { [void]$_.WaitForExit(60000) }
Get-ChildItem "$env:LOCALAPPDATA\Programs\Muntin","$env:LOCALAPPDATA\Muntin" -ErrorAction SilentlyContinue | Select-Object FullName -First 20
$exe = (Get-ChildItem "$env:LOCALAPPDATA" -Recurse -Filter Muntin.exe -ErrorAction SilentlyContinue)[0].FullName
"exe $exe"; if (!(Get-Process Muntin -ErrorAction SilentlyContinue)) { Start-Process $exe }
Start-Sleep 6
Get-Process Muntin | Format-Table Id, StartTime, SessionId
"--- ddagrab"
ffmpeg -hide_banner -y -f lavfi -i "ddagrab=framerate=60" -t 6 -vf "hwdownload,format=bgra" -c:v libx264 -preset ultrafast -qp 12 out/dda.mp4 2>&1 | Select-Object -Last 12
"--- gdigrab"
ffmpeg -hide_banner -y -f gdigrab -framerate 60 -i desktop -t 6 -c:v libx264 -preset ultrafast -qp 12 out/gdi.mp4 2>&1 | Select-Object -Last 6
$s = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
$b = New-Object Drawing.Bitmap $s.Width, $s.Height; $g=[Drawing.Graphics]::FromImage($b); $g.CopyFromScreen(0,0,0,0,$b.Size); $b.Save("$PWD\out\shot.png")
Get-ChildItem "$env:LOCALAPPDATA\Muntin" -Recurse -Filter *.log -ErrorAction SilentlyContinue | ForEach-Object { Copy-Item $_.FullName out }
Copy-Item "$env:LOCALAPPDATA\Muntin\settings.json" out -ErrorAction SilentlyContinue
exit 0
