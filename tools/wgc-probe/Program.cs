// Does Windows.Graphics.Capture give a crisp frame of a window that waits off-screen, after it was resized there?
// Spawns Notepad, moves it on-screen (baseline), parks it small off-screen (what the Stage sprite shows today), then resizes it
// to the target size while still off-screen and captures. PNGs go to the output folder (arg 1, default .\out).
using System.Diagnostics;
using System.Runtime.InteropServices;
using Windows.Graphics.Capture;
using Windows.Graphics.DirectX;
using Windows.Graphics.DirectX.Direct3D11;
using Windows.Graphics.Imaging;
using Windows.Storage.Streams;

static class Native
{
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc proc, IntPtr param);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr hwnd, System.Text.StringBuilder text, int max);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr w, IntPtr l);
    public delegate bool EnumProc(IntPtr hwnd, IntPtr param);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }

    [DllImport("d3d11.dll")] public static extern int D3D11CreateDevice(IntPtr adapter, int driverType, IntPtr software, uint flags, IntPtr levels, uint count, uint sdk, out IntPtr device, out int level, out IntPtr context);
    [DllImport("d3d11.dll")] public static extern int CreateDirect3D11DeviceFromDXGIDevice(IntPtr dxgiDevice, out IntPtr graphicsDevice);
    [DllImport("combase.dll")] public static extern int RoGetActivationFactory(IntPtr classId, ref Guid iid, out IntPtr factory);
    [DllImport("combase.dll", CharSet = CharSet.Unicode)] public static extern int WindowsCreateString(string source, int length, out IntPtr hstring);
    [DllImport("combase.dll")] public static extern int WindowsDeleteString(IntPtr hstring);
}

