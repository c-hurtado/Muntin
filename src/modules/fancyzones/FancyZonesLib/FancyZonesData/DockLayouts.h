#pragma once

#include <algorithm>
#include <map>
#include <optional>
#include <string>

#include <FancyZonesLib/DockTree.h>
#include <FancyZonesLib/FancyZonesDataTypes.h>
#include <FancyZonesLib/ModuleConstants.h>

#include <common/SettingsAPI/settings_helpers.h>

namespace NonLocalizable
{
    namespace DockLayoutsIds
    {
        const static wchar_t* WorkAreasID = L"work-areas";
        const static wchar_t* SlotsID = L"slots";
        const static wchar_t* NamedID = L"named";
        const static wchar_t* NamedPagesID = L"named-pages";
        const static wchar_t* AppID = L"app";
        const static wchar_t* LaunchID = L"launch";
        const static wchar_t* WindowID = L"window";
        const static wchar_t* ProcessID = L"process";
        const static wchar_t* SideBySideID = L"side-by-side";
        const static wchar_t* RatioID = L"ratio";
        const static wchar_t* FirstID = L"first";
        const static wchar_t* SecondID = L"second";
    }
}

namespace DockCommands
{
    // Muntin.exe save|load|delete <name> sends "<verb>\n<name>" to the running instance with WM_COPYDATA
    constexpr ULONG_PTR CopyDataId = 0x465A4443;
    // Class of the main window of the running instance. Not the class of stock FancyZones, which may run too.
    constexpr wchar_t WindowClassName[] = L"Muntin";

    // A layout name is also the name of a Start menu shortcut file, and shell arguments expand %
    inline bool IsValidName(const std::wstring& name) noexcept
    {
        static constexpr const wchar_t* reserved[] = { L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7", L"COM8", L"COM9", L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9" };
        return !name.empty() && name.size() <= 100 && name.back() != L'.' && name.back() != L' ' &&
               std::none_of(name.begin(), name.end(), [](wchar_t c) { return c < 0x20 || std::wstring_view{ L"\\/:*?\"<>|%" }.find(c) != std::wstring_view::npos; }) &&
               std::none_of(std::begin(reserved), std::end(reserved), [&](const wchar_t* device) { return _wcsicmp(name.c_str(), device) == 0; });
    }

    // Names are matched like the shortcut files they come with: ignoring case
    struct NameLess
    {
        bool operator()(const std::wstring& a, const std::wstring& b) const noexcept { return _wcsicmp(a.c_str(), b.c_str()) < 0; }
    };

    // A saved monitor key is "<id>_<instance>_<display number>_<serial>" (MonitorId::toString). Windows renumbers the
    // displays (DISPLAY2 becomes DISPLAY7) after restarts and driver resets, so a key of the same monitor may differ
    // in the number only, which stock FancyZones also ignores when it compares monitors.
    inline bool IsKeyOfMonitor(const std::wstring& key, const FancyZonesDataTypes::MonitorId& monitor)
    {
        const std::wstring prefix = monitor.deviceId.id + L"_" + monitor.deviceId.instanceId + L"_";
        const std::wstring suffix = L"_" + monitor.serialNumber;
        if (key.size() <= prefix.size() + suffix.size() || !key.starts_with(prefix) || !key.ends_with(suffix))
        {
            return false;
        }

        const std::wstring_view number = std::wstring_view{ key }.substr(prefix.size(), key.size() - prefix.size() - suffix.size());
        return std::all_of(number.begin(), number.end(), [](wchar_t c) { return (c >= L'0' && c <= L'9') || c == L'-'; });
    }

    // The entry saved for monitor: its exact key, else one that differs in the display number only
    template<typename Map>
    auto FindMonitor(Map& map, const FancyZonesDataTypes::MonitorId& monitor)
    {
        const auto exact = map.find(monitor.toString());
        return exact != map.end() ? exact : std::find_if(map.begin(), map.end(), [&](const auto& entry) { return IsKeyOfMonitor(entry.first, monitor); });
    }
}

