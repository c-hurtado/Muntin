$ErrorActionPreference = 'Continue'
$script:failed = 0
function T($m) { "[{0:HH:mm:ss}] {1}" -f (Get-Date), $m }
function Check($name, $ok, $more = '') { if ($ok) { "  PASS  $name $more" } else { $script:failed++; "  FAIL  $name $more" } }
Add-Type -AssemblyName System.Windows.Forms, System.Drawing, UIAutomationClient, UIAutomationTypes
Add-Type @'
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class W {
 public delegate bool P(IntPtr h, IntPtr l);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c, string t);
 [DllImport("user32.dll")] static extern bool EnumWindows(P p, IntPtr l);
 [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr h, P p, IntPtr l);
 [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
 [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
 [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
 [DllImport("user32.dll")] public static extern IntPtr MonitorFromPoint(long p, uint f);
 [StructLayout(LayoutKind.Sequential)] public struct CD { public IntPtr d; public int n; public IntPtr p; }
 [DllImport("user32.dll")] static extern IntPtr SendMessageTimeoutW(IntPtr h, uint m, IntPtr w, ref CD l, uint f, uint t, out IntPtr r);
 public static bool Tell(IntPtr h, long id, string text) { var c = new CD { d = (IntPtr)id, n = text.Length * 2, p = Marshal.StringToHGlobalUni(text) }; IntPtr r; return SendMessageTimeoutW(h, 0x4A, IntPtr.Zero, ref c, 2, 10000, out r) != IntPtr.Zero && r != IntPtr.Zero; }
 static string Text(IntPtr h) { var s = new StringBuilder(500); GetWindowTextW(h, s, 500); return s.ToString(); }
 // The visible windows of a process, with the texts inside them
 public static List<string> Of(int pid) { var o = new List<string>(); EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid && IsWindowVisible(h)) { var t = Text(h); EnumChildWindows(h, (c, m) => { var x = Text(c); if (x != "") t += " | " + x; return true; }, IntPtr.Zero); o.Add(t); } return true; }, IntPtr.Zero); return o; }
}
'@
function Shot($name) {
  $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds; $i = New-Object Drawing.Bitmap $b.Width, $b.Height; $g = [Drawing.Graphics]::FromImage($i)
  try { $g.CopyFromScreen(0, 0, 0, 0, $i.Size); $i.Save("$PWD\out\$name.png") } catch { "  no picture: $_" }
}
$app = "$env:LOCALAPPDATA\Muntin"; $exe = "$app\Muntin.exe"; $file = "$app\settings.json"
function Install($folder) {
  $setup = (Get-ChildItem $folder -Filter *setup.exe)[0].FullName
  $x = Start-Process $setup '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=$PWD\out\install-$folder.txt" -PassThru
  $ended = $x.WaitForExit(90000)
  Check "install $folder" ($ended -and $x.ExitCode -eq 0) "(exit code $($x.ExitCode))"
}
function StartMuntin { if (!(Get-Process Muntin -ErrorAction SilentlyContinue)) { Start-Process $exe }; Start-Sleep 4; Check 'Muntin runs' ([W]::FindWindowW('Muntin', $null) -ne [IntPtr]::Zero) }
function OpenSettings($name) { # What the tray's "Settings..." does
  $p = Start-Process "$app\Settings\Muntin.Settings.exe" '--muntin', "`"$exe`"" -PassThru -ErrorAction SilentlyContinue
  $h = [IntPtr]::Zero
  foreach ($n in 1..60) { Start-Sleep -Milliseconds 500; $h = [W]::FindWindowW('WinUIDesktopWin32WindowClass', 'Muntin Settings'); if ($h -ne [IntPtr]::Zero) { break }; if ($n -gt 16 -and ([W]::Of($p.Id).Count -or $p.HasExited)) { break } }
  Start-Sleep 3; Shot $name
  if ($h -ne [IntPtr]::Zero) { "  the settings window opened after about $([math]::Round($n / 2, 1)) s" } else { "  instead of the window: $([W]::Of($p.Id) -join ' || ')$(if ($p.HasExited) { " exit code $($p.ExitCode)" })" }
  $script:window = $h; $script:settings = $p
}
function CloseSettings { if ($window -ne [IntPtr]::Zero) { [void][W]::PostMessageW($window, 0x10, 0, 0) }; if (!$settings.WaitForExit(6000)) { Stop-Process -Id $settings.Id -Force } }
function Value($key) { try { (Get-Content $file -Raw | ConvertFrom-Json).properties.$key.value } catch { "unreadable: $_" } }

T 'a PC without .NET and the Windows App Runtime'
Get-AppxPackage *WindowsAppRuntime* | ForEach-Object { "  removing $($_.Name)"; Remove-AppxPackage $_ -ErrorAction SilentlyContinue }
foreach ($d in 'C:\Program Files\dotnet', 'C:\Program Files (x86)\dotnet') { if (Test-Path $d) { Rename-Item $d dotnet.off -ErrorAction SilentlyContinue; "  $d away: $(!(Test-Path $d))" } }
Remove-Item Env:DOTNET_ROOT, Env:DOTNET_ROOT_X64, Env:DOTNET_ROOT_ARM64 -ErrorAction SilentlyContinue

T 'the released 0.3.0'
New-Item -ItemType Directory $app -Force | Out-Null
# Settings of someone who has used it: they must survive the update
'{"properties":{"fancyzones_arrangeMode":{"value":0},"fancyzones_dockGap":{"value":7},"fancyzones_dockKeys":{"value":true},"some_future_key":{"value":"kept"}},"name":"FancyZones","version":"1.0"}' | Set-Content $file -NoNewline
Install old; StartMuntin
OpenSettings 'old-settings'
"  0.3.0 opens its settings window here: $($window -ne [IntPtr]::Zero)"
CloseSettings

function Hammer($label, $seconds) { # Muntin saves again and again while something else reads the file: how often is it half written?
  $reader = Start-ThreadJob { param($f, $s) $bad = 0; $n = 0; $end = (Get-Date).AddSeconds($s); while ((Get-Date) -lt $end) { try { $o = [IO.File]::Open($f, 'Open', 'Read', 'ReadWrite,Delete'); $r = [IO.StreamReader]::new($o); $t = $r.ReadToEnd(); $r.Dispose(); $n++; if (!$t.EndsWith('}')) { $bad++ } } catch { }; Start-Sleep -Milliseconds 1 }; "$n $bad" } -ArgumentList $file, $seconds
  $muntin = [W]::FindWindowW('Muntin', $null); $monitor = [W]::MonitorFromPoint(0, 1); $end = (Get-Date).AddSeconds($seconds); $saves = 0; $refused = 0
  while ((Get-Date) -lt $end) { $m = if ($saves % 2) { 'dock' } else { 'stage' }; if ([W]::Tell($muntin, 0x465A4443, "mode`n$m #$monitor")) { $saves++ } else { $refused++; if ($refused -gt 50) { break } } }
  $n, $bad = ($reader | Receive-Job -Wait).Split(' ')
  "  $label`: $saves saves ($refused refused), read $n times, $bad of them half written"
  $script:bad = [int]$bad; $script:saves = $saves; $script:refused = $refused
}
T 'saving, 0.3.0'
Hammer '0.3.0' 8
Start-Sleep 1; "  readable afterwards: $(Value fancyzones_dockGap)"
Copy-Item $file out\settings-old.json

