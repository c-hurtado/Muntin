using System.Runtime.InteropServices;

namespace Muntin.Settings.App;

/// <summary>Asks the running Muntin to write journal.json: WM_COPYDATA "inspect\nall" to its window (DockCommands in DockLayouts.h).</summary>
internal static partial class InspectorClient
{
    private const uint WmCopyData = 0x004A;
    private const uint CopyDataId = 0x465A4443;
    private const uint AbortIfHung = 0x0002;

    [StructLayout(LayoutKind.Sequential)]
    private struct CopyData
    {
        public nuint Id;
        public uint Size;
        public nint Data;
    }

    public static bool IsRunning => FindWindowW("Muntin", null) != 0;

    /// <summary>True when Muntin wrote the journal. False: it isn't running, doesn't know the command (an older build) or is hung.</summary>
    public static bool Request() => Command("inspect", "all");

    /// <summary>Sends "verb\nname" (save, load, delete, inspect) to the running Muntin; true when it answered yes.</summary>
    public static bool Command(string verb, string name)
    {
        var window = FindWindowW("Muntin", null);
        if (window == 0)
        {
            return false;
        }

        var text = verb + "\n" + name;
        var chars = Marshal.StringToHGlobalUni(text);
        try
        {
            var data = new CopyData { Id = CopyDataId, Size = (uint)(text.Length * 2), Data = chars };
            return SendMessageTimeoutW(window, WmCopyData, 0, ref data, AbortIfHung, 5000, out var result) != 0 && result != 0;
        }
        finally
        {
            Marshal.FreeHGlobal(chars);
        }
    }

    [LibraryImport("user32.dll", StringMarshalling = StringMarshalling.Utf16)]
    private static partial nint FindWindowW(string? className, string? windowName);

    [LibraryImport("user32.dll", SetLastError = true)]
    private static partial nint SendMessageTimeoutW(nint window, uint message, nint wParam, ref CopyData lParam, uint flags, uint timeout, out nint result);
}
