param([int]$Seconds = 40, [switch]$Swallow, [string]$Out = "$env:TEMP\scroll-probe\mouse-probe.txt")
# Prototype for the interactive overview (v-next #3): does a WH_MOUSE_LL hook see usable physical coordinates over the click-through
# NOREDIRECTIONBITMAP overlay DesktopScroll uses, on a 100% monitor next to a 150% one, and can it swallow clicks?
# It only observes the clicks you make: it opens one invisible overlay per monitor, draws a small red marker where the hook says the
# mouse is, and logs each left click. -Swallow also eats left clicks (nothing underneath receives them). Right-click or the timeout ends it.
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.IO; using System.Runtime.InteropServices; using System.Text;
public static class MouseProbe {
  [StructLayout(LayoutKind.Sequential)] struct PT { public int X, Y; }
  [StructLayout(LayoutKind.Sequential)] struct RC { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] struct HOOK { public PT pt; public uint data, flags, time; public IntPtr extra; }
  [StructLayout(LayoutKind.Sequential)] struct MSG { public IntPtr h; public uint m; public IntPtr w, l; public uint t; public PT p; }
  [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct MI { public int size; public RC mon, work; public uint flags; }
  delegate IntPtr HookProc(int code, IntPtr w, IntPtr l);
  delegate bool MonProc(IntPtr mon, IntPtr dc, ref RC r, IntPtr data);
  [DllImport("user32")] static extern bool SetProcessDpiAwarenessContext(IntPtr c);
  [DllImport("user32")] static extern IntPtr SetWindowsHookExW(int id, HookProc p, IntPtr mod, uint tid);
  [DllImport("user32")] static extern bool UnhookWindowsHookEx(IntPtr h);
  [DllImport("user32")] static extern IntPtr CallNextHookEx(IntPtr h, int c, IntPtr w, IntPtr l);
  [DllImport("kernel32")] static extern IntPtr GetModuleHandleW(string n);
  [DllImport("user32")] static extern int GetMessageW(out MSG m, IntPtr h, uint a, uint b);
  [DllImport("user32")] static extern bool TranslateMessage(ref MSG m);
  [DllImport("user32")] static extern IntPtr DispatchMessageW(ref MSG m);
  [DllImport("user32")] static extern bool PostThreadMessageW(uint t, uint m, IntPtr w, IntPtr l);
  [DllImport("kernel32")] static extern uint GetCurrentThreadId();
  [DllImport("user32")] static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, MonProc p, IntPtr d);
  [DllImport("user32", CharSet = CharSet.Unicode)] static extern bool GetMonitorInfoW(IntPtr m, ref MI i);
  [DllImport("user32")] static extern IntPtr MonitorFromPoint(PT p, uint f);
  [DllImport("shcore")] static extern int GetDpiForMonitor(IntPtr m, int type, out uint x, out uint y);
  [DllImport("user32")] static extern bool GetCursorPos(out PT p);
  [DllImport("user32")] static extern IntPtr WindowFromPoint(PT p);
  [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32", CharSet = CharSet.Unicode)] static extern IntPtr CreateWindowExW(uint ex, string cls, string name, uint style, int x, int y, int w, int h, IntPtr parent, IntPtr menu, IntPtr inst, IntPtr p);
  [DllImport("user32")] static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int cy, uint f);
  [DllImport("user32")] static extern bool SetLayeredWindowAttributes(IntPtr h, uint key, byte alpha, uint f);
  [DllImport("user32")] static extern bool DestroyWindow(IntPtr h);

  const uint EX_NOREDIR = 0x00200000, EX_TOPMOST = 8, EX_TOOL = 0x80, EX_NOACT = 0x08000000, EX_TRANSPARENT = 0x20, EX_LAYERED = 0x80000;
  const uint WS_POPUP = 0x80000000, WS_VISIBLE = 0x10000000, SS_BLACKRECT = 4;
  static IntPtr hook, marker; static StreamWriter log; static bool swallow; static HookProc proc; static uint thread;
  static List<IntPtr> overlays = new();
  static HashSet<IntPtr> ours = new();
  static int moves, clicks;

