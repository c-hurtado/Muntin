using System.Diagnostics;
using System.Text.Json.Nodes;
using CommunityToolkit.WinUI.Controls;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using Rectangle = Microsoft.UI.Xaml.Shapes.Rectangle;
using S = Muntin.Settings.SettingsSchema;

namespace Muntin.Settings.App;

/// <summary>
/// Builds the sections from SettingsSchema and keeps them in step with settings.json. Every change writes one key at once
/// (the arrange mode: its two keys in one write; Muntin hot-reloads the file); loading never writes, so odd values in the file
/// stay until the user changes them.
/// </summary>
internal sealed partial class SettingsView
{
    private readonly SettingsStore _store;
    private readonly DispatcherQueue _dispatcher;
    private readonly string? _muntinExe;
    private readonly Dictionary<string, FrameworkElement> _sections = [];
    private readonly List<Action> _refreshers = [];
    private JsonObject? _properties;
    private bool _fileExists = true;
    private bool _updating;
    private bool _editable = true;

    public SettingsView(SettingsStore store, DispatcherQueue dispatcher, string? muntinExe)
    {
        _store = store;
        _dispatcher = dispatcher;
        _muntinExe = muntinExe ?? SignIn.FindMuntinExe();
    }

    public event Action<string>? SaveFailed;

    public void SetEditable(bool editable) => _editable = editable;

    // fileExists: settings.json is there (readable or not); a missing arrange key means something else without it
    public void Refresh(JsonObject? properties, bool fileExists)
    {
        _properties = properties?.DeepClone().AsObject();
        _fileExists = fileExists;
        RefreshControls();
    }

    public FrameworkElement Section(string tag)
    {
        if (!_sections.TryGetValue(tag, out var section))
        {
            section = tag switch
            {
                "Arrange" => BuildArrange(),
                "Stage" => BuildStage(),
                "Dock" => BuildDock(),
                "Look" => BuildLook(),
                "Pages" => BuildPages(),
                "Scenes" => BuildScenes(),
                "Apps" => BuildApps(),
                "Shortcuts" => BuildShortcuts(),
                _ => BuildStartup(),
            };
            _sections[tag] = section;
            RefreshControls();
        }

        return section;
    }

    private bool Animations => SettingsStore.ReadBool(_properties, S.DockAnimation).Value;

    private void RefreshControls()
    {
        _updating = true;
        try
        {
            foreach (var refresh in _refreshers)
            {
                refresh();
            }
        }
        finally
        {
            _updating = false;
        }
    }

    // Writes one key, then updates the local copy so dependent controls follow before the file watcher reports back
    private void Save(SettingDef def, JsonNode value)
    {
        if (_updating)
        {
            return;
        }

        if (!_editable)
        {
            _dispatcher.TryEnqueue(RefreshControls); // The keyboard still reaches the controls: show the value in effect again
            return;
        }

        var saved = def.Kind switch
        {
            SettingKind.Bool => _store.SaveBool(def, value.GetValue<bool>()),
            SettingKind.Int => _store.SaveInt(def, value.GetValue<int>()),
            _ => _store.SaveString(def, value.GetValue<string>()),
        };

        if (!saved)
        {
            SaveFailed?.Invoke($"{def.Label} wasn't saved: settings.json can't be read or written.");
            _dispatcher.TryEnqueue(RefreshControls); // Back to the value that is really in effect
            return;
        }

        _properties ??= [];
        var stored = def.Kind == SettingKind.Int ? JsonValue.Create(def.Clamp(value.GetValue<int>())) : value.DeepClone();
        _properties[def.Key] = new JsonObject { ["value"] = stored };
        _dispatcher.TryEnqueue(RefreshControls);
    }

    // The arrange mode: both keys in one write, then the local copy, as Save does
    private void SaveMode(ModeDef mode)
    {
        if (_updating)
        {
            return;
        }

        if (!_editable)
        {
            _dispatcher.TryEnqueue(RefreshControls); // The keyboard still reaches the controls: show the value in effect again
            return;
        }

        if (!_store.SaveMode(mode))
        {
            SaveFailed?.Invoke($"{mode.Label} wasn't saved: settings.json can't be read or written.");
            _dispatcher.TryEnqueue(RefreshControls);
            return;
        }

        _properties ??= [];
        if (mode.StageLayout is not null)
        {
            _properties[S.StageLayout.Key] = new JsonObject { ["value"] = mode.StageLayout };
        }

        _properties[S.ArrangeMode.Key] = new JsonObject { ["value"] = JsonValue.Create(mode.ArrangeMode) };
        _fileExists = true;
        _dispatcher.TryEnqueue(RefreshControls);
    }

