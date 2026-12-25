// Plays the scenes of the Muntin movie on a real desktop: real windows, the real Muntin, synthetic mouse and keyboard.
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

static class Director
{
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; public int W => R - L; public int H => B - T; public override string ToString() => $"{L},{T} {W}x{H}"; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Explicit, Size = 40)] struct INPUT { [FieldOffset(0)] public int type; [FieldOffset(8)] public int dx; [FieldOffset(12)] public int dy; [FieldOffset(16)] public int data; [FieldOffset(20)] public uint mflags; [FieldOffset(8)] public ushort vk; [FieldOffset(10)] public ushort scan; [FieldOffset(12)] public uint kflags; }
    [DllImport("user32.dll")] static extern uint SendInput(uint n, INPUT[] i, int size);
    [DllImport("user32.dll")] static extern bool GetCursorPos(out POINT p);
    [DllImport("user32.dll")] static extern bool SetProcessDpiAwarenessContext(IntPtr v);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowW(string? c, string? t);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int hh, uint f);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] static extern IntPtr MonitorFromPoint(POINT p, uint f);
    [DllImport("user32.dll")] static extern int MapVirtualKeyW(int c, int t);
    [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h, int a, out RECT r, int s);
    [DllImport("winmm.dll")] static extern uint timeBeginPeriod(uint p);
    [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool SystemParametersInfoW(uint a, uint b, string c, uint d);

    public const int W = 1920, H = 1080;
    public static readonly List<object[]> Log = new(); // time, what, a, b
    static Recorder rec = null!;
    static readonly string Bin = Path.GetFullPath("apps");
    static readonly string Muntin = Environment.ExpandEnvironmentVariables(@"%LOCALAPPDATA%\Muntin\Muntin.exe");

    // ---- input
    static void Note(string what, object a, object b) { lock (Log) Log.Add(new[] { Math.Round(rec.Now, 4), what, a, b }); }
    static void Mouse(uint flags, int x = 0, int y = 0, int data = 0)
        => SendInput(1, new[] { new INPUT { type = 0, dx = x, dy = y, data = data, mflags = flags } }, 40);
    static void To(double x, double y)
    {
        Mouse(0x8001, (int)Math.Round((x + .5) * 65536 / W), (int)Math.Round((y + .5) * 65536 / H));
        Note("m", Math.Round(x, 1), Math.Round(y, 1));
    }
    static double cx = 960, cy = 540;
    // A hand's move: slow, fast, slow, on a slight arc
    static void Glide(double x, double y, int ms, double arc = 0.06)
    {
        double x0 = cx, y0 = cy, nx = -(y - y0) * arc, ny = (x - x0) * arc; var s = Stopwatch.StartNew();
        for (;;)
        {
            var t = Math.Min(1, s.Elapsed.TotalMilliseconds / ms);
            var e = t * t * t * (t * (6 * t - 15) + 10); var b = 4 * e * (1 - e);
            cx = x0 + (x - x0) * e + nx * b; cy = y0 + (y - y0) * e + ny * b; To(cx, cy);
            if (t >= 1) break; Thread.Sleep(4);
        }
    }
    static void Down() { Mouse(0x0002); Note("down", 0, 0); }
    static void Up() { Mouse(0x0004); Note("up", 0, 0); }
    static void Click() { Down(); Wait(70); Up(); }
    static void Wheel(int notches, int ms = 70) { for (int i = 0; i < Math.Abs(notches); i++) { Mouse(0x0800, 0, 0, notches > 0 ? 120 : -120); Note("wheel", Math.Sign(notches), 0); Wait(ms); } }
    static void Key(int vk, bool down)
    {
        uint f = (down ? 0u : 2u) | (vk is 0x25 or 0x26 or 0x27 or 0x28 or 0x5B or 0x2E ? 1u : 0u);
        SendInput(1, new[] { new INPUT { type = 1, vk = (ushort)vk, scan = (ushort)MapVirtualKeyW(vk, 0), kflags = f } }, 40); Note(down ? "keydown" : "keyup", vk, 0);
    }
    static void Chord(params int[] keys) { foreach (var k in keys) { Key(k, true); Wait(35); } Wait(40); foreach (var k in keys.Reverse()) { Key(k, false); Wait(20); } }
    static void Wait(int ms) => Thread.Sleep(ms);
    const int Shift = 0x10, Ctrl = 0x11, Alt = 0x12, Win = 0x5B, Left = 0x25, UpKey = 0x26, Right = 0x27, DownKey = 0x28;

    // ---- windows
    static readonly Dictionary<string, string> Titles = new() { ["Editor"] = "player.ts - Editor", ["Terminal"] = "Terminal", ["Charts"] = "Charts", ["Canvas"] = "Dunes.canvas", ["Notes"] = "Notes", ["Music"] = "Music" };
    static IntPtr Hwnd(string app)
    {
        for (int i = 0; i < 100; i++) { var h = FindWindowW(null, Titles.GetValueOrDefault(app, app)); if (h != 0) return h; Wait(100); }
        throw new Exception("No window " + app);
    }
    static RECT Rect(string app) { DwmGetWindowAttribute(Hwnd(app), 9, out var r, 16); return r; }
    static void Open(string app, int x, int y, int w, int h)
    {
        Process.Start(new ProcessStartInfo(Path.Combine(Bin, app + ".exe"), $"{x} {y} {w} {h}") { WorkingDirectory = Bin, UseShellExecute = false });
        Hwnd(app); Wait(500);
    }
    static void Put(string app, int x, int y, int w, int h) => SetWindowPos(Hwnd(app), 0, x, y, w, h, 0x14);
    static void Focus(string app)
    {
        var h = Hwnd(app);
        for (int i = 0; i < 10 && GetForegroundWindow() != h; i++) { Key(0x87, true); Key(0x87, false); SetForegroundWindow(h); Wait(60); } // F24: input lifts the foreground lock
    }
    static void Where(string note) { Console.WriteLine($"  {note}: " + string.Join("  ", Titles.Keys.Where(k => FindWindowW(null, Titles[k]) != 0).Select(k => $"{k} {Rect(k)}"))); }
    static void Tell(params string[] args) { var p = Process.Start(new ProcessStartInfo(Muntin) { ArgumentList = { }, UseShellExecute = false, Arguments = string.Join(' ', args.Select(a => a.Contains(' ') ? $"\"{a}\"" : a)) })!; p.WaitForExit(15000); Console.WriteLine($"  Muntin {string.Join(' ', args)} -> {p.ExitCode}"); }
    // Takes a window by its title bar and drops it at a point
    static void Drag(string app, double x, double y, bool shift, int ms = 850, double grab = 0.35)
    {
        var r = Rect(app); Glide(r.L + r.W * grab, r.T + 16, 420);
        if (shift) { Key(Shift, true); Wait(60); }
        Down(); Wait(70); Glide(x, y, ms); Wait(380); Up(); Wait(60);
        if (shift) Key(Shift, false);
    }

    static void Clip(string name, Action play, int before = 350, int after = 700)
    {
        Console.WriteLine("== " + name);
        rec.Start();
        GetCursorPos(out var p); Note("m", p.X, p.Y);
        try { Wait(before); play(); Wait(after); } catch (Exception e) { Console.WriteLine("!! " + e); }
        rec.Save(name, 64);
        Where("after");
    }

    static void Main(string[] args)
    {
        SetProcessDpiAwarenessContext(-4); timeBeginPeriod(1);
        Directory.CreateDirectory("out");
        rec = new Recorder(MonitorFromPoint(default, 1));
        var only = args.Length > 0 ? args : new[] { "all" };
        bool Want(string s) => only.Contains("all") || only.Contains(s);
        Scenes.Run(Want);
        rec.Dispose();
    }

    static class Scenes
    {
        public static void Run(Func<string, bool> want)
        {
            To(cx = 1500, cy = 800);
            Open("Charts", 1010, 70, 780, 560); Open("Terminal", 860, 520, 760, 440); Open("Canvas", 560, 90, 820, 600); Open("Editor", 130, 250, 900, 640);
            Wait(2500); Where("start");
            Clip("dock", () =>
            {
                Drag("Editor", 14, 470, true);
                Wait(350); Drag("Canvas", 1905, 430, true);
                Wait(350); Drag("Charts", 1440, 985, true, 800);
                Wait(350); Drag("Terminal", 480, 985, true, 800);
            });
            Clip("resize", () =>
            {
                var e = Rect("Editor"); Glide(e.R + 5, 420, 500); Wait(150); Down(); Wait(100); Glide(1240, 440, 900, 0); Glide(1090, 440, 700, 0); Wait(120); Up(); Wait(500);
                var c = Rect("Canvas"); Glide((c.L + c.R) / 2.0, c.B + 5, 500); Wait(120); Down(); Wait(100); Glide((c.L + c.R) / 2.0, 680, 800, 0); Wait(120); Up();
            });
        }
    }
}
