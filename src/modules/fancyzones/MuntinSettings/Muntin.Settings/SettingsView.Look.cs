using System.Text.Json.Nodes;
using CommunityToolkit.WinUI.Controls;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using S = Muntin.Settings.SettingsSchema;

namespace Muntin.Settings.App;

/// <summary>The Look and Shortcuts sections, and the controls only they and Apps use.</summary>
internal sealed partial class SettingsView
{
    private FrameworkElement BuildLook()
    {
        const string needsAnimations = "Turn on Animations first.";
        const string accentWins = "Turn off Use the Windows accent color first.";
        bool OwnColors() => !SettingsStore.ReadBool(_properties, S.SystemTheme).Value;

        var items = new List<UIElement>
        {
            Group("Motion"),
            Toggle(S.DockAnimation, "Windows glide to their new places."),
            Toggle(S.DockAnticipation, null, () => Animations, needsAnimations),
            Combo(S.DockMotionCurve, S.MotionChoices, "Spring overshoots a little; Ease settles without overshoot."), // Not greyed, like the tray
            Group("Drop preview"),
            Toggle(S.SystemTheme),
            ColorCard(S.HighlightColor, OwnColors, accentWins),
            ColorCard(S.BorderColor, OwnColors, accentWins),
            Spacing(new S.SpacingDef(S.HighlightOpacity, S.HighlightOpacity.Max), "%"),
            Toggle(S.MakeDraggedWindowTransparent),
            Toggle(S.LayoutNameLabel),
            Group("Between windows"),
            Spacing(S.Spacings[0]),
            Group("Screen edges"),
        };
        items.AddRange(S.Spacings.Skip(1).Select(margin => Spacing(margin)));
        items.Add(Advanced("Exact values, beyond the slider's reach", [.. S.Spacings.Select(s => Number(s.Setting, "The exact value; settings.json allows more than the slider reaches."))]));
        return Page("Look", [.. items]);
    }

    // A swatch that opens a color picker; the color is written when the picker closes
    private SettingsCard ColorCard(SettingDef def, Func<bool> enabled, string disabledNote)
    {
        var picker = new ColorPicker { IsAlphaEnabled = false, IsMoreButtonVisible = false };
        var swatch = new Border { Width = 32, Height = 20, CornerRadius = new CornerRadius(4) };
        var flyout = new Flyout { Content = picker };
        var button = new Button { Content = swatch, Flyout = flyout };
        var card = new SettingsCard { Header = def.Label, Content = button };
        var opened = picker.Color;
        flyout.Opened += (_, _) => opened = picker.Color;
        flyout.Closed += (_, _) =>
        {
            var color = picker.Color;
            if (color != opened)
            {
                Save(def, JsonValue.Create($"#{color.R:X2}{color.G:X2}{color.B:X2}"));
            }
        };
        _refreshers.Add(() =>
        {
            var read = SettingsStore.ReadString(_properties, def);
            var valid = S.TryParseColor(read.Value, out var r, out var g, out var b);
            if (!valid)
            {
                S.TryParseColor((string)def.Default, out r, out g, out b);
            }

            var color = Windows.UI.Color.FromArgb(255, r, g, b);
            swatch.Background = new SolidColorBrush(color);
            if (!flyout.IsOpen)
            {
                picker.Color = color; // A reload while the user is picking would take their color away
            }

            var on = enabled();
            card.IsEnabled = on;
            card.Description = Join(valid ? read.Value : $"settings.json has {read.Raw?.ToJsonString()} here, which isn't a #RRGGBB color.", on ? null : disabledNote);
        });
        return card;
    }

    // One app list as a text box. Text the user has not saved yet survives a reload of the file.
    private sealed class AppListBox(SettingsCard card, TextBox box)
    {
        private string _shown = string.Empty;

        public SettingsCard Card => card;

        public TextBox Box => box;

        public bool Edited() => AppRules.Normalize(box.Text) != _shown;

        public void Forget() => _shown = AppRules.Normalize(box.Text);

        public void Show(string stored)
        {
            if (!Edited())
            {
                _shown = AppRules.Normalize(stored);
                box.Text = _shown;
            }
        }
    }

    private static AppListBox AppList(string header, string description)
    {
        var box = new TextBox { AcceptsReturn = true, Width = 280, Height = 96, IsSpellCheckEnabled = false };
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(box, header);
        ScrollViewer.SetVerticalScrollBarVisibility(box, ScrollBarVisibility.Auto);
        return new AppListBox(new SettingsCard { Header = header, Description = description, Content = box }, box);
    }

    private static FrameworkElement BuildShortcuts()
    {
        (string Group, string Note, (string Keys, string Does)[] Rows)[] groups =
        [
            ("Dock", "Every Win shortcut here needs \"Win+arrow keys move docked windows\" (under Dock).",
            [
                ("Shift + drag", "Dock a window (see \"Dock only while Shift is held\")"),
                ("Win + arrows", "Move the focus between docked windows"),
                ("Shift + Win + arrows", "Move the window"),
                ("Win + J", "Turn the split around the window"),
                ("Win + plus / minus", "Wider or narrower; add Shift for height, Alt for small steps, Ctrl for big ones"),
                ("Win + Ctrl + Z", "Undo the last move"),
                ("Middle click on a title bar", "Expand into the open space"),
            ]),
            ("Stage", "These work on a window Stage manages.",
            [
                ("Win + Left / Right", "Rotate the windows"),
                ("Win + Up / Down", "Make the window main, or send it to the end"),
                ("Win + Shift + Left / Right", "Move the window to the next monitor"),
                ("Win + Shift + L", "Next Stage layout"),
            ]),
            ("Desktop and saved digits", "Scrolling is off in Stage mode, and the digit keys work only in Dock mode.",
            [
                ("Shift + Win + mouse wheel", "Scroll the desktop"),
                ("Win + Ctrl + Alt + Shift + digit", "Save this monitor's layout to that digit"),
                ("Win + Ctrl + Alt + digit", "Recall it"),
                ("Ctrl + Alt + Shift + F12", "Emergency exit"),
            ]),
        ];

        var items = new List<UIElement>();
        foreach (var (title, note, rows) in groups)
        {
            items.Add(Group(title));
            if (note.Length > 0)
            {
                var text = SecondaryText();
                text.Text = note;
                items.Add(text);
            }

            items.AddRange(rows.Select(row => new SettingsCard { Header = row.Keys, Content = new TextBlock { Text = row.Does, TextWrapping = TextWrapping.Wrap, MaxWidth = 360 } }));
        }

        return Page("Shortcuts", [.. items]);
    }
}
