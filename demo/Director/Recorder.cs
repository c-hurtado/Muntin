// Records the primary monitor with Windows.Graphics.Capture. Frames wait in memory with their time stamps and are encoded after
// the clip, so the encoder takes no time from the animations being recorded. The cursor is logged, not captured: it is drawn later.
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text.Json;
using Windows.Graphics.Capture;
using Windows.Graphics.DirectX;
using Windows.Graphics.DirectX.Direct3D11;

[ComImport, Guid("3628E81B-3CAC-4C60-B7F4-23CE0E0C3356"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IGraphicsCaptureItemInterop { IntPtr CreateForWindow(IntPtr window, in Guid iid); IntPtr CreateForMonitor(IntPtr monitor, in Guid iid); }

[ComImport, Guid("A9B3D012-3DF2-4EE3-B8D1-8695F457D3C1"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IDirect3DDxgiInterfaceAccess { IntPtr GetInterface(in Guid iid); }

unsafe class Recorder : IDisposable
{
    [DllImport("d3d11.dll")] static extern int D3D11CreateDevice(IntPtr adapter, int type, IntPtr sw, uint flags, IntPtr levels, uint n, uint sdk, out IntPtr device, out int level, out IntPtr context);
    [DllImport("d3d11.dll")] static extern int CreateDirect3D11DeviceFromDXGIDevice(IntPtr dxgi, out IntPtr graphics);
    [DllImport("combase.dll")] static extern int RoGetActivationFactory(IntPtr id, ref Guid iid, out IntPtr factory);
    [DllImport("combase.dll", CharSet = CharSet.Unicode)] static extern int WindowsCreateString(string s, int n, out IntPtr h);

    [StructLayout(LayoutKind.Sequential)] struct TexDesc { public uint W, H, Mips, Array, Format, Samples, Quality, Usage, Bind, Cpu, Misc; }
    [StructLayout(LayoutKind.Sequential)] struct Mapped { public byte* Data; public uint Row, Depth; }

    readonly IntPtr device, context; readonly IDirect3DDevice winrt; readonly GraphicsCaptureItem item;
    readonly int w, h; IntPtr staging;
    readonly List<(IntPtr data, double t)> frames = new();
    readonly Stack<IntPtr> free = new();
    readonly object gate = new();
    GraphicsCaptureSession? session; Direct3D11CaptureFramePool? pool; bool on; long start;
    static readonly double Freq = Stopwatch.Frequency;

    public Recorder(IntPtr monitor)
    {
        int hr = D3D11CreateDevice(0, 1, 0, 0x20, 0, 0, 7, out device, out _, out context);
        Console.WriteLine($"D3D hardware: 0x{hr:x}");
        if (hr < 0) Marshal.ThrowExceptionForHR(D3D11CreateDevice(0, 5, 0, 0x20, 0, 0, 7, out device, out _, out context));
        var dx = new Guid("54EC77FA-1377-44E6-8C32-88FD5F44C84C");
        Marshal.ThrowExceptionForHR(Marshal.QueryInterface(device, in dx, out var dxgi));
        Marshal.ThrowExceptionForHR(CreateDirect3D11DeviceFromDXGIDevice(dxgi, out var g));
        winrt = WinRT.MarshalInterface<IDirect3DDevice>.FromAbi(g);
        var iid = new Guid("3628E81B-3CAC-4C60-B7F4-23CE0E0C3356");
        const string cls = "Windows.Graphics.Capture.GraphicsCaptureItem";
        WindowsCreateString(cls, cls.Length, out var id);
        Marshal.ThrowExceptionForHR(RoGetActivationFactory(id, ref iid, out var f));
        var interop = (IGraphicsCaptureItemInterop)Marshal.GetObjectForIUnknown(f);
        item = WinRT.MarshalInspectable<GraphicsCaptureItem>.FromAbi(interop.CreateForMonitor(monitor, new Guid("79C3F95B-31F7-4EC2-A464-632EF5D30760")));
        w = item.Size.Width; h = item.Size.Height;
        Console.WriteLine($"capture {w}x{h}");
        var d = new TexDesc { W = (uint)w, H = (uint)h, Mips = 1, Array = 1, Format = 87, Samples = 1, Usage = 3, Cpu = 0x20000 };
        IntPtr tex; var vt = *(IntPtr**)device;
        Marshal.ThrowExceptionForHR(((delegate* unmanaged<IntPtr, TexDesc*, IntPtr, IntPtr*, int>)vt[5])(device, &d, 0, &tex));
        staging = tex;
        pool = Direct3D11CaptureFramePool.CreateFreeThreaded(winrt, DirectXPixelFormat.B8G8R8A8UIntNormalized, 4, item.Size);
        pool.FrameArrived += Arrived;
        session = pool.CreateCaptureSession(item);
        try { session.IsBorderRequired = false; } catch (Exception e) { Console.WriteLine("border: " + e.Message); }
        try { session.IsCursorCaptureEnabled = false; } catch (Exception e) { Console.WriteLine("cursor: " + e.Message); }
        try { session.MinUpdateInterval = TimeSpan.FromMilliseconds(1); } catch (Exception e) { Console.WriteLine("interval: " + e.Message); }
        session.StartCapture();
    }

    void Arrived(Direct3D11CaptureFramePool p, object _)
    {
        using var frame = p.TryGetNextFrame();
        if (frame == null) return;
        lock (gate)
        {
            // The first frame of a clip is the last one before it began, so a clip never starts empty
            var t = frame.SystemRelativeTime.TotalSeconds - start / Freq;
            var access = WinRT.CastExtensions.As<IDirect3DDxgiInterfaceAccess>(frame.Surface);
            var src = access.GetInterface(new Guid("6f15aaf2-d208-4e89-9ab4-489535d34f9c"));
            var vt = *(IntPtr**)context;
            ((delegate* unmanaged<IntPtr, IntPtr, IntPtr, void>)vt[47])(context, staging, src);
            Mapped m;
            if (((delegate* unmanaged<IntPtr, IntPtr, uint, int, uint, Mapped*, int>)vt[14])(context, staging, 0, 1, 0, &m) >= 0)
            {
                if (!on) { foreach (var f in frames) free.Push(f.data); frames.Clear(); t = 0; }
                var buffer = free.Count > 0 ? free.Pop() : (IntPtr)NativeMemory.Alloc((nuint)(w * h * 4));
                for (int y = 0; y < h; y++) Buffer.MemoryCopy(m.Data + y * m.Row, (byte*)buffer + y * w * 4, w * 4, w * 4);
                ((delegate* unmanaged<IntPtr, IntPtr, uint, void>)vt[15])(context, staging, 0);
                frames.Add((buffer, t));
            }
            Marshal.Release(src);
        }
    }

    public double Now => (Stopwatch.GetTimestamp() - start) / Freq;
    public void Start() { lock (gate) { start = Stopwatch.GetTimestamp(); on = true; Director.Log.Clear(); if (frames.Count > 0) frames[^1] = (frames[^1].data, 0); } }

    // rate: the refresh rate of the display, so that every frame it showed becomes one frame of the file
    public void Save(string name, int rate)
    {
        List<(IntPtr data, double t)> clip; double length;
        lock (gate) { length = Now; on = false; clip = new(frames); frames.Clear(); }
        clip.Sort((a, b) => a.t.CompareTo(b.t));
        int n = (int)(length * rate);
        var gaps = clip.Zip(clip.Skip(1), (a, b) => b.t - a.t).OrderBy(x => x).ToList();
        Console.WriteLine($"{name}: {length:F1} s, {clip.Count} frames, median gap {(gaps.Count > 0 ? gaps[gaps.Count / 2] * 1000 : 0):F1} ms, 90% {(gaps.Count > 0 ? gaps[gaps.Count * 9 / 10] * 1000 : 0):F1} ms");
        var p = Process.Start(new ProcessStartInfo("ffmpeg", $"-v error -y -f rawvideo -pix_fmt bgra -s {w}x{h} -r {rate} -i - -c:v libx264 -preset veryfast -crf 9 -pix_fmt yuv444p -color_range tv -colorspace bt709 -color_primaries bt709 -color_trc bt709 -vf scale=out_color_matrix=bt709:out_range=tv \"out/{name}.mp4\"") { RedirectStandardInput = true, UseShellExecute = false })!;
        var s = p.StandardInput.BaseStream; int k = 0;
        for (int i = 0; i < n; i++)
        {
            var t = (i + 0.5) / rate;
            while (k + 1 < clip.Count && clip[k + 1].t <= t) k++;
            if (clip.Count == 0) break;
            s.Write(new ReadOnlySpan<byte>((void*)clip[k].data, w * h * 4));
        }
        s.Close(); p.WaitForExit();
        lock (gate) foreach (var f in clip) free.Push(f.data);
        File.WriteAllText($"out/{name}.json", JsonSerializer.Serialize(new { rate, w, h, length, frames = clip.Select(c => Math.Round(c.t, 4)), log = Director.Log }));
    }

    public void Dispose() { session?.Dispose(); pool?.Dispose(); }
}
