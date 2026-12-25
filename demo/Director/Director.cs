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
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool SystemParametersInfoW(uint a, uint b, string? c, uint d);

    public const int W = 1920, H = 1080;
    public static readonly List<object[]> Log = new(); // time, what, a, b
    static Recorder rec = null!;
    static readonly string Bin = Path.GetFullPath("apps");
    public static readonly string Muntin = Environment.ExpandEnvironmentVariables(@"%LOCALAPPDATA%\Muntin\Muntin.exe");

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
    delegate bool EnumProc(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr p);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [StructLayout(LayoutKind.Sequential)] struct NID { public int cb; public IntPtr h; public uint id; public Guid g; }
    [DllImport("shell32.dll")] static extern int Shell_NotifyIconGetRect(ref NID id, out RECT r);
    static List<(IntPtr h, RECT r)> OfClass(string cls)
    {
        var l = new List<(IntPtr, RECT)>();
        EnumWindows((h, _) => { var b = new StringBuilder(128); GetClassNameW(h, b, 128); if (b.ToString() == cls && IsWindowVisible(h)) { GetWindowRect(h, out var r); l.Add((h, r)); } return true; }, 0);
        return l;
    }
    static void Set(string key, object value)
    {
        var f = Environment.ExpandEnvironmentVariables(@"%LOCALAPPDATA%\Muntin\settings.json");
        var o = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(f))!;
        o["properties"]![key] = new System.Text.Json.Nodes.JsonObject { ["value"] = System.Text.Json.JsonSerializer.SerializeToNode(value) };
        File.WriteAllText(f, o.ToJsonString());
    }
    static void Shot(string name) { Clip("still-" + name, () => { }, 0, 60); }
    static RECT TrayIcon()
    {
        var n = new NID { h = FindWindowW("MuntinTray", null), id = 1 }; n.cb = Marshal.SizeOf<NID>();
        for (uint id = 0; id < 5; id++) { n.id = id; if (Shell_NotifyIconGetRect(ref n, out var r) == 0) { Console.WriteLine($"  tray icon {id}: {r}"); return r; } }
        throw new Exception("no tray icon");
    }
    static readonly Dictionary<string, string> Titles = new() { ["Editor"] = "player.ts - Editor", ["Terminal"] = "Terminal", ["Charts"] = "Charts", ["Canvas"] = "Dunes.canvas", ["Notes"] = "Notes", ["Music"] = "Music" };
    static IntPtr Hwnd(string app)
    {
        for (int i = 0; i < 400; i++) { var h = FindWindowW(null, Titles.GetValueOrDefault(app, app)); if (h != 0) return h; Wait(100); }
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
        Down(); Wait(70); Glide(x, y, ms); Wait(520); Up(); Wait(60);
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
        static bool only(string s, Func<string, bool> want) => want(s) && !want("pages") && !want("stage") && !want("scenes") && !want("settings");
        public static void Run(Func<string, bool> want)
        {
            To(cx = 1500, cy = 800);
            for (int i = 0; i < 3; i++) { Key(0x1B, true); Key(0x1B, false); Wait(300); } // The Start menu may be open
            Process.Start(new ProcessStartInfo(Path.Combine(Bin, "Backdrop.exe")) { WorkingDirectory = Bin, UseShellExecute = false }); Wait(2500);
            Open("Charts", 1060, 200, 760, 580); Open("Terminal", 1000, 330, 760, 460);
            ShowDesktopOf("Charts", "Terminal");
            Open("Canvas", 960, 110, 800, 620); Open("Editor", 180, 230, 900, 660);
            SystemParametersInfoW(0x0083, 0, null, 0); // Windows' own snapping off: its preview and Snap Assist would cover Muntin's
            Wait(1500); Drag("Editor", 640, 262, true, 600); Wait(1200); // Muntin loads its drawing on the first drag
            Put("Editor", 180, 230, 900, 660); Wait(800); Glide(1500, 800, 200); Where("start");
            if (want("dock")) Clip("dock", Dock); else Quick();
            if (want("resize")) Clip("resize", Resize);
            if (want("keys")) { Wait(1500); Bring("Editor"); Glide(980, 640, 300); Wait(800); Where("before keys"); Clip("keys", Keys); }
            if (only("dock", want)) return;
            Tell("save", "Studio"); if (want("scenes")) { Tell("save", "Code"); Tell("delete", "Studio"); } Wait(400);
            Open("Notes", 300, 200, 620, 560); Open("Music", 700, 260, 520, 640); Wait(600);
            if (want("pages")) { ShowDesktopOf("Notes", "Music"); Clip("pages", Pages); }
            if (want("stage")) { Bring("Notes"); Bring("Music"); Bring("Charts"); Bring("Editor"); Bring("Canvas"); Clip("stage", Stage, 500); Set("fancyzones_arrangeMode", 0); Wait(2500); Where("dock again"); }
            if (want("scenes")) { PrepareScenes(); Clip("scenes", LoadScenes); }
            if (want("settings")) SettingsWindow();
        }

        static void Bring(string app) { PostMessageW(Hwnd(app), 0x112, 0xF120, 0); Wait(300); Focus(app); Wait(250); }
        static void ShowDesktopOf(params string[] minimized) { foreach (var a in minimized) { PostMessageW(Hwnd(a), 0x112, 0xF020, 0); } Wait(900); }

        static void Dock()
        {
            Drag("Editor", 36, 470, true);
            Wait(350); Drag("Canvas", 1884, 430, true, grab: .5);
            Wait(300); Bring("Charts"); Drag("Charts", 1440, 940, true, 800);
            Wait(300); Bring("Terminal"); Drag("Terminal", 480, 940, true, 800);
        }
        static void Sure(string app, double x, double y, Func<Director.RECT, bool> there)
        {
            for (int i = 0; i < 4 && !there(Rect(app)); i++) { Bring(app); Drag(app, x, y, true, 350, .5); Wait(500); }
        }
        static void Quick()
        {
            Sure("Editor", 36, 470, r => r.L == 10 && r.W < 1000); Sure("Canvas", 1884, 430, r => r.L == 965);
            Sure("Charts", 1440, 940, r => r.T == 521); Sure("Terminal", 480, 940, r => r.T == 521); Wait(700); Where("docked");
        }

        // Slow on purpose, played at double speed: windows drawn without a graphics card follow a slow hand better
        static void Resize()
        {
            var e = Rect("Editor"); Glide(e.R + 5, 420, 700); Wait(200); Down(); Wait(200); Glide(1250, 440, 2600, 0); Glide(1090, 440, 2000, 0); Wait(500); Up(); Wait(900);
            var c = Rect("Canvas"); Glide((c.L + c.R) / 2.0, c.B + 5, 900); Wait(200); Down(); Wait(200); Glide((c.L + c.R) / 2.0, 690, 2200, 0); Wait(500); Up(); Wait(600);
        }

        static void Keys()
        {
            var e = Rect("Editor");
            var b = OfClass("Muntin_DockCaptionButtons"); foreach (var x in b) Console.WriteLine("  buttons " + x.r);
            var mine = b.Where(x => x.r.L >= e.L && x.r.R <= e.R && x.r.T < e.T + 60).Select(x => x.r).First();
            Glide(mine.R - mine.W * .25, (mine.T + mine.B) / 2.0, 700); Wait(300); Click(); Wait(1300); Glide(cx + 60, cy + 330, 500); Wait(200);
            Chord(Win, Shift, DownKey); Wait(1100); Chord(Win, Shift, Left); Wait(1200);
            Chord(Win, 0x4A); Wait(1300);
            Chord(Win, Ctrl, 0x5A); Wait(650); Chord(Win, Ctrl, 0x5A); Wait(650); Chord(Win, Ctrl, 0x5A); Wait(650); Chord(Win, Ctrl, 0x5A); Wait(300);
        }

        // Where the overview draws a point of a page while it is open and scrolled by `offset` pages
        static (double x, double y) InOverview(double x, double y, int page, double offset) => (960 + (x - 960) * .5, 540 + .5 * (y + page * H - 540 - offset * H) + .1 * H * (page - offset));

        static void Pages()
        {
            Glide(1100, 560, 300);
            Key(Shift, true); Wait(40); Key(Win, true); Wait(60); Wheel(-3, 110); Wait(1100);
            var c = Rect("Canvas"); Console.WriteLine("  canvas parked at " + c);
            foreach (var x in OfClass("MuntinDesktopScrollChip")) Console.WriteLine("  chip " + x.r);
            var from = InOverview(1500, 330, 0, .5); var to = InOverview(960, 560, 1, .5);
            Glide(from.x, from.y, 500); Wait(120); Down(); Wait(90); Glide(to.x, to.y, 800); Wait(300); Up(); Wait(150);
            Key(Win, false); Key(Shift, false); Wait(1700);
            Key(Shift, true); Wait(40); Key(Win, true); Wait(60); Wheel(3, 110); Wait(1000); Wheel(3, 90); Key(Win, false); Key(Shift, false); Wait(900);
        }

        static void Stage()
        {
            Set("fancyzones_arrangeMode", 1); Wait(3000);
            Where("stage");
            Glide(1770, 420, 650); Wait(200); Click(); Wait(1300);
            Glide(1770, 760, 500); Wait(200); Click(); Wait(1300);
            Chord(Win, Right); Wait(900); Chord(Win, Right); Wait(1000);
            Chord(Win, Shift, 0x4C); Wait(1400); Chord(Win, Shift, 0x4C); Wait(1500);
        }

        static void PrepareScenes()
        {
            foreach (var a in new[] { "Editor", "Terminal", "Charts", "Canvas" }) { PostMessageW(Hwnd(a), 0x112, 0xF020, 0); Wait(250); }
            Bring("Canvas"); Drag("Canvas", 36, 500, true, 400); Wait(500); Bring("Notes"); Drag("Notes", 1884, 430, true, 400, .7); Wait(500); Bring("Music"); Drag("Music", 1440, 940, true, 400, .6); Wait(800);
            var c = Rect("Canvas"); Glide(c.R + 5, 420, 300); Down(); Wait(100); Glide(1260, 440, 400, 0); Wait(120); Up(); Wait(900);
            Tell("save", "Paint"); Wait(500); Where("paint"); Tell("load", "Code"); Wait(3000); Where("code"); Glide(1250, 600, 300);
        }

        static void LoadScenes()
        {
            var r = TrayIcon(); Glide((r.L + r.R) / 2.0, (r.T + r.B) / 2.0, 700); Wait(150); Click(); Wait(700);
            var menu = OfClass("#32768").FirstOrDefault(); Console.WriteLine("  menu " + menu.r);
            // "Load scene..." is reached by its place: rows are even, separators are not
            Glide(menu.r.L + 90, menu.r.T + menu.r.H * .535, 450); Wait(300); Click(); Wait(1200);
            foreach (var x in OfClass("MuntinLayoutPicker")) { Console.WriteLine("  picker " + x.r); Glide(x.r.L + x.r.W * .27, x.r.T + x.r.H * .55, 600); Wait(350); Click(); }
            Wait(2600);
            Tell("load", "Code"); Wait(2200);
        }

        static void SettingsWindow()
        {
            var exe = Environment.ExpandEnvironmentVariables(@"%LOCALAPPDATA%\Muntin\Settings\Muntin.Settings.exe");
            Process.Start(new ProcessStartInfo(exe, $"--muntin \"{Muntin}\"") { UseShellExecute = false }); try { Hwnd("Muntin Settings"); } catch { foreach (var q in Process.GetProcesses().Where(q => q.MainWindowTitle != "" || q.ProcessName.Contains("Muntin"))) Console.WriteLine($"  {q.ProcessName}: {q.MainWindowTitle}"); Shot("settings"); return; } Wait(5000);
            GetWindowRect(Hwnd("Muntin Settings"), out var r); Console.WriteLine("  settings " + r);
            Clip("settings", () =>
            {
                for (int i = 0; i < 9; i++) { Glide(r.L + 100, r.T + 82 + i * 40, 260); Wait(80); Click(); Wait(750); }
            });
        }
    }
}
