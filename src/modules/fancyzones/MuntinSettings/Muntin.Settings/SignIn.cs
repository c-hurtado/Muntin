using System.ComponentModel;
using System.Diagnostics;

namespace Muntin.Settings.App;

/// <summary>Start at sign-in. Muntin.exe owns it (SignInTask.cpp, a scheduled task): this asks it through "Muntin.exe startup".</summary>
internal static class SignIn
{
    // Deployed as %LOCALAPPDATA%\Muntin\Settings\Muntin.Settings.exe, or next to Muntin.exe
    public static string? FindMuntinExe()
    {
        var here = AppContext.BaseDirectory.TrimEnd(Path.DirectorySeparatorChar);
        string?[] candidates =
        [
            Path.GetDirectoryName(here) is { } parent ? Path.Combine(parent, "Muntin.exe") : null,
            Path.Combine(here, "Muntin.exe"),
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Muntin", "Muntin.exe"),
        ];
        return candidates.FirstOrDefault(c => c is not null && File.Exists(c));
    }

    public static bool Enabled(string? muntinExe) => Run(muntinExe, "status") == 0;

    public static bool Set(bool start, string? muntinExe, out string error)
    {
        var done = Run(muntinExe, start ? "on" : "off") == 0;
        error = done ? string.Empty : "Start at sign-in couldn't be changed. Muntin's log says why.";
        return done;
    }

    private static int? Run(string? muntinExe, string argument)
    {
        if (muntinExe is null)
        {
            return null;
        }

        try
        {
            using var muntin = Process.Start(new ProcessStartInfo(muntinExe, ["startup", argument]) { UseShellExecute = false, CreateNoWindow = true });
            if (muntin is null)
            {
                return null;
            }

            if (!muntin.WaitForExit(10000))
            {
                muntin.Kill(); // It must not change the setting after it was reported as failed
                return null;
            }

            return muntin.ExitCode;
        }
        catch (Exception e) when (e is Win32Exception or IOException or InvalidOperationException)
        {
            return null;
        }
    }
}