    private static string OddNote(JsonNode? raw, object used) =>
        $"settings.json has {raw?.ToJsonString() ?? "nothing"} here; Muntin uses {used}. It stays until you change this.";

    private static string Join(string? description, string? extra) =>
        string.IsNullOrEmpty(extra) ? description ?? string.Empty : string.IsNullOrEmpty(description) ? extra : $"{description}\n{extra}";

    // ---- Controls

    private SettingsCard Toggle(SettingDef def, string? description = null, Func<bool>? enabled = null, string? disabledNote = null)
    {
        var toggle = new ToggleSwitch();
        var card = new SettingsCard { Header = def.Label, Content = toggle };
        toggle.Toggled += (_, _) => Save(def, JsonValue.Create(toggle.IsOn));
        _refreshers.Add(() =>
        {
            var read = SettingsStore.ReadBool(_properties, def);
            var on = enabled?.Invoke() ?? true;
            toggle.IsOn = read.Value;
            card.IsEnabled = on;
            card.Description = Join(description, read.Odd ? OddNote(read.Raw, read.Value ? "on" : "off") : !on ? disabledNote : null);
        });
        return card;
    }

    private SettingsCard Combo(SettingDef def, Choice[] choices, string? description = null, Func<bool>? enabled = null, string? disabledNote = null)
    {
        var combo = new ComboBox { MinWidth = 200 };
        foreach (var choice in choices)
        {
            combo.Items.Add(choice.Label);
        }

        var card = new SettingsCard { Header = def.Label, Content = combo };
        combo.SelectionChanged += (_, _) =>
        {
            if (combo.SelectedIndex >= 0)
            {
                Save(def, JsonValue.Create(choices[combo.SelectedIndex].Value));
            }
        };
        _refreshers.Add(() =>
        {
            var read = SettingsStore.ReadInt(_properties, def);
            var on = enabled?.Invoke() ?? true;
            combo.SelectedIndex = Array.FindIndex(choices, c => c.Value == read.Value);
            card.IsEnabled = on;
            card.Description = Join(description, read.Odd ? OddNote(read.Raw, read.Value) : !on ? disabledNote : null);
        });
        return card;
    }

    private SettingsCard Number(SettingDef def, string? description = null)
    {
        var box = new NumberBox
        {
            Minimum = def.Min,
            Maximum = def.Max,
            SmallChange = 1,
            LargeChange = 10,
            SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Compact,
            ValidationMode = NumberBoxValidationMode.InvalidInputOverwritten,
            MinWidth = 120,
        };
        var card = new SettingsCard { Header = def.Label, Content = box };
        box.ValueChanged += (_, args) =>
        {
            if (!double.IsNaN(args.NewValue))
            {
                Save(def, JsonValue.Create((int)Math.Round(args.NewValue)));
            }
        };
        _refreshers.Add(() =>
        {
            var read = SettingsStore.ReadInt(_properties, def);
            box.Value = read.Value;
            card.Description = Join(Join(description, $"{def.Min} to {def.Max}, default {def.Default}."), read.Odd ? OddNote(read.Raw, read.Value) : null);
        });
        return card;
    }

    // Saves a moment after the thumb stops, not on every step of a drag
    private SettingsCard Spacing(S.SpacingDef spacing, string unit = " pixels")
    {
        var def = spacing.Setting;
        var slider = new Slider { Minimum = 0, Maximum = spacing.SliderMax, StepFrequency = 1, MinWidth = 260 };
        var card = new SettingsCard { Header = def.Label, Content = slider };
        var timer = _dispatcher.CreateTimer();
        timer.Interval = TimeSpan.FromMilliseconds(150);
        timer.IsRepeating = false;
        timer.Tick += (_, _) => Save(def, JsonValue.Create((int)slider.Value));
        slider.ValueChanged += (_, _) =>
        {
            if (!_updating)
            {
                timer.Stop();
                timer.Start();
            }
        };
        _refreshers.Add(() =>
        {
            if (timer.IsRunning)
            {
                return; // The user is still moving it
            }

            var read = SettingsStore.ReadInt(_properties, def);
            slider.Maximum = Math.Max(spacing.SliderMax, read.Value); // A bigger value set by hand shows as is
            slider.Value = read.Value;
            card.Description = Join(
                read.Value > spacing.SliderMax ? $"{read.Value}{unit}, set in settings.json (the slider goes to {spacing.SliderMax})." : $"{read.Value}{unit}",
                read.Odd ? OddNote(read.Raw, read.Value) : null);
        });
        return card;
    }