// Dock layouts of every work area, and the layouts saved by hotkey or by name
class DockLayouts
{
public:
    static DockLayouts& instance();

    inline static std::wstring DockLayoutsFileName()
    {
        std::wstring saveFolderPath = PTSettingsHelper::get_module_save_folder_location(NonLocalizable::ModuleKey);
        return saveFolderPath + L"\\dock-layouts.json";
    }

    // Minimized, not visible, or on another virtual desktop: the window takes no space in its layout
    static bool IsHidden(HWND window) noexcept;
    // Drops the windows that don't exist anymore, keeping their slots for the app, and updates the hidden state of the rest
    static void Refresh(Dock::Tree& tree);

    Dock::Tree& Tree(const FancyZonesDataTypes::WorkAreaId& id);
    // key: WorkAreaId::toString(). For callers that ask often (the drag paths): the string costs more than the lookup.
    Dock::Tree& Tree(const std::wstring& key);
    // Removes the window from the layouts of all work areas, the ones of other virtual desktops included
    bool RemoveWindow(HWND window);
    // Moves the layouts saved under an old display number (DISPLAY2 -> DISPLAY7) to the key of the live monitor they belong to.
    // Keys of monitors that are not connected stay as they are. Returns the number of keys that moved.
    size_t RekeyMonitors(const std::vector<FancyZonesDataTypes::MonitorId>& live);
    // Drops the layouts of virtual desktops that don't exist anymore
    void SyncVirtualDesktops(const GUID& currentVirtualDesktop, const std::optional<std::vector<GUID>>& desktops);

    bool HasSlot(int key) const noexcept;
    void SaveSlot(int key, const Dock::Tree& tree);
    std::optional<Dock::Tree> Slot(int key) const;

    // A named layout holds a tree per monitor, keyed by MonitorId::toString(), whatever the virtual desktop
    bool HasNamed(const std::wstring& name) const noexcept;
    std::vector<std::wstring> NamedNames() const;
    // The name as it was saved: names are compared without case
    std::wstring StoredName(const std::wstring& name) const;
    bool DeleteNamed(const std::wstring& name);
    std::map<std::wstring, Dock::Tree> Named(const std::wstring& name) const;

    // The trees of pages 1 and up of a named layout, keyed by (MonitorId::toString(), page). Page 0 is in the tree of the monitor above.
    using PageTreeMap = std::map<std::pair<std::wstring, int>, Dock::Tree>;
    void SaveNamed(const std::wstring& name, std::map<std::wstring, Dock::Tree> trees, PageTreeMap pageTrees);
    PageTreeMap NamedPages(const std::wstring& name) const;
    // Every page of a work area with a layout, the current one included (clones); the page of the tree under "current" is the work area's page
    std::map<int, Dock::Tree> PageTrees(const FancyZonesDataTypes::WorkAreaId& id) const;
    // Puts a tree on a page of the work area: the current page's tree is replaced, another page's is kept for when the scroll gets there
    void SetPageTree(const FancyZonesDataTypes::WorkAreaId& id, int page, Dock::Tree tree);

    // Each scroll page of a work area has its own layout, kept only while Muntin runs. The saved layout is the one of page 0.
    void SwitchPage(const FancyZonesDataTypes::WorkAreaId& id, int page);
    int Page(const FancyZonesDataTypes::WorkAreaId& id) const;
    void SwitchPagesHome();

    void SaveData() const;

private:
    DockLayouts();
    ~DockLayouts() = default;

    void SwitchPage(const std::wstring& key, int page);

    std::map<std::wstring, Dock::Tree> m_trees;
    std::map<std::wstring, int> m_pages; // Current page of a work area, when it isn't 0
    std::map<std::pair<std::wstring, int>, Dock::Tree> m_pageTrees; // Layouts of the pages that aren't the current one
    std::map<int, Dock::Tree> m_slots;
    std::map<std::wstring, std::map<std::wstring, Dock::Tree>, DockCommands::NameLess> m_named;
    std::map<std::wstring, PageTreeMap, DockCommands::NameLess> m_namedPages;
};
