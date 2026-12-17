#pragma once

#include <map>
#include <optional>
#include <string>
#include <unordered_set>

#include <common/SettingsAPI/settings_helpers.h>
#include <common/SettingsAPI/settings_objects.h>

#include <FancyZonesLib/ModuleConstants.h>
#include <FancyZonesLib/PageModes.h>
#include <FancyZonesLib/SettingsConstants.h>

// Stage mode: what one monitor overrides of the global stagePairCut / stageMasterCut / stageRows. A field that is not set follows the global value.
struct StageMonitorValues
{
    std::optional<int> pairCut; // thousandths, 150 .. 850
    std::optional<int> masterCut;
    std::optional<std::wstring> rows;
    std::optional<int> stripCut; // strip tile width as thousandths of the usable width, 100 .. 400 (per monitor only, no global value)

    bool Empty() const noexcept { return !pairCut && !masterCut && !rows && !stripCut; }
    // The set fields of change replace the ones here; the others stay
    void Overlay(const StageMonitorValues& change)
    {
        if (change.pairCut)
        {
            pairCut = change.pairCut;
        }

        if (change.masterCut)
        {
            masterCut = change.masterCut;
        }

        if (change.rows)
        {
            rows = change.rows;
        }

        if (change.stripCut)
        {
            stripCut = change.stripCut;
        }
    }

    bool operator==(const StageMonitorValues&) const = default;
};

// A JSON number as an int in [lo, hi]: huge values clamp to the nearest limit, NaN to lo (a bare static_cast<int> of those is undefined)
inline int ClampJsonNumber(double value, int lo, int hi) noexcept
{
    if (!(value >= lo))
    {
        return lo;
    }

    return value > hi ? hi : static_cast<int>(value);
}

class SettingsObserver;
class FileWatcher;

enum struct OverlappingZonesAlgorithm : int
{
    Smallest = 0,
    Largest = 1,
    Positional = 2,
    ClosestCenter = 3,
    EnumElements = 4, // number of elements in the enum, not counting this
};

enum struct LayoutNameLabelPlacement : int
{
    TopLeft = 0,
    TopCenter = 1,
    TopRight = 2,
    Center = 3,
    BottomLeft = 4,
    BottomCenter = 5,
    BottomRight = 6,
    EnumElements = 7, // number of elements in the enum, not counting this
};

// in reality, this file needs to be kept in sync currently with src/settings-ui/Settings.UI.Library/FZConfigProperties.cs
constexpr int MaxDesktopScrollPages = 4;