    private static SettingsExpander Advanced(string description, params SettingsCard[] cards)
    {
        var expander = new SettingsExpander
        {
            Header = "Advanced",
            Description = description,
            Margin = new Thickness(0, 20, 0, 0), // Apart from the group above it
            HeaderIcon = new FontIcon { Glyph = "" },
        };
        foreach (var card in cards)
        {
            expander.Items.Add(card);
        }

        return expander;
    }

    private static T Resource<T>(string key) => (T)Application.Current.Resources[key];

    // Brushes set in code keep the theme they were read in; parsed {ThemeResource} ones follow theme, contrast and accent changes
    private static T Themed<T>(string xaml) =>
        (T)XamlReader.Load(xaml.Replace("NS", "xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation'", StringComparison.Ordinal));

    private static TextBlock SecondaryText() => Themed<TextBlock>(
        "<TextBlock NS Style='{StaticResource CaptionTextBlockStyle}' Foreground='{ThemeResource TextFillColorSecondaryBrush}' TextWrapping='WrapWholeWords' />");

    // A card's leading icon (Segoe Fluent Icons), as in Windows Settings
    private static T Icon<T>(T card, string glyph)
        where T : SettingsCard
    {
        card.HeaderIcon = new FontIcon { Glyph = glyph };
        return card;
    }

    // A heading over a run of related cards
    private static TextBlock Group(string title) =>
        new() { Text = title, Style = Resource<Style>("BodyStrongTextBlockStyle"), Margin = new Thickness(1, 24, 0, 4) };

    private static StackPanel Page(string title, params UIElement[] items)
    {
        var page = new StackPanel { Spacing = 4 };
        page.Children.Add(new TextBlock { Text = title, Style = Resource<Style>("TitleTextBlockStyle"), Margin = new Thickness(0, 0, 0, 12) });
        foreach (var item in items)
        {
            page.Children.Add(item);
        }

        // A heading right under the title needs no extra space above it
        if (items.Length > 0 && items[0] is TextBlock first)
        {
            first.Margin = new Thickness(1, 0, 0, 4);
        }

        return page;
    }

    private static SettingsCard Note(string header, string text) => new() { Header = header, Description = text };

    // ---- Sections

    // One line under each mode's picture (S.Modes order; the labels themselves match the tray)
    private static readonly string[] ModeBlurbs =
    [
        "Drag windows against the screen edges and each other.",
        "One large window, the others stacked beside it.",
        "One window in front, the others waiting in a strip.",
        "Two windows side by side, the others in a strip.",
    ];

    // Each mode's picture on a 156 x 96 screen: (x, y, width, height, a main window), the strip on the right as in Muntin
    private static readonly (double X, double Y, double W, double H, bool Main)[][] ModeShapes =
    [
        [(6, 6, 70, 84, true), (80, 6, 70, 40, false), (80, 50, 70, 40, false)],
        [(6, 6, 88, 84, true), (98, 6, 52, 26, false), (98, 35, 52, 26, false), (98, 64, 52, 26, false)],
        [(6, 6, 114, 84, true), (124, 6, 26, 26, false), (124, 35, 26, 26, false), (124, 64, 26, 26, false)],
        [(6, 6, 55, 84, true), (65, 6, 55, 84, true), (124, 6, 26, 26, false), (124, 35, 26, 26, false), (124, 64, 26, 26, false)],
    ];

    // mains: gets the tile's main windows, which light up only on the selected mode
    private static FrameworkElement ModeTile(ModeDef mode, string blurb, (double X, double Y, double W, double H, bool Main)[] shapes, List<UIElement> mains)
    {
        var screen = new Canvas { Width = 156, Height = 96 };
        foreach (var (x, y, w, h, main) in shapes)
        {
            var window = Themed<Rectangle>($"<Rectangle NS RadiusX='3' RadiusY='3' Fill='{{ThemeResource {(main ? "AccentFillColorDefaultBrush" : "ControlStrongFillColorDisabledBrush")}}}' />");
            window.Width = w;
            window.Height = h;
            Canvas.SetLeft(window, x);
            Canvas.SetTop(window, y);
            screen.Children.Add(window);
            if (main)
            {
                mains.Add(window);
            }
        }

        var tile = new StackPanel { Width = 176, Spacing = 2, Padding = new Thickness(10, 10, 10, 12) };
        var frame = Themed<Border>("<Border NS HorizontalAlignment='Left' CornerRadius='6' BorderThickness='1' Margin='0,0,0,8' "
            + "BorderBrush='{ThemeResource CardStrokeColorDefaultBrush}' Background='{ThemeResource ControlFillColorDefaultBrush}' />");
        frame.Child = screen;
        tile.Children.Add(frame);
        tile.Children.Add(new TextBlock { Text = mode.Label, Style = Resource<Style>("BodyStrongTextBlockStyle") });
        var text = SecondaryText();
        text.Text = blurb;
        tile.Children.Add(text);
        AutomationProperties.SetName(tile, mode.Label);
        AutomationProperties.SetHelpText(tile, blurb);
        return tile;
    }

