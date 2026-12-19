#pragma once

#include <cwchar>
#include <map>
#include <string>
#include <vector>

#include <common/SettingsAPI/settings_helpers.h>
#include <common/SettingsAPI/settings_objects.h>

// Scenes (v-next #2): a named arrangement of the whole desktop. Per monitor, a list of pages; each page has its mode (dock or stage,
// with a Stage layout) and, for dock pages, the dock tree as the JSON DockLayouts writes it (kept opaque here: this file only moves it).
// scenes.json is versioned; the legacy named layouts of dock-layouts.json ("named": { name: { monitorKey: tree } }) migrate to
// scenes with one dock page per monitor. Pure data and JSON; nothing applies a scene yet.
namespace Scenes
{
    inline constexpr int Version = 1;

    struct Page
    {
        int mode{}; // 0 dock, 1 stage
        std::wstring layout; // Stage layout name; empty for dock
        bool hasTree{};
        json::JsonObject tree; // The dock tree, as DockLayouts writes it (dock pages)
        std::vector<std::wstring> apps; // The programs of a Stage page, master first
        bool hasCuts{};
        json::JsonObject cuts; // Its splits, as a fancyzones_stageMonitors entry
    };

    struct MonitorScene
    {
        std::vector<Page> pages; // page 0 first
    };

    // Names are compared without case, like the named layouts they come from
    struct NameLess
    {
        bool operator()(const std::wstring& a, const std::wstring& b) const noexcept { return _wcsicmp(a.c_str(), b.c_str()) < 0; }
    };

    struct Scene
    {
        std::map<std::wstring, MonitorScene> monitors; // by monitor key (MonitorId::toString())
    };

    using SceneMap = std::map<std::wstring, Scene, NameLess>;

    inline json::JsonObject ToJson(const SceneMap& scenes)
    {
        json::JsonObject all;
        for (const auto& [name, scene] : scenes)
        {
            json::JsonObject monitors;
            for (const auto& [key, monitor] : scene.monitors)
            {
                json::JsonArray pages;
                for (const auto& page : monitor.pages)
                {
                    json::JsonObject entry;
                    entry.SetNamedValue(L"mode", json::value(static_cast<double>(page.mode)));
                    if (!page.layout.empty())
                    {
                        entry.SetNamedValue(L"layout", json::value(page.layout));
                    }

                    if (page.hasTree)
                    {
                        entry.SetNamedValue(L"tree", page.tree);
                    }

                    if (!page.apps.empty())
                    {
                        json::JsonArray apps;
                        for (const auto& app : page.apps)
                        {
                            apps.Append(json::value(app));
                        }

                        entry.SetNamedValue(L"apps", apps);
                    }

                    if (page.hasCuts)
                    {
                        entry.SetNamedValue(L"cuts", page.cuts);
                    }

                    pages.Append(entry);
                }

                monitors.SetNamedValue(key, pages);
            }

            all.SetNamedValue(name, monitors);
        }

        json::JsonObject root;
        root.SetNamedValue(L"version", json::value(static_cast<double>(Version)));
        root.SetNamedValue(L"scenes", all);
        return root;
    }

    // A file of a newer version is read as far as it goes: unknown fields are ignored, bad entries skipped
    inline SceneMap FromJson(const json::JsonObject& root)
    {
        SceneMap result;
        if (!json::has(root, L"scenes", json::JsonValueType::Object))
        {
            return result;
        }

        for (const auto& scenePair : root.GetNamedObject(L"scenes"))
        {
            if (scenePair.Value().ValueType() != json::JsonValueType::Object)
            {
                continue;
            }

            Scene scene;
            for (const auto& monitorPair : scenePair.Value().GetObjectW())
            {
                if (monitorPair.Value().ValueType() != json::JsonValueType::Array)
                {
                    continue;
                }

                MonitorScene monitor;
                for (const auto& item : monitorPair.Value().GetArray())
                {
                    if (item.ValueType() != json::JsonValueType::Object)
                    {
                        continue;
                    }

                    const auto entry = item.GetObjectW();
                    Page page;
                    if (json::has(entry, L"mode", json::JsonValueType::Number))
                    {
                        page.mode = entry.GetNamedNumber(L"mode") >= 1 ? 1 : 0;
                    }

                    if (json::has(entry, L"layout", json::JsonValueType::String))
                    {
                        page.layout = entry.GetNamedString(L"layout").c_str();
                    }

                    if (json::has(entry, L"tree", json::JsonValueType::Object))
                    {
                        page.tree = entry.GetNamedObject(L"tree");
                        page.hasTree = true;
                    }

                    if (json::has(entry, L"apps", json::JsonValueType::Array))
                    {
                        for (const auto& app : entry.GetNamedArray(L"apps"))
                        {
                            if (app.ValueType() == json::JsonValueType::String)
                            {
                                page.apps.push_back(app.GetString().c_str());
                            }
                        }
                    }

                    if (json::has(entry, L"cuts", json::JsonValueType::Object))
                    {
                        page.cuts = entry.GetNamedObject(L"cuts");
                        page.hasCuts = true;
                    }

                    monitor.pages.push_back(std::move(page));
                }

                if (!monitor.pages.empty())
                {
                    scene.monitors[monitorPair.Key().c_str()] = std::move(monitor);
                }
            }

            if (!scene.monitors.empty())
            {
                result[scenePair.Key().c_str()] = std::move(scene);
            }
        }

        return result;
    }

    // The "named" object of dock-layouts.json: { name: { monitorKey: tree } }. Each tree becomes the one dock page of its monitor.
    inline SceneMap FromLegacyNamed(const json::JsonObject& named)
    {
        SceneMap result;
        for (const auto& namePair : named)
        {
            if (namePair.Value().ValueType() != json::JsonValueType::Object)
            {
                continue;
            }

            Scene scene;
            for (const auto& monitorPair : namePair.Value().GetObjectW())
            {
                if (monitorPair.Value().ValueType() != json::JsonValueType::Object)
                {
                    continue;
                }

                Page page;
                page.tree = monitorPair.Value().GetObjectW();
                page.hasTree = true;
                scene.monitors[monitorPair.Key().c_str()].pages.push_back(std::move(page));
            }

            if (!scene.monitors.empty())
            {
                result[namePair.Key().c_str()] = std::move(scene);
            }
        }

        return result;
    }
}