struct Settings
{
    // The values specified here are the defaults.
    bool shiftDrag = true;
    bool mouseSwitch = false;
    bool mouseMiddleClickSpanningMultipleZones = false;
    bool mouseWheelLayoutSwitch = false;
    bool displayOrWorkAreaChange_moveWindows = true;
    bool zoneSetChange_flashZones = false;
    bool zoneSetChange_moveWindows = false;
    bool overrideSnapHotkeys = false;
    bool moveWindowAcrossMonitors = false;
    bool moveWindowsBasedOnPosition = false;
    bool appLastZone_moveWindows = false;
    bool openWindowOnActiveMonitor = false;
    bool restoreSize = false;
    bool quickLayoutSwitch = true;
    bool flashZonesOnQuickSwitch = true;
    bool use_cursorpos_editor_startupscreen = true;
    bool showZonesOnAllMonitors = false;
    bool spanZonesAcrossMonitors = false;
    bool makeDraggedWindowTransparent = true;
    bool systemTheme = true;
    bool showZoneNumber = true;
    bool allowSnapChildWindows = false;
    bool disableRoundCorners = false;
    std::wstring zoneColor = L"#AACDFF";
    std::wstring zoneBorderColor = L"#FFFFFF";
    std::wstring zoneHighlightColor = L"#008CFF";
    std::wstring zoneNumberColor = L"#000000";
    int zoneHighlightOpacity = 50;
    bool dockCaptionButtons = true; // < > buttons next to the caption buttons of the docked windows
    bool dockAutoTile = false; // New windows dock by themselves, splitting the focused docked window
    bool dockAnimation = true; // Windows moved with Shift+Win+arrows spring to their new places
    int dockMotionCurve = 0; // How windows move: 0 spring, 1 ease (one 1-cos curve, no overshoot)
    bool dockAnticipation = false; // A small pull back before the move
    bool stageAnimatePromote = false; // Promoting a window out of the Stage strip glides (needs Animations)
    int stagePromoteStyle = 1; // How: 0 grow from the strip tile, 1 crossfade (default)
    int stageMoveStyle = 0; // How a window moves between docked slots: 0 slide, 1 crossfade
    int stageStripRadius = 12; // Corner radius of the Stage strip tiles in pixels, 0 .. 40
    bool dockMiddleClickExpand = true; // A middle click on a title bar expands its window into the empty space
    bool perPageModes = false; // Each scroll page of a monitor has its own arrange mode (pageModes); off: the global mode rules every page
    PageModes::Table pageModes;
    bool desktopScrollOverview = false; // Scrolling the desktop zooms out to the pages, and ends on a page
    int desktopScrollPages = 2; // Pages each monitor scrolls through, the first included, at most MaxDesktopScrollPages. 1: no scrolling.
    bool dockEdgeSnap = true; // A window dragged to the left or right edge docks there without Shift, like Windows snap
    int dockEdgeSnapBand = 12; // Pixels from that edge within which it docks
    int arrangeMode = 1; // 0: dock-by-drag, 1: stage (see Arrange.h). The default of a fresh install only: see ArrangeFallback.
    std::wstring stageLayout = L"stage"; // stage, pair or master. The same.
    int stagePairCut = 500; // Where the pair layout's vertical edge sits, in thousandths of its span
    int stageMasterCut = 600; // The same for the master layout
    std::wstring stageRows = L""; // Master layout: height shares of the stack, in thousandths, comma separated. Empty: equal heights.
    // Per monitor cut and rows of stage mode, keyed by StageConfig::MonitorKey. A monitor without an entry uses the three values above.
    std::map<std::wstring, StageMonitorValues> stageMonitors;
    int dockGap = 8; // Pixels left between docked windows
    int dockMarginLeft = 0; // Pixels kept free between docked windows and each work area edge
    int dockMarginTop = 0;
    int dockMarginRight = 0;
    int dockMarginBottom = 0;
    int dockEdgeBand = 48; // Pixels from a work area edge within which a window docks against the whole work area
    int dockWindowEdgePercent = 30; // Share of a docked window, from each of its edges, within which a window docks against it
    bool layoutNameLabelEnabled = true;
    LayoutNameLabelPlacement layoutNameLabelPlacement = LayoutNameLabelPlacement::TopCenter;
    std::wstring layoutNameLabelTextColor = L"#FFFFFF";
    std::wstring layoutNameLabelBackgroundColor = L"#262626";
    int layoutNameLabelFontSize = 36;
    int layoutNameLabelPadding = 12;
    int layoutNameLabelDuration = 1500; // milliseconds
    OverlappingZonesAlgorithm overlappingZonesAlgorithm = OverlappingZonesAlgorithm::Smallest;
    PowerToysSettings::HotkeyObject editorHotkey = PowerToysSettings::HotkeyObject::from_settings(true, false, false, true, VK_OEM_3);
    bool windowSwitching = false; // Win+PgUp/PgDn cycled windows between zones; Muntin has none
    PowerToysSettings::HotkeyObject nextTabHotkey = PowerToysSettings::HotkeyObject::from_settings(true, false, false, false, VK_NEXT);
    PowerToysSettings::HotkeyObject prevTabHotkey = PowerToysSettings::HotkeyObject::from_settings(true, false, false, false, VK_PRIOR);
    bool monitorRotation = false;
    PowerToysSettings::HotkeyObject monitorRotationHotkey = PowerToysSettings::HotkeyObject::from_settings(false, false, true, false, 'X');
    std::wstring excludedApps = L"";
    std::vector<std::wstring> excludedAppsArray;
    std::wstring multiWindowApps = L"";
    std::vector<std::wstring> multiWindowAppsArray; // upper case
};

