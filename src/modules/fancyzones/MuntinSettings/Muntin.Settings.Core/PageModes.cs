using System.Text.Json;
using System.Text.Json.Nodes;

namespace Muntin.Settings;

/// <summary>
/// Per-page arrange modes, as Muntin keeps them (FancyZonesLib\PageModes.h, Settings.cpp ParsePageModes): muntin_perPageModes turns them on,
/// muntin_pageModes holds "&lt;monitor key&gt;#&lt;page&gt;" -> {"mode":0|1,"layout":..}. A page without an entry follows the global arrange mode.
/// </summary>
public static class PageModes
{
    public const string EnabledKey = "muntin_perPageModes";
    public const string TableKey = "muntin_pageModes";

    // A work area key is "<monitor key>_<virtual desktop id>", the id being 38 characters
    private const int DesktopSuffix = 39;

    public static string Key(string monitor, int page) => $"{monitor}#{page}";

    public static bool Enabled(JsonObject? properties) =>
        SettingsStore.RawValue(properties, EnabledKey) is JsonValue v && v.TryGetValue(out bool on) && on;

    /// <summary>The mode set for a page (0 dock, 1 stage), or null when the page follows the global mode.</summary>
    public static int? ModeOf(JsonObject? properties, string monitor, int page)
    {
        if (SettingsStore.RawValue(properties, TableKey) is JsonObject table
            && table[Key(monitor, page)] is JsonObject entry
            && entry["mode"] is JsonValue v && v.TryGetValue(out double mode))
        {
            return mode >= 1 ? 1 : 0;
        }

        return null;
    }

    public static bool SetEnabled(SettingsStore store, bool on) => store.SaveValue(EnabledKey, JsonValue.Create(on));

    /// <summary>Sets the mode of one page, or (null) lets it follow the global mode again. The other entries stay as they are.</summary>
    public static bool Set(SettingsStore store, JsonObject? properties, string monitor, int page, int? mode)
    {
        var table = SettingsStore.RawValue(properties, TableKey) is JsonObject existing ? (JsonObject)existing.DeepClone() : [];
        var key = Key(monitor, page);
        if (mode is null)
        {
            table.Remove(key);
        }
        else
        {
            var entry = table[key] is JsonObject old ? (JsonObject)old.DeepClone() : [];
            entry["mode"] = JsonValue.Create(Math.Clamp(mode.Value, 0, 1));
            table[key] = entry;
        }

        return store.SaveValue(TableKey, table);
    }

    /// <summary>The monitors Muntin has saved layouts for, from the work area keys of dock-layouts.json, oldest display number first.</summary>
    public static IReadOnlyList<string> Monitors(string dockLayoutsPath)
    {
        var found = new SortedSet<string>(StringComparer.Ordinal);
        if (ReadJson(dockLayoutsPath) is JsonObject root && root["work-areas"] is JsonObject areas)
        {
            foreach (var (key, _) in areas)
            {
                if (key.Length > DesktopSuffix)
                {
                    found.Add(key[..^DesktopSuffix]);
                }
            }
        }

        return [.. found.OrderBy(DisplayNumber).ThenBy(k => k, StringComparer.Ordinal)];
    }

    // "<id>_<instance>_<display number>_<serial>": the number Windows gives the display
    public static int DisplayNumber(string monitorKey)
    {
        var parts = monitorKey.Split('_');
        return parts.Length >= 2 && int.TryParse(parts[^2], out var n) ? n : int.MaxValue;
    }

    public static string DisplayName(string monitorKey) =>
        DisplayNumber(monitorKey) is var n && n != int.MaxValue ? $"Display {n}" : monitorKey;

    internal static JsonNode? ReadJson(string path)
    {
        try
        {
            using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            return JsonNode.Parse(stream);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException)
        {
            return null;
        }
    }
}

public sealed record SceneInfo(string Name, string Summary);

/// <summary>The scenes: the named layouts of dock-layouts.json, with the page modes scenes.json recorded for them.</summary>
public static class Scenes
{
    public static string Folder =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Muntin");

    public static IReadOnlyList<SceneInfo> List(string dockLayoutsPath, string scenesPath)
    {
        var names = new SortedDictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        if (PageModes.ReadJson(dockLayoutsPath) is JsonObject root && root["named"] is JsonObject named)
        {
            foreach (var (name, _) in named)
            {
                names[name] = "Layout only";
            }
        }

        if (PageModes.ReadJson(scenesPath) is JsonObject scenes && scenes["scenes"] is JsonObject all)
        {
            foreach (var (name, scene) in all)
            {
                names[name] = Summary(scene as JsonObject);
            }
        }

        return [.. names.Select(p => new SceneInfo(p.Key, p.Value))];
    }

    private static string Summary(JsonObject? scene)
    {
        var stage = 0;
        var pages = 0;
        foreach (var (_, monitor) in scene ?? [])
        {
            foreach (var page in (monitor as JsonArray) ?? [])
            {
                pages++;
                if (page is JsonObject p && p["mode"] is JsonValue v && v.TryGetValue(out double m) && m >= 1)
                {
                    stage++;
                }
            }
        }

        return pages == 0 ? "Layout only" : stage == 0 ? $"{pages} pages, all Dock" : $"{pages} pages, {stage} in Stage";
    }
}