  static string Describe(PT p) {
    var m = MonitorFromPoint(p, 2); var mi = new MI { size = Marshal.SizeOf<MI>() }; GetMonitorInfoW(m, ref mi);
    uint dx = 0, dy = 0; GetDpiForMonitor(m, 0, out dx, out dy);
    GetCursorPos(out var c); var w = WindowFromPoint(p); var s = new StringBuilder(128); GetClassNameW(w, s, 128);
    return $"hook=({p.X},{p.Y}) cursor=({c.X},{c.Y}) monitor=[{mi.mon.L},{mi.mon.T},{mi.mon.R},{mi.mon.B}] dpi={dx} ({dx * 100 / 96}%) under={(ours.Contains(w) ? "OUR OVERLAY" : s.ToString())}";
  }

  static IntPtr Hook(int code, IntPtr w, IntPtr l) {
    if (code >= 0) {
      var h = Marshal.PtrToStructure<HOOK>(l); int msg = (int)w;
      if (msg == 0x200) { moves++; SetWindowPos(marker, (IntPtr)(-1), h.pt.X - 8, h.pt.Y - 8, 16, 16, 0x10 | 0x40); }
      else if (msg == 0x201) { clicks++; log.WriteLine("LEFT DOWN " + Describe(h.pt) + (swallow ? " swallowed" : "")); log.Flush(); if (swallow) return (IntPtr)1; }
      else if (msg == 0x202 && swallow) return (IntPtr)1;
      else if (msg == 0x204) { log.WriteLine("RIGHT DOWN: stopping"); log.Flush(); PostThreadMessageW(thread, 0x12, IntPtr.Zero, IntPtr.Zero); return (IntPtr)1; }
    }
    return CallNextHookEx(hook, code, w, l);
  }

  public static void Run(string path, int seconds, bool eat) {
    SetProcessDpiAwarenessContext((IntPtr)(-4)); // per-monitor v2, like Muntin
    log = new StreamWriter(path, false); swallow = eat; thread = GetCurrentThreadId();
    EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, (IntPtr mon, IntPtr dc, ref RC r, IntPtr d) => {
      uint dx = 0, dy = 0; GetDpiForMonitor(mon, 0, out dx, out dy);
      var o = CreateWindowExW(EX_NOREDIR | EX_TOPMOST | EX_TOOL | EX_NOACT | EX_TRANSPARENT, "STATIC", "", WS_POPUP | WS_VISIBLE, r.L, r.T, r.R - r.L, r.B - r.T, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
      overlays.Add(o); ours.Add(o); log.WriteLine($"overlay {o} on [{r.L},{r.T},{r.R},{r.B}] dpi={dx} ({dx * 100 / 96}%)"); return true; }, IntPtr.Zero);
    marker = CreateWindowExW(EX_LAYERED | EX_TRANSPARENT | EX_TOPMOST | EX_TOOL | EX_NOACT, "STATIC", "", WS_POPUP | WS_VISIBLE | SS_BLACKRECT, 0, 0, 16, 16, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
    SetLayeredWindowAttributes(marker, 0, 200, 2); ours.Add(marker);
    proc = Hook; hook = SetWindowsHookExW(14, proc, GetModuleHandleW(null), 0);
    log.WriteLine(hook == IntPtr.Zero ? "HOOK FAILED" : $"hook installed, swallow={eat}, {seconds}s"); log.Flush();
    var timer = new System.Threading.Timer(_ => PostThreadMessageW(thread, 0x12, IntPtr.Zero, IntPtr.Zero), null, seconds * 1000, -1);
    while (GetMessageW(out var msg, IntPtr.Zero, 0, 0) > 0) { TranslateMessage(ref msg); DispatchMessageW(ref msg); }
    UnhookWindowsHookEx(hook); foreach (var o in overlays) DestroyWindow(o); DestroyWindow(marker);
    log.WriteLine($"done: {moves} moves, {clicks} left clicks"); log.Close(); timer.Dispose();
  }
}
'@
Write-Host "Move the mouse over both monitors: a small black square should sit under the pointer. Left-click a few spots (corners, middle, the seam between monitors). Right-click or wait $Seconds s to end."
[MouseProbe]::Run($Out, $Seconds, [bool]$Swallow)
Get-Content $Out