[ComImport, Guid("3628E81B-3CAC-4C60-B7F4-23CE0E0C3356"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IGraphicsCaptureItemInterop
{
    IntPtr CreateForWindow(IntPtr window, in Guid iid);
    IntPtr CreateForMonitor(IntPtr monitor, in Guid iid);
}

static class Program
{
    const uint NoActivate = 0x0010, NoZ = 0x0004;

    // Only ever a window this probe opened: found by the title of its own test page, never by app class (that grabbed a real Notepad once)
    static IntPtr FindProbeWindow()
    {
        IntPtr found = IntPtr.Zero;
        Native.EnumWindows((hwnd, _) =>
        {
            var title = new System.Text.StringBuilder(256);
            Native.GetWindowText(hwnd, title, 256);
            if (title.ToString().StartsWith("wgc-probe-page") && Native.IsWindowVisible(hwnd)) { found = hwnd; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    static IDirect3DDevice MakeDevice()
    {
        Marshal.ThrowExceptionForHR(Native.D3D11CreateDevice(IntPtr.Zero, 1, IntPtr.Zero, 0x20 /* BGRA */, IntPtr.Zero, 0, 7, out var device, out _, out _));
        var dxgi = Marshal.QueryInterface(device, new Guid("54EC77FA-1377-44E6-8C32-88FD5F44C84C"), out var dxgiPtr);
        Marshal.ThrowExceptionForHR(dxgi);
        Marshal.ThrowExceptionForHR(Native.CreateDirect3D11DeviceFromDXGIDevice(dxgiPtr, out var graphics));
        return WinRT.MarshalInterface<IDirect3DDevice>.FromAbi(graphics);
    }

    static GraphicsCaptureItem ItemFor(IntPtr hwnd)
    {
        var iid = new Guid("3628E81B-3CAC-4C60-B7F4-23CE0E0C3356");
        Native.WindowsCreateString("Windows.Graphics.Capture.GraphicsCaptureItem", 44, out var classId);
        Marshal.ThrowExceptionForHR(Native.RoGetActivationFactory(classId, ref iid, out var factory));
        Native.WindowsDeleteString(classId);
        var interop = (IGraphicsCaptureItemInterop)Marshal.GetObjectForIUnknown(factory);
        var itemIid = new Guid("79C3F95B-31F7-4EC2-A464-632EF5D30760"); // IGraphicsCaptureItem
        return WinRT.MarshalInspectable<GraphicsCaptureItem>.FromAbi(interop.CreateForWindow(hwnd, itemIid));
    }

    static async Task<(int w, int h, double ms, bool border)> Capture(IntPtr hwnd, IDirect3DDevice device, string file)
    {
        var item = ItemFor(hwnd);
        using var pool = Direct3D11CaptureFramePool.CreateFreeThreaded(device, DirectXPixelFormat.B8G8R8A8UIntNormalized, 1, item.Size);
        var arrived = new TaskCompletionSource<Direct3D11CaptureFrame>();
        pool.FrameArrived += (p, _) => { var f = p.TryGetNextFrame(); if (f != null) arrived.TrySetResult(f); };
        using var session = pool.CreateCaptureSession(item);
        bool borderOff = false;
        try { session.IsBorderRequired = false; borderOff = true; } catch { }
        try { session.IsCursorCaptureEnabled = false; } catch { }
        var clock = Stopwatch.StartNew();
        session.StartCapture();
        var done = await Task.WhenAny(arrived.Task, Task.Delay(3000));
        if (done != arrived.Task) return (0, 0, clock.Elapsed.TotalMilliseconds, borderOff);
        using var frame = arrived.Task.Result;
        var ms = clock.Elapsed.TotalMilliseconds;
        using var bitmap = await SoftwareBitmap.CreateCopyFromSurfaceAsync(frame.Surface);
        using var stream = new InMemoryRandomAccessStream();
        var encoder = await BitmapEncoder.CreateAsync(BitmapEncoder.PngEncoderId, stream);
        encoder.SetSoftwareBitmap(SoftwareBitmap.Convert(bitmap, BitmapPixelFormat.Bgra8, BitmapAlphaMode.Premultiplied));
        await encoder.FlushAsync();
        var bytes = new byte[stream.Size];
        await stream.AsStream().ReadExactlyAsync(bytes);
        File.WriteAllBytes(file, bytes);
        return (bitmap.PixelWidth, bitmap.PixelHeight, ms, borderOff);
    }

    static async Task Main(string[] args)
    {
        Native.SetProcessDpiAwarenessContext(new IntPtr(-4));
        var outDir = args.Length > 0 ? args[0] : "out";
        Directory.CreateDirectory(outDir);
        var device = MakeDevice();

        // The page prints its own size and redraws it on every resize, so a frame proves at which size the app last painted
        var page = Path.GetFullPath(Path.Combine(outDir, "page.html"));
        File.WriteAllText(page, "<title>wgc-probe-page</title><body style='font:40px Segoe UI;background:#fff;color:#000'><div id=s></div><p>"
            + string.Concat(Enumerable.Repeat("The quick brown fox jumps over the lazy dog. ", 60))
            + "</p><script>function f(){s.textContent='inner '+innerWidth+' x '+innerHeight}onresize=f;f()</script>");
        var profile = Path.GetFullPath(Path.Combine(outDir, "edge-profile"));
        Process.Start(new ProcessStartInfo("msedge.exe", $"--user-data-dir=\"{profile}\" --no-first-run --inprivate --disable-sync --app=\"{new Uri(page)}\"") { UseShellExecute = true });
        IntPtr hwnd = IntPtr.Zero;
        for (int i = 0; i < 100 && hwnd == IntPtr.Zero; i++) { await Task.Delay(100); hwnd = FindProbeWindow(); }
        if (hwnd == IntPtr.Zero) { Console.WriteLine("No probe window"); return; }
        await Task.Delay(1500);
        Console.WriteLine($"Probe window 0x{hwnd:x}");

        int right = Native.GetSystemMetrics(78) + Native.GetSystemMetrics(76); // SM_CXVIRTUALSCREEN + SM_XVIRTUALSCREEN
        var steps = new (string name, int x, int y, int w, int h)[]
        {
            ("1-onscreen-target", 100, 100, 900, 600),   // baseline: what a crisp frame looks like
            ("2-park-small", right + 40, 100, 300, 200),  // fully off-screen at the dropped size
            ("3-park-resized", right + 40, 100, 900, 600), // resized while still off-screen
            ("4-sliver-resized", right - 30, 100, 900, 600), // 30 px visible at the right edge of the screen
            ("5-1px-resized", right - 1, 100, 700, 500), // a new size again, with 1 px visible: what Muntin's parked windows show
            ("6-1px-resized-again", right - 1, 100, 1100, 700),
            ("7-offscreen-again", right + 40, 100, 800, 550),
        };
        foreach (var (name, x, y, w, h) in steps)
        {
            Native.SetWindowPos(hwnd, IntPtr.Zero, x, y, w, h, NoActivate | NoZ);
            await Task.Delay(400);
            Native.GetWindowRect(hwnd, out var rect);
            var result = await Capture(hwnd, device, Path.Combine(outDir, name + ".png"));
            Console.WriteLine($"{name,-18} window {rect.R - rect.L}x{rect.B - rect.T} at ({rect.L},{rect.T})  frame {result.w}x{result.h}  first frame {result.ms:F0} ms  border-off {result.border}");
        }

        Native.PostMessage(hwnd, 0x0010 /* WM_CLOSE */, IntPtr.Zero, IntPtr.Zero);
        Console.WriteLine("Done.");
    }
}