T 'update to the new build while Muntin runs'
$before = Value fancyzones_dockGap
Install new; StartMuntin
Check 'the settings survive the update' ((Value fancyzones_dockGap) -eq 7 -and (Value some_future_key) -eq 'kept') "(gap $(Value fancyzones_dockGap), unknown key $(Value some_future_key))"
"  Settings folder: {0:N0} MB, Muntin.exe {1}" -f ((Get-ChildItem $app\Settings -Recurse -File | Measure-Object Length -Sum).Sum / 1MB), (Get-Item $exe).VersionInfo.FileVersion
OpenSettings 'new-settings'
Check 'the settings window opens without .NET or the Windows App Runtime' ($window -ne [IntPtr]::Zero)
if ($window -ne [IntPtr]::Zero) {
  $root = [Windows.Automation.AutomationElement]::FromHandle($window); $all = [Windows.Automation.TreeScope]::Descendants
  $by = { param($p, $v) New-Object Windows.Automation.PropertyCondition $p, $v }
  foreach ($s in 'Arrange', 'Stage', 'Dock', 'Desktop pages', 'Scenes', 'Look', 'Apps', 'Shortcuts', 'Startup') {
    $item = $root.FindAll($all, (& $by ([Windows.Automation.AutomationElement]::NameProperty) $s)) | Where-Object { $_.Current.ControlType.ProgrammaticName -eq 'ControlType.ListItem' } | Select-Object -First 1
    if ($item) { $item.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select(); Start-Sleep -Milliseconds 900; Shot "section-$($s -replace ' ')" }
    Check "section $s" ($item -and ![W]::FindWindowW('WinUIDesktopWin32WindowClass', 'Muntin Settings').Equals([IntPtr]::Zero))
  }
  # A switch in the window reaches the file, and Muntin keeps running with it
  $look = $root.FindAll($all, (& $by ([Windows.Automation.AutomationElement]::NameProperty) 'Look')) | Where-Object { $_.Current.ControlType.ProgrammaticName -eq 'ControlType.ListItem' } | Select-Object -First 1
  if ($look) { $look.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select(); Start-Sleep 1 }
  $toggle = $root.FindAll($all, (& $by ([Windows.Automation.AutomationElement]::IsTogglePatternAvailableProperty) $true)) | Where-Object { !$_.Current.IsOffscreen } | Select-Object -First 1
  $was = (Get-Content $file -Raw)
  if ($toggle) { "  switching '$($toggle.Current.Name)'"; $toggle.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Toggle(); Start-Sleep 2 }
  Check 'a switch in the window is saved' ($toggle -and (Get-Content $file -Raw) -ne $was)
}
CloseSettings
T 'saving, new build'
Hammer 'new' 8
Check 'no reader sees half a file' ($bad -eq 0 -and $saves -gt 20)
Check 'no save is refused' ($refused -eq 0) "($refused)"
Check 'nothing else in the file is lost' ((Value fancyzones_dockGap) -eq 7 -and (Value some_future_key) -eq 'kept')
Check 'no temp files stay behind' (!(Get-ChildItem $app -Filter *.tmp)) "$((Get-ChildItem $app -Filter *.tmp).Name)"
$muntin = [W]::FindWindowW('Muntin', $null); $monitor = [W]::MonitorFromPoint(0, 1)
foreach ($m in 'stage', 'dock') { # Muntin has to notice its own save: that goes through the file
  [void][W]::Tell($muntin, 0x465A4443, "mode`n$m #$monitor"); Start-Sleep 2
  $s = & $exe status --json | Out-String; Check "Muntin follows the saved mode ($m)" ($s -match "`"mode`"\s*:\s*`"$m`"") ($s.Substring(0, [math]::Min(300, $s.Length)) -replace '\s+', ' ')
}

Get-ChildItem $app\Logs -Recurse -File | ForEach-Object { Get-Content $_.FullName | Select-String "couldn't be written|can't be read" | Select-Object -First 8 }
T 'start at sign-in'
& $exe startup on | Out-Null; Start-Sleep 1; Check 'startup on makes the task' ((& $exe startup status | Out-String).Trim() -eq 'on')
& $exe startup off | Out-Null; Start-Sleep 1; Check 'startup off removes it' ((& $exe startup status | Out-String).Trim() -eq 'off')
T 'back to 0.3.0, as someone who wants the old version again would'
Install old; StartMuntin
Check 'the settings survive going back' ((Value fancyzones_dockGap) -eq 7)
Check 'the old settings files are the only ones' (!(Test-Path $app\Settings\coreclr.dll))
Install new; StartMuntin
Check 'and forward again' (Test-Path $app\Settings\coreclr.dll)

T 'uninstall'
$u = Get-ChildItem $app -Filter unins*.exe | Select-Object -First 1
$x = Start-Process $u.FullName '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -PassThru; [void]$x.WaitForExit(60000); Start-Sleep 5
Check 'uninstall removes the program' (!(Test-Path $exe) -and !(Test-Path $app\Settings))
Check 'uninstall keeps the settings' (Test-Path $file)
"  left: $((Get-ChildItem $app).Name -join ', ')"
T "done, $script:failed failed"
exit $script:failed
