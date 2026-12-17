using System.Text.Json.Nodes;
using Muntin.Settings;
using Xunit;

namespace Muntin.Settings.Tests;

public sealed class AppRulesTests : IDisposable
{
    private readonly string _folder = Path.Combine(Path.GetTempPath(), "MuntinSettingsTests", Guid.NewGuid().ToString("N"));

    public AppRulesTests() => Directory.CreateDirectory(_folder);

    public void Dispose() => Directory.Delete(_folder, recursive: true);

    [Fact]
    public void AddKeepsTheOthersAndIgnoresCase()
    {
        var list = AppRules.Add("a.exe\r\nb.exe\r\n", "c.exe");
        Assert.Equal("a.exe\r\nb.exe\r\nc.exe", list);
        Assert.Equal(list, AppRules.Add(list, "C.EXE"));
        Assert.Equal("x.exe", AppRules.Add(null, "x.exe"));
    }

    [Fact]
    public void RemoveDropsOneApp() =>
        Assert.Equal("a.exe\r\nc.exe", AppRules.Remove("a.exe\nB.exe\r\nc.exe", "b.EXE"));

    [Fact]
    public void OnlyAProcessNameIsValid()
    {
        Assert.True(AppRules.IsValidApp("UnrealEditor.exe"));
        Assert.False(AppRules.IsValidApp(@"C:\x\a.exe"));
        Assert.False(AppRules.IsValidApp("*.exe"));
        Assert.False(AppRules.IsValidApp("  "));
        Assert.False(AppRules.IsValidApp(null));
    }

    [Fact]
    public void FloatAndMultiWindowExcludeEachOtherAndOtherKeysStay()
    {
        var path = Path.Combine(_folder, "settings.json");
        File.WriteAllText(path, """{"properties":{"fancyzones_dockGap":{"value":4},"muntin_multiwindow_apps":{"value":"u.exe"}},"name":"FancyZones","version":"1.0"}""");
        var store = new SettingsStore(path);

        Assert.True(AppRules.Apply(store, store.Load().Properties, "u.exe", AppRules.Rule.Float));
        var props = store.Load().Properties;
        Assert.Equal(AppRules.Rule.Float, AppRules.RuleOf(props, "U.exe"));
        Assert.Equal(string.Empty, AppRules.ReadList(props, AppRules.MultiWindowKey));
        Assert.Equal(4, props!["fancyzones_dockGap"]!["value"]!.GetValue<int>());

        Assert.True(AppRules.Apply(store, props, "u.exe", AppRules.Rule.None));
        Assert.Equal(AppRules.Rule.None, AppRules.RuleOf(store.Load().Properties, "u.exe"));
        Assert.False(AppRules.Apply(store, props, @"bad\path.exe", AppRules.Rule.Float));
    }

    [Fact]
    public void JournalParsesEntriesAndSurvivesGarbage()
    {
        var entries = Journal.Parse("""{"entries":[{"window":42,"tick":7,"process":"a.exe","class":"C","title":"T \"q\"","verdict":"Excluded","reason":"WS_EX_TOOLWINDOW","width":100,"height":50}]}""");
        var e = Assert.Single(entries);
        Assert.Equal("a.exe", e.Process);
        Assert.Equal("T \"q\"", e.Title);
        Assert.Equal(50, e.Height);
        Assert.Empty(Journal.Parse("not json"));
        Assert.Empty(Journal.Parse("[]"));
    }
}