// The arrange mode and Stage layout when settings.json does not give them. A fresh install (no settings.json) starts in Stage with
// the stage layout, the defaults in Settings. A settings.json that is there without them, or that can't be read, is an install
// from before Stage was the default: Dock, and the master layout.
struct ArrangeFallback
{
    int arrangeMode;
    const wchar_t* stageLayout;

    static constexpr ArrangeFallback For(bool fileExists) noexcept
    {
        return fileExists ? ArrangeFallback{ 0, L"master" } : ArrangeFallback{ 1, L"stage" };
    }
};

class FancyZonesSettings
{
public:
    static FancyZonesSettings& instance();
    static inline const Settings& settings()
    {
        return instance().m_settings;
    }

    inline static std::wstring GetSettingsFileName()
    {
        std::wstring saveFolderPath = PTSettingsHelper::get_module_save_folder_location(NonLocalizable::ModuleKey);
#if defined(UNIT_TESTS)
        return saveFolderPath + L"\\test-settings.json";
#else
        return saveFolderPath + L"\\settings.json";
#endif
    }

#if defined(UNIT_TESTS)
    inline void SetSettings(const Settings& settings)
    {
        m_settings = settings;
    }

    // The next LoadSettings is the first of the process again (fresh install or not is decided there)
    inline void ForgetLoaded() noexcept
    {
        m_loaded = false;
    }
#endif

    void AddObserver(SettingsObserver& observer);
    void RemoveObserver(SettingsObserver& observer);

    void LoadSettings();

    // Writes one setting to the settings file, keeping the others. id: one of the names in SettingsConstants.h.
    // False when the file is there but can't be read: it is left as it is.
    static bool SaveValue(const wchar_t* id, const json::JsonValue& value, const std::wstring& file = GetSettingsFileName());
    static bool SaveValue(json::JsonObject settings, const wchar_t* id, const json::JsonValue& value, const std::wstring& file); // settings: what was read from file
    // Several settings in one read and one write, so the file watcher never sees some of them changed and not the others. False as SaveValue.
    static bool SaveValues(const std::vector<std::pair<const wchar_t*, json::JsonValue>>& values, const std::wstring& file = GetSettingsFileName());

    // The stage monitor entries of a settings "properties" object (the "fancyzones_stageMonitors" value); bad entries and fields are skipped
    static std::map<std::wstring, StageMonitorValues> ParseStageMonitors(const json::JsonObject& monitors);
    // The "muntin_pageModes" value; bad entries are skipped
    static PageModes::Table ParsePageModes(const json::JsonObject& modes);
    static json::JsonObject StageMonitorJson(const StageMonitorValues& values);
    // Writes the set fields of change into the entry of one monitor, keeping the other fields and monitors of the file. False as SaveValue.
    static bool SaveStageMonitor(const std::wstring& key, const StageMonitorValues& change, const std::wstring& file = GetSettingsFileName());

private:
    FancyZonesSettings();
    ~FancyZonesSettings() = default;

    Settings m_settings;
    bool m_loaded{}; // LoadSettings ran once: a file that can't be read from then on keeps what was loaded
    std::unique_ptr<FileWatcher> m_settingsFileWatcher;
    std::unordered_set<SettingsObserver*> m_observers;

    static bool Write(json::JsonObject settings, const std::vector<std::pair<const wchar_t*, json::JsonValue>>& values, const std::wstring& file);

    void SetArrange(int mode, const std::wstring& layout);
    void SetBoolFlag(const PowerToysSettings::PowerToyValues& values, const wchar_t* id, SettingId notificationId, bool& out);

    void NotifyObservers(SettingId id) const;
};