    // One choice for the mode and the Stage layout, as in the tray: Dock, or Stage with one of its three layouts
    private FrameworkElement BuildArrange()
    {
        // Tiles whose text wraps to fewer lines stay top-aligned with the others
        var container = new Style(typeof(GridViewItem));
        container.Setters.Add(new Setter(Control.VerticalContentAlignmentProperty, VerticalAlignment.Top));
        var modes = new GridView { SelectionMode = ListViewSelectionMode.Single, Margin = new Thickness(-4, 0, 0, 0), ItemContainerStyle = container };
        AutomationProperties.SetName(modes, "Arrange mode");
        var mains = new List<UIElement>[S.Modes.Length];
        for (var i = 0; i < S.Modes.Length; i++)
        {
            mains[i] = [];
            modes.Items.Add(ModeTile(S.Modes[i], ModeBlurbs[i], ModeShapes[i], mains[i]));
        }

        void Light(int selected)
        {
            for (var i = 0; i < mains.Length; i++)
            {
                foreach (var window in mains[i])
                {
                    window.Opacity = i == selected ? 1 : 0.35;
                }
            }
        }

        var note = SecondaryText();
        note.Margin = new Thickness(1, 8, 0, 0);

        // The list can report a selection after the refresh is over (when it loads): only a different mode is written
        modes.SelectionChanged += (_, _) =>
        {
            var index = modes.SelectedIndex;
            Light(index);
            if (index >= 0 && index != SettingsStore.ReadMode(_properties, _fileExists).Index)
            {
                SaveMode(S.Modes[index]);
            }
        };
        _refreshers.Add(() =>
        {
            var (index, odd) = SettingsStore.ReadMode(_properties, _fileExists);
            modes.SelectedIndex = index; // -1: none, the layout Muntin keeps isn't in the file
            Light(index);
            note.Text = Join("Win+Shift+L cycles the Stage layouts.", odd);
        });

        return Page("Arrange", Group("How windows are arranged"), modes, note);
    }

    private FrameworkElement BuildStage()
    {
        const string needsAnimations = "Turn on Animations (under Look) first.";
        var promote = Toggle(S.StageAnimatePromote, "A window promoted out of the strip glides to its place.", () => Animations, needsAnimations);
        var promoteStyle = Combo(S.StagePromoteStyle, S.PromoteChoices, null,
            () => Animations && SettingsStore.ReadBool(_properties, S.StageAnimatePromote).Value, "Turn on Animations (under Look) and Animate promoting first.");
        var move = Combo(S.StageMoveStyle, S.MoveChoices, "How a window moves between slots.", () => Animations, needsAnimations);

        // Strip corner radius: the tray's choices plus any whole number in Muntin's range
        var def = S.StageStripRadius;
        var radiusCombo = new ComboBox { MinWidth = 140, PlaceholderText = "Custom" };
        foreach (var choice in S.RadiusChoices)
        {
            radiusCombo.Items.Add($"{choice.Label} ({choice.Value})");
        }

        var radiusBox = new NumberBox
        {
            Minimum = def.Min,
            Maximum = def.Max,
            SmallChange = 1,
            SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Compact,
            ValidationMode = NumberBoxValidationMode.InvalidInputOverwritten,
            MinWidth = 100,
        };
        var radius = new SettingsCard
        {
            Header = def.Label,
            Content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { radiusCombo, radiusBox } },
        };
        radiusCombo.SelectionChanged += (_, _) =>
        {
            if (radiusCombo.SelectedIndex >= 0)
            {
                Save(def, JsonValue.Create(S.RadiusChoices[radiusCombo.SelectedIndex].Value));
            }
        };
        radiusBox.ValueChanged += (_, args) =>
        {
            if (!double.IsNaN(args.NewValue))
            {
                Save(def, JsonValue.Create((int)Math.Round(args.NewValue)));
            }
        };
        _refreshers.Add(() =>
        {
            var read = SettingsStore.ReadInt(_properties, def);
            radiusCombo.SelectedIndex = Array.FindIndex(S.RadiusChoices, c => c.Value == read.Value);
            radiusBox.Value = read.Value;
            radius.Description = Join($"Corners of the strip tiles, {def.Min} to {def.Max} pixels at 100% scaling (larger on scaled monitors).", read.Odd ? OddNote(read.Raw, read.Value) : null);
        });

