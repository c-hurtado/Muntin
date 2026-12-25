// Demo windows for the Muntin movie: made-up content, nothing personal. The exe's own name picks what it shows
// (Editor.exe, Terminal.exe, Charts.exe, Canvas.exe, Notes.exe, Music.exe), so each is an app of its own to Muntin.
using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

static class Program
{
    [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(IntPtr h, int a, ref int v, int s);

    static int Bgr(string hex) { var c = (Color)ColorConverter.ConvertFromString(hex); return c.R | c.G << 8 | c.B << 16; }

    [STAThread]
    static void Main(string[] args)
    {
        var name = Path.GetFileNameWithoutExtension(Environment.ProcessPath)!;
        if (name == "DemoApp") name = args[0];
        if (name == "Backdrop") { Backdrop(); return; }
        var (back, text, accent, title) = name switch
        {
            "Editor" => ("#1B1830", "#CFC9F0", "#D946EF", "player.ts - Editor"),
            "Terminal" => ("#0D1420", "#B8C7DB", "#34D399", "Terminal"),
            "Charts" => ("#0F2233", "#BFE4FA", "#38BDF8", "Charts"),
            "Canvas" => ("#2A1A22", "#F6D6C2", "#FB923C", "Dunes.canvas"),
            "Notes" => ("#FBF3E2", "#5B4A2E", "#F59E0B", "Notes"),
            _ => ("#2B1236", "#F3CFF0", "#E11D8F", "Music"),
        };
        var app = new Application();
        var root = (FrameworkElement)XamlReader.Parse(File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "views", name + ".xaml")));
        double Arg(int i, double d) => args.Length > i && double.TryParse(args[i], out var v) ? v : d;
        var w = new Window
        {
            Title = title, Content = root, Background = (Brush)new BrushConverter().ConvertFromString(back)!,
            Width = Arg(2, 900), Height = Arg(3, 600), MinWidth = 200, MinHeight = 120,
            WindowStartupLocation = WindowStartupLocation.Manual, Left = Arg(0, 200), Top = Arg(1, 120),
            FontFamily = new FontFamily("Segoe UI Variable Text, Segoe UI"), UseLayoutRounding = true, Icon = MakeIcon(accent),
        };
        TextOptions.SetTextFormattingMode(w, TextFormattingMode.Ideal);
        w.SourceInitialized += (_, _) =>
        {
            var h = new WindowInteropHelper(w).Handle;
            int dark = name == "Notes" ? 0 : 1, caption = Bgr(back), t = Bgr(text);
            DwmSetWindowAttribute(h, 20, ref dark, 4);
            DwmSetWindowAttribute(h, 35, ref caption, 4);
            DwmSetWindowAttribute(h, 36, ref t, 4);
        };
        // Side panes go when there is no room for them, like in a real app
        w.SizeChanged += (_, e) =>
        {
            if (root.FindName("Side") is FrameworkElement side) side.Visibility = e.NewSize.Width < 620 ? Visibility.Collapsed : Visibility.Visible;
            if (root.FindName("Tall") is FrameworkElement tall) tall.Visibility = e.NewSize.Height < 460 ? Visibility.Collapsed : Visibility.Visible;
        };
        if (root.FindName("Log") is StackPanel log) Feed(log);
        app.Run(w);
    }

    [DllImport("user32.dll")] static extern int GetWindowLongW(IntPtr h, int i);
    [DllImport("user32.dll")] static extern int SetWindowLongW(IntPtr h, int i, int v);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int hh, uint f);

    // The same wallpaper once more, right above the desktop: the runner's Windows writes "Test Mode" and its build number there
    static void Backdrop()
    {
        var image = new Image { Source = new BitmapImage(new Uri(Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "wallpaper.png")))), Width = 1920, Height = 1080, Stretch = Stretch.Fill, HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top };
        var w = new Window { WindowStyle = WindowStyle.None, ResizeMode = ResizeMode.NoResize, ShowInTaskbar = false, ShowActivated = false, Title = "", Left = 0, Top = 0, Width = 1920, Height = 1032, WindowStartupLocation = WindowStartupLocation.Manual, Content = image, Background = Brushes.Black };
        w.SourceInitialized += (_, _) =>
        {
            var h = new WindowInteropHelper(w).Handle;
            SetWindowLongW(h, -20, GetWindowLongW(h, -20) | 0x08000080); // Tool window, never active
            HwndSource.FromHwnd(h).AddHook((IntPtr x, int m, IntPtr wp, IntPtr lp, ref bool handled) =>
            {
                if (m == 0x46) Marshal.WriteIntPtr(lp, IntPtr.Size, new IntPtr(1)); // WM_WINDOWPOSCHANGING: always at the bottom
                return 0;
            });
            SetWindowPos(h, new IntPtr(1), 0, 0, 0, 0, 0x13);
        };
        // Windows restored without the focus come back at the very bottom: this one goes below them again
        var timer = new DispatcherTimer(DispatcherPriority.Send) { Interval = TimeSpan.FromMilliseconds(15) };
        timer.Tick += (_, _) => { var h = new WindowInteropHelper(w).Handle; if (GetWindow(h, 2) is var below && below != 0 && IsWindowVisible(below) && GetWindowTextLengthW(below) > 0 && FindWindowW("Progman", null) != below) SetWindowPos(h, new IntPtr(1), 0, 0, 0, 0, 0x13); };
        timer.Start();
        new Application().Run(w);
    }
    [DllImport("user32.dll")] static extern IntPtr GetWindow(IntPtr h, uint c);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] static extern int GetWindowTextLengthW(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowW(string? c, string? t);

    static BitmapSource MakeIcon(string accent)
    {
        var v = new DrawingVisual();
        using (var d = v.RenderOpen()) d.DrawRoundedRectangle((Brush)new BrushConverter().ConvertFromString(accent)!, null, new Rect(3, 3, 26, 26), 8, 8);
        var b = new RenderTargetBitmap(32, 32, 96, 96, PixelFormats.Pbgra32); b.Render(v); b.Freeze(); return b;
    }

    static void Feed(StackPanel log)
    {
        string[] steps = { "compile  core", "compile  layout", "compile  renderer", "compile  audio", "bundle   assets", "test     142 passed", "watch    waiting for changes", "change   src/player.ts" };
        int n = 0;
        void Add()
        {
            var s = steps[n % steps.Length];
            var line = new TextBlock { Margin = new Thickness(0, 0, 0, 5) };
            line.Inlines.Add(new System.Windows.Documents.Run(s.StartsWith("test") ? "✓ " : "› ") { Foreground = new SolidColorBrush(Color.FromRgb(0x34, 0xD3, 0x99)) });
            line.Inlines.Add(new System.Windows.Documents.Run(s[..9]) { Foreground = new SolidColorBrush(Color.FromRgb(0x7D, 0xD3, 0xFC)) });
            line.Inlines.Add(new System.Windows.Documents.Run(s[9..]));
            line.Inlines.Add(new System.Windows.Documents.Run($"   {(n * 37) % 190 + 12} ms") { Foreground = new SolidColorBrush(Color.FromRgb(0x5B, 0x6B, 0x84)) });
            log.Children.Add(line);
            if (log.Children.Count > 60) log.Children.RemoveAt(0);
            n++;
        }
        for (int i = 0; i < 26; i++) Add();
        var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(900) };
        timer.Tick += (_, _) => Add();
        timer.Start();
    }
}
