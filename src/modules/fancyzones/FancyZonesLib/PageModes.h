#pragma once

#include <map>
#include <optional>
#include <string>

#include <common/SettingsAPI/settings_objects.h>

// Per-page arrange modes (v-next #1, "Scenes"): which arrangement a monitor's scroll page uses. The global arrange mode
// (fancyzones_arrangeMode + fancyzones_stageLayout) stays the default of every page that has no entry, so a settings file
// from before this existed behaves exactly as it did. Pure data and lookup; nothing reads it yet (the arbiter comes next).
namespace PageModes
{
    struct Mode
    {
        int arrange{}; // 0 dock, 1 stage (fancyzones_arrangeMode values)
        std::wstring layout; // stage layout name ("stage", "pair", "master"); empty for dock

        bool operator==(const Mode&) const = default;
    };

    // "<monitor key>#<page>": the monitor key without the virtual desktop suffix, as DockLayouts keys its trees
    inline std::wstring Key(const std::wstring& monitorKey, int page)
    {
        return monitorKey + L"#" + std::to_wstring(page);
    }

    class Table;
    inline json::JsonObject ToJson(const Table& table);

    class Table
    {
    public:
        // The mode of a page: its own entry, else the global default
        Mode Resolve(const std::wstring& monitorKey, int page, const Mode& global) const
        {
            if (const auto it = m_modes.find(Key(monitorKey, page)); it != m_modes.end())
            {
                return it->second;
            }

            return global;
        }

        bool HasEntry(const std::wstring& monitorKey, int page) const
        {
            return m_modes.contains(Key(monitorKey, page));
        }

        // An entry equal to the global default is no entry: the page keeps following the global mode
        void Set(const std::wstring& monitorKey, int page, const Mode& mode, const Mode& global)
        {
            if (mode == global)
            {
                m_modes.erase(Key(monitorKey, page));
            }
            else
            {
                m_modes[Key(monitorKey, page)] = mode;
            }
        }

        // An entry as the settings file has it, keyed "<monitor key>#<page>"
        void SetRaw(const std::wstring& key, const Mode& mode) { m_modes[key] = mode; }

        void Clear(const std::wstring& monitorKey, int page) { m_modes.erase(Key(monitorKey, page)); }
        size_t Size() const noexcept { return m_modes.size(); }
        const std::map<std::wstring, Mode>& Entries() const noexcept { return m_modes; }

    private:
        std::map<std::wstring, Mode> m_modes;
    };

    // The table after the mode chips of one monitor were clicked. changed, stage: a bit per page, set in stage for a page that
    // is now in Stage.
    inline Table WithPages(Table table, const std::wstring& monitorKey, unsigned changed, unsigned stage, const std::wstring& stageLayout, const Mode& global)
    {
        for (int page = 0; (changed >> page) != 0; page++)
        {
            if ((changed >> page) & 1u)
            {
                table.Set(monitorKey, page, (stage >> page) & 1u ? Mode{ 1, stageLayout } : Mode{ 0, L"" }, global);
            }
        }

        return table;
    }

    // The value of muntin_pageModes
    inline json::JsonObject ToJson(const Table& table)
    {
        json::JsonObject result;
        for (const auto& [key, mode] : table.Entries())
        {
            json::JsonObject entry;
            entry.SetNamedValue(L"mode", json::value(static_cast<double>(mode.arrange)));
            if (!mode.layout.empty())
            {
                entry.SetNamedValue(L"layout", json::value(mode.layout));
            }

            result.SetNamedValue(key, entry);
        }

        return result;
    }
}
