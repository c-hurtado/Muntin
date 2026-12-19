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

public sealed record SceneInfo(string Name, string Summary, IReadOnlyList<ScenePage> Pages);

/// <summary>One page of a scene, for its preview. Root null: nothing docked on it (or a Stage page, which holds every window).</summary>
public sealed record ScenePage(string Monitor, int Page, bool Stage, SceneNode? Root, string Mode);

/// <summary>A dock tree node: a split (First and Second set), or a window slot named after its app.</summary>
public sealed record SceneNode(bool SideBySide, double Ratio, SceneNode? First, SceneNode? Second, string App);

/// <summary>The scenes: the named layouts of dock-layouts.json, with the page modes scenes.json recorded for them.</summary>
public static class Scenes
{
    public static string Folder =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Muntin");

    public static IReadOnlyList<SceneInfo> List(string dockLayoutsPath, string scenesPath)
    {
        var names = new SortedDictionary<string, bool>(StringComparer.OrdinalIgnoreCase);
        var layouts = PageModes.ReadJson(dockLayoutsPath) as JsonObject;
        var named = layouts?["named"] as JsonObject;
        var modes = new Dictionary<string, JsonObject>(StringComparer.OrdinalIgnoreCase);
        if (named is not null)
        {
            foreach (var (name, _) in named)
            {
                names[name] = true;
            }
        }

        if (PageModes.ReadJson(scenesPath) is JsonObject scenes && scenes["scenes"] is JsonObject all)
        {
            foreach (var (name, scene) in all)
            {
                names[name] = true;
                if (scene is JsonObject recorded)
                {
                    modes[name] = recorded;
                }
            }
        }

        var namedPages = layouts?["named-pages"] as JsonObject;
        return [.. names.Keys.Select(name =>
        {
            var pages = Preview(Find(named, name), Find(namedPages, name), modes.GetValueOrDefault(name));
            return new SceneInfo(name, Summary(pages), pages);
        })];
    }

    // The arrange modes of a scene: those of the pages that hold something, else whatever was recorded
    private static string Summary(List<ScenePage> pages)
    {
        var used = pages.Where(p => p.Root is not null).ToList();
        var all = (used.Count > 0 ? used : pages).Select(p => p.Mode).Distinct().ToList();
        return all.Count == 0 ? "Layout only" : string.Join(" + ", all);
    }

    private static JsonObject? Find(JsonObject? all, string name) =>
        all?.FirstOrDefault(p => string.Equals(p.Key, name, StringComparison.OrdinalIgnoreCase)).Value as JsonObject;

    // trees: monitor -> page 0 tree. pageTrees: monitor -> { page: tree }. modes: monitor -> [ { mode } per page ].
    private static List<ScenePage> Preview(JsonObject? trees, JsonObject? pageTrees, JsonObject? modes)
    {
        var monitors = new SortedSet<string>(StringComparer.Ordinal);
        foreach (var source in new[] { trees, pageTrees, modes })
        {
            foreach (var (monitor, _) in source ?? [])
            {
                monitors.Add(monitor);
            }
        }

        var result = new List<ScenePage>();
        foreach (var monitor in monitors)
        {
            var recorded = modes?[monitor] as JsonArray;
            var others = pageTrees?[monitor] as JsonObject;
            var count = recorded?.Count ?? 1;
            foreach (var (key, _) in others ?? [])
            {
                if (int.TryParse(key, out var page) && page is > 0 and <= 64)
                {
                    count = Math.Max(count, page + 1);
                }
            }

            for (var page = 0; page < count; page++)
            {
                var stage = page < recorded?.Count && recorded[page] is JsonObject p && p["mode"] is JsonValue v && v.TryGetValue(out double m) && m >= 1;
                var tree = page == 0 ? trees?[monitor] : others?[page.ToString(System.Globalization.CultureInfo.InvariantCulture)];
                var apps = stage && recorded![page]!["apps"] is JsonArray list
                    ? list.Select(x => x is JsonValue s && s.TryGetValue(out string? path) ? Path.GetFileNameWithoutExtension(path) : string.Empty).Where(a => a.Length > 0).ToList()
                    : [];
                var layout = stage && recorded![page]!["layout"] is JsonValue l && l.TryGetValue(out string? name) ? name : null;
                var mode = !stage ? "Dock" : layout switch { "master" => "Master", "pair" => "Pair", _ => "Stage" };
                result.Add(new ScenePage(monitor, page, stage, stage ? StageNode(apps) : Node(tree as JsonObject, 0), mode));
            }
        }

        return result;
    }

    // Master on the left, the stack beside it, from the top
    private static SceneNode? StageNode(List<string> apps)
    {
        if (apps.Count == 0)
        {
            return null;
        }

        var stack = apps.Skip(1).Reverse().Select((app, below) => (app, below)).Aggregate(
            (SceneNode?)null,
            (rest, x) => rest is null ? Leaf(x.app) : new SceneNode(false, 1.0 / (x.below + 1), Leaf(x.app), rest, string.Empty));
        return stack is null ? Leaf(apps[0]) : new SceneNode(true, 0.6, Leaf(apps[0]), stack, string.Empty);

        static SceneNode Leaf(string app) => new(false, 0.5, null, null, app);
    }

    private static SceneNode? Node(JsonObject? node, int depth)
    {
        if (node is null || depth > 16)
        {
            return null;
        }

        var first = Node(node["first"] as JsonObject, depth + 1);
        var second = Node(node["second"] as JsonObject, depth + 1);
        if (first is not null && second is not null)
        {
            var ratio = node["ratio"] is JsonValue r && r.TryGetValue(out double d) ? Math.Clamp(d, 0.05, 0.95) : 0.5;
            var side = node["side-by-side"] is JsonValue s && s.TryGetValue(out bool b) && b;
            return new SceneNode(side, ratio, first, second, string.Empty);
        }

        var app = node["app"] is JsonValue a && a.TryGetValue(out string? path) ? path : string.Empty;
        return new SceneNode(false, 0.5, null, null, Path.GetFileNameWithoutExtension(app));
    }
}
