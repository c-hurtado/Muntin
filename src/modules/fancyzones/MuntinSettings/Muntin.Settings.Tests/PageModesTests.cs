using System.Text.Json.Nodes;
using Muntin.Settings;
using Xunit;

namespace Muntin.Settings.Tests;

public sealed class PageModesTests : IDisposable
{
    private readonly string _folder = Path.Combine(Path.GetTempPath(), "MuntinSettingsTests", Guid.NewGuid().ToString("N"));
    private const string Desktop = "_{BBF049F6-16E3-45F6-97C8-70C1AB843729}";

    public PageModesTests() => Directory.CreateDirectory(_folder);

    public void Dispose() => Directory.Delete(_folder, recursive: true);

    private string Path_(string name) => Path.Combine(_folder, name);

    [Fact]
    public void SetKeepsOtherEntriesAndOtherKeys()
    {
        File.WriteAllText(Path_("settings.json"), """{"properties":{"fancyzones_dockGap":{"value":4},"muntin_pageModes":{"value":{"M1#0":{"mode":0},"M1#1":{"mode":1,"layout":"pair"}}}},"name":"FancyZones","version":"1.0"}""");
        var store = new SettingsStore(Path_("settings.json"));

        Assert.True(PageModes.Set(store, store.Load().Properties, "M2", 1, 1));

        var props = store.Load().Properties;
        Assert.Equal(1, PageModes.ModeOf(props, "M2", 1));
        Assert.Equal(1, PageModes.ModeOf(props, "M1", 1));
        Assert.Equal("pair", props!["muntin_pageModes"]!["value"]!["M1#1"]!["layout"]!.GetValue<string>());
        Assert.Equal(4, props["fancyzones_dockGap"]!["value"]!.GetValue<int>());
    }

    [Fact]
    public void NullLetsAPageFollowTheGlobalModeAgain()
    {
        var store = new SettingsStore(Path_("settings.json"));
        Assert.True(PageModes.Set(store, store.Load().Properties, "M1", 1, 1));
        Assert.True(PageModes.Set(store, store.Load().Properties, "M1", 1, null));
        Assert.Null(PageModes.ModeOf(store.Load().Properties, "M1", 1));
    }

    [Fact]
    public void TheFlagRoundTrips()
    {
        var store = new SettingsStore(Path_("settings.json"));
        Assert.False(PageModes.Enabled(store.Load().Properties));
        Assert.True(PageModes.SetEnabled(store, true));
        Assert.True(PageModes.Enabled(store.Load().Properties));
    }

    [Fact]
    public void MonitorsComeFromTheWorkAreaKeysInDisplayOrder()
    {
        File.WriteAllText(Path_("dock-layouts.json"),
            "{\"work-areas\":{\"ACR_a_2_111" + Desktop + "\":{},\"ACR_b_1_111" + Desktop + "\":{}},\"named\":{\"Work\":{}}}");

        var monitors = PageModes.Monitors(Path_("dock-layouts.json"));

        Assert.Equal(["ACR_b_1_111", "ACR_a_2_111"], monitors);
        Assert.Equal("Display 1", PageModes.DisplayName("ACR_b_1_111"));
        Assert.Empty(PageModes.Monitors(Path_("missing.json")));
    }

    [Fact]
    public void ScenesListNamedLayoutsAndTheirRecordedModes()
    {
        File.WriteAllText(Path_("dock-layouts.json"), """{"named":{"Old":{},"Work":{}}}""");
        File.WriteAllText(Path_("scenes.json"), """{"version":1,"scenes":{"Work":{"M1":[{"mode":0},{"mode":1}]}}}""");

        var list = Scenes.List(Path_("dock-layouts.json"), Path_("scenes.json"));

        Assert.Equal(["Old", "Work"], list.Select(s => s.Name));
        Assert.Equal("Layout only", list[0].Summary);
        Assert.Equal("2 pages, 1 in Stage", list[1].Summary);
    }
}
