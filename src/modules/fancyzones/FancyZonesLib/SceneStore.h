#pragma once

#include <string>

#include <FancyZonesLib/ModuleConstants.h>
#include <FancyZonesLib/PageModes.h>
#include <FancyZonesLib/Scenes.h>

#include <common/SettingsAPI/settings_helpers.h>

// scenes.json, next to dock-layouts.json. A scene is a named layout (its dock trees stay in dock-layouts.json, with their launch commands)
// plus the arrange mode of each page of each monitor. `save` records both; `load` puts both back. A named layout that has no scene
// (made before scenes) loads as it always did and leaves the modes alone.
namespace SceneStore
{
    inline std::wstring FileName()
    {
        return PTSettingsHelper::get_module_save_folder_location(NonLocalizable::ModuleKey) + L"\\scenes.json";
    }

    inline Scenes::SceneMap Load()
    {
        const auto data = json::from_file(FileName());
        return data ? Scenes::FromJson(data.value()) : Scenes::SceneMap{};
    }

    // The first write keeps what dock-layouts.json held before scenes (the one release in which both formats are read)
    inline void KeepV0()
    {
        const auto folder = PTSettingsHelper::get_module_save_folder_location(NonLocalizable::ModuleKey);
        CopyFileW((folder + L"\\dock-layouts.json").c_str(), (folder + L"\\dock-layouts.v0.json").c_str(), TRUE); // Not over an earlier copy
    }

    inline bool Save(const Scenes::SceneMap& scenes)
    {
        KeepV0();
        const auto fileName = FileName();
        const auto temp = fileName + L".tmp";
        DeleteFileW(temp.c_str());
        json::to_file(temp, Scenes::ToJson(scenes));
        if (!json::from_file(temp) || !MoveFileExW(temp.c_str(), fileName.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            DeleteFileW(temp.c_str());
            return false;
        }

        return true;
    }

    // The page modes a scene asks for, as the table muntin_pageModes holds them: entries equal to the global default are left out.
    // perPage: some page differs from the global mode, so per-page modes must be on for the scene to look as it was saved.
    inline PageModes::Table ModesOf(const Scenes::Scene& scene, const PageModes::Mode& global, bool& perPage)
    {
        PageModes::Table table;
        perPage = false;
        for (const auto& [monitor, entry] : scene.monitors)
        {
            for (size_t page = 0; page < entry.pages.size(); page++)
            {
                const PageModes::Mode mode{ entry.pages[page].mode, entry.pages[page].layout };
                table.Set(monitor, static_cast<int>(page), mode, global);
                perPage = perPage || !(mode == global);
            }
        }

        return table;
    }
}