        var width = Note("Strip width", "Drag the inner edge of the strip to make it wider or narrower.");
        const string perMonitor = "A split dragged on a monitor is kept for that monitor and wins over this.";
        var advanced = Advanced("Default splits for Pair and Master", Number(S.StagePairCut, perMonitor), Number(S.StageMasterCut, perMonitor));

        return Page(
            "Stage",
            Group("Motion"),
            Icon(promote, ""),
            Icon(promoteStyle, ""),
            Icon(move, ""),
            Group("Strip"),
            Icon(radius, ""),
            Icon(width, ""),
            advanced);
    }

    private FrameworkElement BuildDock()
    {
        return Page(
            "Dock",
            Group("Docking"),
            Icon(Toggle(S.ShiftDrag), ""),
            Icon(Toggle(S.DockEdgeSnap), ""),
            Icon(Toggle(S.DockAutoTile), ""),
            Toggle(S.MouseSwitch),
            Toggle(S.AllowChildWindowSnap),
            Toggle(S.RestoreSize),
            Group("Keys and buttons"),
            Icon(Toggle(S.OverrideSnapHotkeys), ""),
            Icon(Toggle(S.DockCaptionButtons), ""),
            Icon(Toggle(S.DockMiddleClickExpand), ""),
            Advanced(
                "Distances that start docking",
                Number(S.DockEdgeSnapBand, "Distance from the left or right screen edge within which a window docks."),
                Number(S.DockEdgeBand, "Distance from a work area edge within which a window docks against the whole work area."),
                Number(S.DockWindowEdgePercent, "Share of a docked window, from each edge, within which a window docks against it.")));
    }

    // ---- Pages: a mode for each desktop page

    private static string DockLayoutsPath => Path.Combine(Scenes.Folder, "dock-layouts.json");

    private FrameworkElement BuildPages()
    {
        var toggle = new ToggleSwitch();
        var card = new SettingsCard { Header = "Each page has its own mode", Description = "Off: every page follows the global arrange mode.", Content = toggle };
        toggle.Toggled += (_, _) =>
        {
            if (!_updating && !PageModes.SetEnabled(_store, toggle.IsOn))
            {
                SaveFailed?.Invoke("settings.json can't be written.");
            }
        };
        var host = new StackPanel { Spacing = 4 };
        string[] labels = ["Same as the global mode", "Dock", "Stage"];

        _refreshers.Add(() =>
        {
            var on = PageModes.Enabled(_properties);
            toggle.IsOn = on;
            host.Children.Clear();
            var monitors = PageModes.Monitors(DockLayoutsPath);
            var pages = SettingsStore.ReadInt(_properties, S.DesktopScrollPages).Value;
            if (monitors.Count == 0)
            {
                host.Children.Add(SecondaryText());
                ((TextBlock)host.Children[0]).Text = "No monitors seen yet: start Muntin once.";
            }

            foreach (var monitor in monitors)
            {
                for (var page = 0; page < pages; page++)
                {
                    var (m, pg) = (monitor, page);
                    var combo = new ComboBox { MinWidth = 200, IsEnabled = on && _editable };
                    foreach (var label in labels)
                    {
                        combo.Items.Add(label);
                    }

                    combo.SelectedIndex = (PageModes.ModeOf(_properties, m, pg) ?? -1) + 1;
                    combo.SelectionChanged += (_, _) =>
                    {
                        if (_updating || combo.SelectedIndex < 0)
                        {
                            return;
                        }

                        int? mode = combo.SelectedIndex == 0 ? null : combo.SelectedIndex - 1;
                        var reload = _store.Load();
                        if (reload.Status != LoadStatus.Ok || !PageModes.Set(_store, reload.Properties, m, pg, mode))
                        {
                            SaveFailed?.Invoke("The page mode wasn't saved: settings.json can't be read or written.");
                            return;
                        }

                        _properties = _store.Load().Properties;
                    };
                    host.Children.Add(new SettingsCard { Header = $"{PageModes.DisplayName(m)}, page {pg + 1}", Content = combo });
                }
            }
        });

        return Page(
            "Desktop pages",
            Group("Scrolling"),
            Combo(S.DesktopScrollPages, S.PageChoices, "Pages each monitor scrolls through, the first included."),
            Toggle(S.DesktopScrollOverview),
            Toggle(S.OverviewChips, "The scene name, and a Dock/Stage switch on each page."),
            Group("Mode for each page"),
            card,
            host);
    }

    // ---- Scenes: save, load and delete named layouts with their page modes (done by the running Muntin)

    private static readonly string[] ReservedNames = ["CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"];

    internal static bool IsValidSceneName(string name) =>
        name.Length is > 0 and <= 100
        && !name.Any(c => c < ' ' || "\\/:*?\"<>|%".Contains(c))
        && !name.EndsWith(' ') && !name.EndsWith('.')
        && !ReservedNames.Contains(name, StringComparer.OrdinalIgnoreCase);

    // A small picture of each page of a scene: its splits, with the app of each slot
    private static FrameworkElement ScenePreview(SceneInfo scene)
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 12, Margin = new Thickness(16, 4, 0, 12) };
        foreach (var page in scene.Pages)
        {
            var picture = new Border
            {
                Width = 192,
                Height = 108,
                Child = page.Root is null ? Slot(page.Stage ? "Stage" : "Empty") : SceneSplit(page.Root),
            };
            var label = SecondaryText();
            label.Text = $"{PageModes.DisplayName(page.Monitor)}, page {page.Page + 1}";
            row.Children.Add(new StackPanel { Spacing = 4, Width = 192, Children = { picture, label } });
        }

        return new ScrollViewer
        {
            Content = row,
            HorizontalScrollMode = ScrollMode.Auto,
            HorizontalScrollBarVisibility = ScrollBarVisibility.Auto,
            VerticalScrollMode = ScrollMode.Disabled,
        };
    }

    private static FrameworkElement SceneSplit(SceneNode node)
    {
        if (node.First is null || node.Second is null)
        {
            return Slot(node.App.Length > 0 ? node.App : "Free");
        }

        var grid = new Grid { ColumnSpacing = 3, RowSpacing = 3 };
        var (a, b) = (SceneSplit(node.First), SceneSplit(node.Second));
        var (first, second) = (new GridLength(node.Ratio, GridUnitType.Star), new GridLength(1 - node.Ratio, GridUnitType.Star));
        if (node.SideBySide)
        {
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = first });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = second });
            Grid.SetColumn(b, 1);
        }
        else
        {
            grid.RowDefinitions.Add(new RowDefinition { Height = first });
            grid.RowDefinitions.Add(new RowDefinition { Height = second });
            Grid.SetRow(b, 1);
        }

        grid.Children.Add(a);
        grid.Children.Add(b);
        return grid;
    }

    private static Border Slot(string text) => new()
    {
        BorderThickness = new Thickness(1),
        CornerRadius = new CornerRadius(4),
        BorderBrush = new Microsoft.UI.Xaml.Media.SolidColorBrush(Microsoft.UI.Colors.Gray),
        Child = new TextBlock
        {
            Text = text,
            FontSize = 11,
            TextTrimming = TextTrimming.CharacterEllipsis,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
        },
    };

    private FrameworkElement BuildScenes()
    {
        var status = SecondaryText();
        var host = new StackPanel { Spacing = 4 };
        var nameBox = new TextBox { PlaceholderText = "Scene name", MinWidth = 220 };
        var save = new Button { Content = "Save this monitor as scene" };

        void Send(string verb, string name)
        {
            status.Text = !InspectorClient.IsRunning ? "Muntin isn't running."
                : InspectorClient.Command(verb, name) ? $"{verb} {name}: done."
                : $"{verb} {name}: Muntin said no (older build, unknown name or busy).";
            Fill();
        }

        void Fill()
        {
            host.Children.Clear();
            var running = InspectorClient.IsRunning;
            foreach (var scene in Scenes.List(DockLayoutsPath, Path.Combine(Scenes.Folder, "scenes.json")))
            {
                var name = scene.Name;
                var load = new Button { Content = "Load", IsEnabled = running };
                var delete = new Button { Content = "Delete", IsEnabled = running };
                load.Click += (_, _) => Send("load", name);
                delete.Click += async (_, _) =>
                {
                    var confirm = new ContentDialog
                    {
                        XamlRoot = delete.XamlRoot,
                        RequestedTheme = delete.ActualTheme,
                        Title = $"Delete the scene {name}?",
                        Content = "This can't be undone.",
                        PrimaryButtonText = "Delete",
                        CloseButtonText = "Cancel",
                        DefaultButton = ContentDialogButton.Close,
                    };
                    if (await confirm.ShowAsync() == ContentDialogResult.Primary)
                    {
                        Send("delete", name);
                    }
                };
                var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { load, delete } };
                host.Children.Add(new SettingsCard { Header = name, Description = scene.Summary, Content = buttons });
                if (scene.Pages.Count > 0)
                {
                    host.Children.Add(ScenePreview(scene));
                }
            }

            if (host.Children.Count == 0)
            {
                var none = SecondaryText();
                none.Text = "No scenes yet.";
                host.Children.Add(none);
            }

            save.IsEnabled = running && IsValidSceneName(nameBox.Text.Trim());
        }

        nameBox.TextChanged += (_, _) => save.IsEnabled = InspectorClient.IsRunning && IsValidSceneName(nameBox.Text.Trim());
        save.Click += (_, _) =>
        {
            var name = nameBox.Text.Trim();
            if (IsValidSceneName(name))
            {
                Send("save", name);
                nameBox.Text = string.Empty;
            }
        };
        _refreshers.Add(Fill);

        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { nameBox, save } };
        return Page(
            "Scenes",
            row,
            status,
            Group("Saved scenes"),
            host,
            Group("When a scene loads"),
            Combo(S.SceneLeftovers, S.LeftoverChoices, "Windows on the scene's monitors that it has no place for."),
            Toggle(S.SceneLaunchApps, "Off: the places of apps that aren't open stay empty until you open them."),
            Toggle(S.SceneOpenWindows, "Off: the scene's windows move over to this monitor."));
    }

    // ---- Inspector: why Muntin tiles a window or leaves it alone, with one-click app rules

    private FrameworkElement BuildApps()
    {
        var status = SecondaryText();
        var filter = new TextBox { PlaceholderText = "Filter by app, class or title", MinWidth = 260 };
        var refresh = new Button { Content = "Refresh" };
        var list = new ListView { SelectionMode = ListViewSelectionMode.Single, MaxHeight = 360 };
        AutomationProperties.SetName(list, "Windows Muntin has seen");
        var detail = SecondaryText();
        var floatButton = new Button { Content = "Always float" };
        var multiButton = new Button { Content = "Multi-window app" };
        var removeButton = new Button { Content = "Remove rule" };
        var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { floatButton, multiButton, removeButton } };
        var entries = new List<JournalEntry>();
        var shown = new List<JournalEntry>();

        var floatList = AppList("Always float", "Never docked or tiled. A name or part of a path on each line.");
        var multiList = AppList("Multi-window apps", "Their tool and owned windows are arranged too. A process name on each line.");
        var saveLists = new Button { Content = "Save lists" };

        bool Edited() => floatList.Edited() || multiList.Edited();

        string RuleText(string process) => AppRules.RuleOf(_properties, process) switch
        {
            AppRules.Rule.Float => "always float",
            AppRules.Rule.MultiWindow => "multi-window app",
            _ => "no rule",
        };

        void Fill()
        {
            var text = filter.Text.Trim();
            shown = [.. entries.Where(e => text.Length == 0
                || e.Process.Contains(text, StringComparison.OrdinalIgnoreCase)
                || e.Class.Contains(text, StringComparison.OrdinalIgnoreCase)
                || e.Title.Contains(text, StringComparison.OrdinalIgnoreCase))];
            list.Items.Clear();
            foreach (var e in shown)
            {
                list.Items.Add($"{e.Verdict}   {e.Process}   {(e.Title.Length > 60 ? e.Title[..60] + "…" : e.Title)}");
            }

            floatList.Show(AppRules.ReadList(_properties, AppRules.ExcludedKey));
            multiList.Show(AppRules.ReadList(_properties, AppRules.MultiWindowKey));
        }

        void Select()
        {
            var i = list.SelectedIndex;
            var on = i >= 0 && i < shown.Count && AppRules.IsValidApp(shown[i].Process);
            // Not while a list has unsaved text: saving it afterwards would undo the rule
            floatButton.IsEnabled = multiButton.IsEnabled = removeButton.IsEnabled = on && _editable && !Edited();
            if (i < 0 || i >= shown.Count)
            {
                detail.Text = "Select a window to see why.";
                return;
            }

            var e = shown[i];
            detail.Text = $"{e.Verdict}: {e.Reason}\n{e.Process} · class {e.Class} · {e.Width}×{e.Height} · {RuleText(e.Process)}";
        }

        void Load()
        {
            var ok = InspectorClient.Request();
            entries = [.. Journal.Load(Journal.DefaultPath).Reverse()];
            status.Text = !InspectorClient.IsRunning ? "Muntin isn't running; showing the last journal."
                : !ok ? "This Muntin build doesn't answer yet; showing the last journal." : $"{entries.Count} windows seen since Muntin started.";
            Fill();
            Select();
        }

        void Rule(AppRules.Rule rule)
        {
            var i = list.SelectedIndex;
            if (i < 0 || i >= shown.Count)
            {
                return;
            }

            var app = shown[i].Process;
            var reload = _store.Load();
            if (reload.Status != LoadStatus.Ok || !AppRules.Apply(_store, reload.Properties, app, rule))
            {
                SaveFailed?.Invoke($"The rule for {app} wasn't saved: settings.json can't be read or written.");
                return;
            }

            _properties = _store.Load().Properties;
            Fill();
            list.SelectedIndex = Math.Min(i, shown.Count - 1);
            Select();
        }

        floatList.Box.TextChanged += (_, _) => Select();
        multiList.Box.TextChanged += (_, _) => Select();
        saveLists.Click += (_, _) =>
        {
            var saved = _editable && _store.SaveValues(
            [
                new(AppRules.ExcludedKey, JsonValue.Create(AppRules.Normalize(floatList.Box.Text))),
                new(AppRules.MultiWindowKey, JsonValue.Create(AppRules.Normalize(multiList.Box.Text))),
            ]);
            if (!saved)
            {
                SaveFailed?.Invoke("The app lists weren't saved: settings.json can't be read or written.");
                return;
            }

            floatList.Forget();
            multiList.Forget();
            _properties = _store.Load().Properties;
            Fill();
            Select();
        };
        refresh.Click += (_, _) => Load();
        filter.TextChanged += (_, _) => { Fill(); Select(); };
        list.SelectionChanged += (_, _) => Select();
        floatButton.Click += (_, _) => Rule(AppRules.Rule.Float);
        multiButton.Click += (_, _) => Rule(AppRules.Rule.MultiWindow);
        removeButton.Click += (_, _) => Rule(AppRules.Rule.None);
        _refreshers.Add(() => { Fill(); Select(); });

        var toolbar = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { filter, refresh } };
        Load();
        return Page("Apps", Group("Rules"), floatList.Card, multiList.Card, saveLists, Group("Windows seen"), status, toolbar, list, Group("Why"), detail, buttons);
    }

    private FrameworkElement BuildStartup()
    {
        var toggle = new ToggleSwitch();
        // Asking starts Muntin.exe: once here and after a change, not on every refresh
        var enabled = SignIn.Enabled(_muntinExe);
        var signIn = new SettingsCard { Header = "Start at sign-in", Content = toggle };
        toggle.Toggled += (_, _) =>
        {
            if (_updating)
            {
                return;
            }

            if (!SignIn.Set(toggle.IsOn, _muntinExe, out var error))
            {
                SaveFailed?.Invoke(error);
            }

            enabled = SignIn.Enabled(_muntinExe);
            _dispatcher.TryEnqueue(RefreshControls);
        };
        _refreshers.Add(() =>
        {
            toggle.IsOn = enabled;
            signIn.IsEnabled = _muntinExe is not null;
            signIn.Description = _muntinExe is null
                ? "Muntin.exe wasn't found, so this can't be changed from here. Use the tray menu."
                : "Starts Muntin 30 seconds after you sign in.";
        });

        var folder = new Button { Content = "Open" };
        folder.Click += (_, _) =>
        {
            var path = Path.GetDirectoryName(_store.Path)!;
            Directory.CreateDirectory(path);
            Process.Start(new ProcessStartInfo("explorer.exe", $"\"{path}\"") { UseShellExecute = true });
        };

        var help = new HyperlinkButton { Content = "Open help", NavigateUri = new Uri(S.HelpUrl) };

        return Page(
            "Startup",
            Icon(signIn, ""),
            Group("Files and help"),
            Icon(new SettingsCard { Header = "Settings folder", Description = Path.GetDirectoryName(_store.Path) ?? _store.Path, Content = folder }, ""),
            Icon(new SettingsCard { Header = "Help", Description = S.HelpUrl, Content = help }, ""));
    }
}
