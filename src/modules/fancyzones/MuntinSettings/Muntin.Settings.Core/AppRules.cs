using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Muntin.Settings;

/// <summary>
/// The two app rule lists in settings.json, as FancyZonesLib\AppRules.h edits them: newline separated process names,
/// compared without case. Float apps are never tiled; multi-window apps have their owned and tool windows tiled like any other.
/// </summary>
public static class AppRules
{
    public const string ExcludedKey = "fancyzones_excluded_apps";
    public const string MultiWindowKey = "muntin_multiwindow_apps";

    public static bool SameApp(string a, string b) => string.Equals(a, b, StringComparison.OrdinalIgnoreCase);

    // A process file name only: no folders, no separators, no wildcards
    public static bool IsValidApp(string? app) =>
        !string.IsNullOrWhiteSpace(app) && app.Length <= 260 && app.IndexOfAny(['\\', '/', ':', '*', '?', '"', '<', '>', '|', '\r', '\n']) < 0;

    public static IEnumerable<string> Lines(string? list) =>
        (list ?? string.Empty).Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries)
            .Select(l => l.Trim(' '))
            .Where(l => l.Length > 0);

    /// <summary>A list as it is stored: one entry per line, blank lines and outer spaces dropped.</summary>
    public static string Normalize(string? list) => string.Join("\r\n", Lines(list));

    public static bool Contains(string? list, string app) => Lines(list).Any(l => SameApp(l, app));

    public static string Add(string? list, string app)
    {
        list ??= string.Empty;
        if (Contains(list, app))
        {
            return list;
        }

        var trimmed = list.TrimEnd('\r', '\n');
        return (trimmed.Length == 0 ? string.Empty : trimmed + "\r\n") + app;
    }

    public static string Remove(string? list, string app) =>
        string.Join("\r\n", Lines(list).Where(l => !SameApp(l, app)));

    public static string ReadList(JsonObject? properties, string key) =>
        SettingsStore.RawValue(properties, key) is JsonValue v && v.TryGetValue(out string? s) && s is not null ? s : string.Empty;

    public enum Rule
    {
        None,
        Float,
        MultiWindow,
    }

    public static Rule RuleOf(JsonObject? properties, string app) =>
        Contains(ReadList(properties, ExcludedKey), app) ? Rule.Float
        : Contains(ReadList(properties, MultiWindowKey), app) ? Rule.MultiWindow
        : Rule.None;

    /// <summary>Sets the rule of one app: float and multi-window exclude each other, None removes both. Writes both keys in one write.</summary>
    public static bool Apply(SettingsStore store, JsonObject? properties, string app, Rule rule)
    {
        if (!IsValidApp(app))
        {
            return false;
        }

        var excluded = ReadList(properties, ExcludedKey);
        var multi = ReadList(properties, MultiWindowKey);
        excluded = rule == Rule.Float ? Add(excluded, app) : Remove(excluded, app);
        multi = rule == Rule.MultiWindow ? Add(multi, app) : Remove(multi, app);
        return store.SaveValues(
        [
            new(ExcludedKey, JsonValue.Create(excluded)),
            new(MultiWindowKey, JsonValue.Create(multi)),
        ]);
    }
}

public sealed record JournalEntry(long Window, long Tick, string Process, string Class, string Title, string Verdict, string Reason, int Width, int Height);

/// <summary>Reads journal.json, written by Muntin when it gets the "inspect" command: {"entries":[...]}, oldest first.</summary>
public static class Journal
{
    public static string DefaultPath =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Muntin", "journal.json");

    public static IReadOnlyList<JournalEntry> Parse(string json)
    {
        var result = new List<JournalEntry>();
        try
        {
            if (JsonNode.Parse(json) is not JsonObject { } root || root["entries"] is not JsonArray entries)
            {
                return result;
            }

            foreach (var node in entries.OfType<JsonObject>())
            {
                result.Add(new JournalEntry(
                    Long(node, "window"), Long(node, "tick"), Str(node, "process"), Str(node, "class"), Str(node, "title"),
                    Str(node, "verdict"), Str(node, "reason"), (int)Long(node, "width"), (int)Long(node, "height")));
            }
        }
        catch (JsonException)
        {
        }

        return result;
    }

    public static IReadOnlyList<JournalEntry> Load(string path)
    {
        try
        {
            using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var reader = new StreamReader(stream, Encoding.UTF8);
            return Parse(reader.ReadToEnd());
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return [];
        }
    }

    private static string Str(JsonObject o, string key) => o[key] is JsonValue v && v.TryGetValue(out string? s) ? s ?? string.Empty : string.Empty;

    private static long Long(JsonObject o, string key) =>
        o[key] is JsonValue v && v.TryGetValue(out long l) ? l : o[key] is JsonValue d && d.TryGetValue(out double x) ? (long)x : 0;
}
