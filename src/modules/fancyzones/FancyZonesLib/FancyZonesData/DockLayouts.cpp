#include "../pch.h"
#include "DockLayouts.h"

#include <algorithm>
#include <set>

#include <common/logger/logger.h>
#include <common/utils/json.h>
#include <common/utils/process_path.h>
#include <common/utils/winapi_error.h>

namespace JsonUtils
{
    DWORD ProcessIdOf(HWND window) noexcept
    {
        DWORD processId = 0;
        GetWindowThreadProcessId(window, &processId);
        return processId;
    }

    json::JsonObject ToJson(const Dock::Node& node)
    {
        json::JsonObject result{};
        if (node.IsLeaf())
        {
            result.SetNamedValue(NonLocalizable::DockLayoutsIds::AppID, json::value(node.app));
            result.SetNamedValue(NonLocalizable::DockLayoutsIds::WindowID, json::value(static_cast<double>(reinterpret_cast<intptr_t>(node.window))));
            result.SetNamedValue(NonLocalizable::DockLayoutsIds::ProcessID, json::value(static_cast<double>(node.window ? ProcessIdOf(node.window) : 0)));
            if (!node.launch.empty())
            {
                result.SetNamedValue(NonLocalizable::DockLayoutsIds::LaunchID, json::value(node.launch));
            }
        }
        else
        {
            result.SetNamedValue(NonLocalizable::DockLayoutsIds::SideBySideID, json::value(node.sideBySide));
            result.SetNamedValue(NonLocalizable::DockLayoutsIds::RatioID, json::value(node.ratio));
            result.SetNamedValue(NonLocalizable::DockLayoutsIds::FirstID, ToJson(*node.first));
            result.SetNamedValue(NonLocalizable::DockLayoutsIds::SecondID, ToJson(*node.second));
        }

        return result;
    }

    // Throws winrt::hresult_error or std::exception on malformed data
    std::unique_ptr<Dock::Node> NodeFromJson(const json::JsonObject& json, int depth = 0)
    {
        // The tree is walked recursively everywhere: a layout nested deeper than any screen can show is not loaded
        if (depth > 32)
        {
            throw std::invalid_argument("depth");
        }

        auto node = std::make_unique<Dock::Node>();
        if (json.HasKey(NonLocalizable::DockLayoutsIds::FirstID))
        {
            node->sideBySide = json.GetNamedBoolean(NonLocalizable::DockLayoutsIds::SideBySideID);
            node->ratio = std::clamp(static_cast<float>(json.GetNamedNumber(NonLocalizable::DockLayoutsIds::RatioID)), 0.1f, 0.9f);
            node->first = NodeFromJson(json.GetNamedObject(NonLocalizable::DockLayoutsIds::FirstID), depth + 1);
            node->second = NodeFromJson(json.GetNamedObject(NonLocalizable::DockLayoutsIds::SecondID), depth + 1);
        }
        else
        {
            node->app = json.GetNamedString(NonLocalizable::DockLayoutsIds::AppID).c_str();
            node->launch = json.GetNamedString(NonLocalizable::DockLayoutsIds::LaunchID, L"").c_str();

            // Handle values are reused: the handle is the saved window only when it still belongs to the same process
            const double handle = json.GetNamedNumber(NonLocalizable::DockLayoutsIds::WindowID);
            const double process = json.GetNamedNumber(NonLocalizable::DockLayoutsIds::ProcessID, 0);
            if (handle > 0 && handle <= MAXUINT32 && process > 0 && process <= MAXUINT32)
            {
                const auto window = reinterpret_cast<HWND>(static_cast<intptr_t>(handle));
                if (IsWindow(window) && ProcessIdOf(window) == static_cast<DWORD>(process))
                {
                    node->window = window;
                }
            }
        }

        return node;
    }

    template<typename TKey, typename TKeyToString>
    json::JsonObject ToJson(const std::map<TKey, Dock::Tree>& trees, TKeyToString&& keyToString)
    {
        json::JsonObject result{};
        for (const auto& [key, tree] : trees)
        {
            if (tree.root)
            {
                result.SetNamedValue(keyToString(key), ToJson(*tree.root));
            }
        }

        return result;
    }

    // Calls add(key, tree) for every valid entry of the section. A malformed entry is skipped, the others are kept.
    template<typename TAdd>
    void ReadTrees(const json::JsonObject& data, const wchar_t* sectionId, TAdd&& add)
    {
        if (!json::has(data, sectionId))
        {
            return;
        }

        for (const auto& entry : data.GetNamedObject(sectionId))
        {
            try
            {
                Dock::Tree tree;
                tree.root = NodeFromJson(entry.Value().GetObjectW());
                add(std::wstring{ entry.Key() }, std::move(tree));
            }
            catch (const winrt::hresult_error& e)
            {
                Logger::error(L"Parsing dock-layouts error in {}: {}", sectionId, e.message());
            }
            catch (const std::exception&)
            {
                Logger::error(L"Parsing dock-layouts error in {}: invalid key", sectionId);
            }
        }
    }
}

DockLayouts::DockLayouts()
{
    const auto data = json::from_file(DockLayoutsFileName());
    if (!data)
    {
        return;
    }

    JsonUtils::ReadTrees(data.value(), NonLocalizable::DockLayoutsIds::WorkAreasID, [&](const std::wstring& key, Dock::Tree tree) {
        Refresh(tree);
        m_trees[key] = std::move(tree);
    });

    JsonUtils::ReadTrees(data.value(), NonLocalizable::DockLayoutsIds::SlotsID, [&](const std::wstring& key, Dock::Tree tree) {
        size_t parsed = 0;
        const int slot = std::stoi(key, &parsed);
        if (parsed != key.size())
        {
            throw std::invalid_argument("slot key");
        }

        m_slots[slot] = std::move(tree);
    });

    if (json::has(data.value(), NonLocalizable::DockLayoutsIds::NamedID))
    {
        const auto named = data->GetNamedObject(NonLocalizable::DockLayoutsIds::NamedID);
        for (const auto& entry : named)
        {
            const std::wstring name{ entry.Key() };
            if (entry.Value().ValueType() == json::JsonValueType::Object)
            {
                m_named[name]; // A Stage scene docks nothing: its name stays all the same
            }

            JsonUtils::ReadTrees(named, name.c_str(), [&](const std::wstring& key, Dock::Tree tree) {
                m_named[name][key] = std::move(tree);
            });
        }
    }

    // { name: { monitorKey: { "1": tree, "2": tree } } }
    if (json::has(data.value(), NonLocalizable::DockLayoutsIds::NamedPagesID))
    {
        const auto namedPages = data->GetNamedObject(NonLocalizable::DockLayoutsIds::NamedPagesID);
        for (const auto& nameEntry : namedPages)
        {
            if (nameEntry.Value().ValueType() != json::JsonValueType::Object)
            {
                continue;
            }

            const std::wstring name{ nameEntry.Key() };
            const auto monitors = nameEntry.Value().GetObjectW();
            for (const auto& monitorEntry : monitors)
            {
                if (monitorEntry.Value().ValueType() != json::JsonValueType::Object)
                {
                    continue;
                }

                const std::wstring monitorKey{ monitorEntry.Key() };
                JsonUtils::ReadTrees(monitors, monitorKey.c_str(), [&](const std::wstring& pageKey, Dock::Tree tree) {
                    size_t parsed = 0;
                    const int page = std::stoi(pageKey, &parsed);
                    if (parsed != pageKey.size() || page < 1 || page > 64)
                    {
                        throw std::invalid_argument("page key");
                    }

                    m_namedPages[name][{ monitorKey, page }] = std::move(tree);
                });
            }
        }
    }
}

DockLayouts& DockLayouts::instance()
{
    static DockLayouts self;
    return self;
}

bool DockLayouts::IsHidden(HWND window) noexcept
{
    // A window on another virtual desktop is cloaked by the shell
    int cloaked = 0;
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return IsIconic(window) || !IsWindowVisible(window) || (cloaked & DWM_CLOAKED_SHELL) != 0;
}

void DockLayouts::Refresh(Dock::Tree& tree)
{
    for (auto leaf : tree.Leaves())
    {
        leaf->placedAt = 0;
        if (!leaf->window)
        {
            continue;
        }

        if (!IsWindow(leaf->window) || GetAncestor(leaf->window, GA_ROOT) != leaf->window || get_process_path(leaf->window) != leaf->app)
        {
            leaf->window = nullptr;
            leaf->hidden = false;
        }
        else
        {
            leaf->hidden = IsHidden(leaf->window);
        }
    }
}

Dock::Tree& DockLayouts::Tree(const FancyZonesDataTypes::WorkAreaId& id)
{
    return Tree(id.toString());
}

Dock::Tree& DockLayouts::Tree(const std::wstring& key)
{
    return m_trees[key];
}

size_t DockLayouts::RekeyMonitors(const std::vector<FancyZonesDataTypes::MonitorId>& live)
{
    // A work area key is "<monitor key>_<virtual desktop id>", the id being 38 characters
    constexpr size_t desktopSuffix = 39;
    const auto newKey = [&](const std::wstring& key) -> std::optional<std::wstring> {
        if (key.size() <= desktopSuffix)
        {
            return std::nullopt;
        }

        const std::wstring monitorKey = key.substr(0, key.size() - desktopSuffix);
        for (const auto& monitor : live)
        {
            if (monitorKey == monitor.toString())
            {
                return std::nullopt; // Already current
            }
        }

        for (const auto& monitor : live)
        {
            if (DockCommands::IsKeyOfMonitor(monitorKey, monitor))
            {
                return monitor.toString() + key.substr(key.size() - desktopSuffix);
            }
        }

        return std::nullopt;
    };

    // One decision per work area key, for all three maps together: a key whose live target already holds a layout stays as it is
    // (orphaned), so a page and its trees never end up split between the old and the new key. A target with no windows is free.
    std::set<std::wstring> blocked;
    const auto decide = [&](const std::wstring& key) {
        if (const auto target = newKey(key); target && !blocked.contains(key))
        {
            if (const auto it = m_trees.find(*target); it != m_trees.end())
            {
                if (!it->second.Leaves().empty())
                {
                    blocked.insert(key);
                }
                else
                {
                    m_trees.erase(it); // A stray empty tree (a lookup made it) must not hold the real layout back
                }
            }
        }
    };
    for (const auto& [key, _] : m_trees)
    {
        decide(key);
    }

    for (const auto& [key, _] : m_pages)
    {
        decide(key);
    }

    for (const auto& [key, _] : m_pageTrees)
    {
        decide(key.first);
    }

    size_t moved = 0;
    const auto rekey = [&](auto& map, auto keyOf, auto withKey) {
        std::vector<std::pair<typename std::decay_t<decltype(map)>::key_type, std::wstring>> renames;
        for (const auto& entry : map)
        {
            const auto key = keyOf(entry.first);
            if (blocked.contains(key))
            {
                continue;
            }

            if (auto target = newKey(key))
            {
                renames.emplace_back(entry.first, std::move(*target));
            }
        }

        for (auto& [from, to] : renames)
        {
            const auto to_key = withKey(from, to);
            if (map.contains(to_key))
            {
                continue; // The same page of the same key twice: keep the live one
            }

            auto node = map.extract(from);
            node.key() = to_key;
            map.insert(std::move(node));
            ++moved;
        }
    };

    rekey(m_trees, [](const std::wstring& k) { return k; }, [](const std::wstring&, const std::wstring& to) { return to; });
    rekey(m_pages, [](const std::wstring& k) { return k; }, [](const std::wstring&, const std::wstring& to) { return to; });
    rekey(m_pageTrees, [](const std::pair<std::wstring, int>& k) { return k.first; },
          [](const std::pair<std::wstring, int>& from, const std::wstring& to) { return std::make_pair(to, from.second); });

    if (moved != 0)
    {
        Logger::info(L"Re-keyed {} dock layouts to the current monitor numbers", moved);
        SaveData();
    }

    return moved;
}

bool DockLayouts::RemoveWindow(HWND window)
{
    bool removed = false;
    for (auto& [_, tree] : m_trees)
    {
        removed |= tree.Remove(window);
    }

    for (auto& [_, tree] : m_pageTrees)
    {
        removed |= tree.Remove(window);
    }

    if (removed)
    {
        SaveData();
    }

    return removed;
}

bool DockLayouts::HasSlot(int key) const noexcept
{
    return m_slots.contains(key);
}

void DockLayouts::SaveSlot(int key, const Dock::Tree& tree)
{
    m_slots[key] = tree.Clone();
    SaveData();
}

std::optional<Dock::Tree> DockLayouts::Slot(int key) const
{
    auto iter = m_slots.find(key);
    if (iter == m_slots.end())
    {
        return std::nullopt;
    }

    auto tree = iter->second.Clone();
    Refresh(tree);
    return tree;
}

bool DockLayouts::HasNamed(const std::wstring& name) const noexcept
{
    return m_named.contains(name);
}

std::vector<std::wstring> DockLayouts::NamedNames() const
{
    std::vector<std::wstring> names;
    for (const auto& [name, _] : m_named)
    {
        names.push_back(name);
    }

    return names;
}

std::wstring DockLayouts::StoredName(const std::wstring& name) const
{
    const auto found = m_named.find(name);
    return found != m_named.end() ? found->first : name;
}

void DockLayouts::SaveNamed(const std::wstring& name, std::map<std::wstring, Dock::Tree> trees, PageTreeMap pageTrees)
{
    m_named[name] = std::move(trees);
    if (pageTrees.empty())
    {
        m_namedPages.erase(name);
    }
    else
    {
        m_namedPages[name] = std::move(pageTrees);
    }

    SaveData();
}

DockLayouts::PageTreeMap DockLayouts::NamedPages(const std::wstring& name) const
{
    PageTreeMap result;
    if (const auto iter = m_namedPages.find(name); iter != m_namedPages.end())
    {
        for (const auto& [key, tree] : iter->second)
        {
            auto copy = tree.Clone();
            Refresh(copy); // Saved window handles are only kept for the windows that are still the same
            result[key] = std::move(copy);
        }
    }

    return result;
}

std::map<int, Dock::Tree> DockLayouts::PageTrees(const FancyZonesDataTypes::WorkAreaId& id) const
{
    const auto key = id.toString();
    std::map<int, Dock::Tree> result;
    if (const auto current = m_trees.find(key); current != m_trees.end() && current->second.root)
    {
        result[Page(id)] = current->second.Clone();
    }

    for (const auto& [pageKey, tree] : m_pageTrees)
    {
        if (pageKey.first == key && tree.root)
        {
            result[pageKey.second] = tree.Clone();
        }
    }

    return result;
}

void DockLayouts::SetPageTree(const FancyZonesDataTypes::WorkAreaId& id, int page, Dock::Tree tree)
{
    const auto key = id.toString();
    if (page == Page(id))
    {
        m_trees[key] = std::move(tree);
    }
    else
    {
        m_pageTrees[{ key, page }] = std::move(tree);
    }
}

bool DockLayouts::DeleteNamed(const std::wstring& name)
{
    const bool hadPages = m_namedPages.erase(name) != 0;
    if (m_named.erase(name) == 0)
    {
        if (hadPages)
        {
            SaveData();
        }

        return false;
    }

    SaveData();
    return true;
}

std::map<std::wstring, Dock::Tree> DockLayouts::Named(const std::wstring& name) const
{
    std::map<std::wstring, Dock::Tree> result;
    if (const auto iter = m_named.find(name); iter != m_named.end())
    {
        for (const auto& [key, tree] : iter->second)
        {
            auto copy = tree.Clone();
            Refresh(copy);
            result[key] = std::move(copy);
        }
    }

    return result;
}

int DockLayouts::Page(const FancyZonesDataTypes::WorkAreaId& id) const
{
    const auto page = m_pages.find(id.toString());
    return page != m_pages.end() ? page->second : 0;
}

void DockLayouts::SwitchPage(const FancyZonesDataTypes::WorkAreaId& id, int page)
{
    SwitchPage(id.toString(), page);
}

void DockLayouts::SwitchPage(const std::wstring& key, int page)
{
    const auto current = m_pages.find(key);
    const int from = current != m_pages.end() ? current->second : 0;
    if (from == page)
    {
        return;
    }

    m_pageTrees[{ key, from }] = std::move(m_trees[key]);
    const auto next = m_pageTrees.find({ key, page });
    m_trees[key] = next != m_pageTrees.end() ? std::move(next->second) : Dock::Tree{};
    if (next != m_pageTrees.end())
    {
        m_pageTrees.erase(next);
    }

    m_pages[key] = page;
    Refresh(m_trees[key]); // Minimizing and restoring don't reach the layouts of other pages
}

void DockLayouts::SwitchPagesHome()
{
    const auto pages = m_pages;
    for (const auto& [key, _] : pages)
    {
        SwitchPage(key, 0);
    }

    m_pages.clear();
    m_pageTrees.clear();
}

void DockLayouts::SaveData() const
{
    std::map<std::wstring, Dock::Tree> homeTrees;
    for (const auto& [id, tree] : m_trees)
    {
        const auto page = m_pages.find(id);
        const auto home = page != m_pages.end() && page->second != 0 ? m_pageTrees.find({ id, 0 }) : m_pageTrees.end();
        homeTrees[id] = (home != m_pageTrees.end() ? home->second : tree).Clone();
    }

    json::JsonObject root{};
    root.SetNamedValue(NonLocalizable::DockLayoutsIds::WorkAreasID, JsonUtils::ToJson(homeTrees, [](const std::wstring& id) { return id; }));
    root.SetNamedValue(NonLocalizable::DockLayoutsIds::SlotsID, JsonUtils::ToJson(m_slots, [](int key) { return std::to_wstring(key); }));

    json::JsonObject named{};
    for (const auto& [name, trees] : m_named)
    {
        named.SetNamedValue(name, JsonUtils::ToJson(trees, [](const std::wstring& key) { return key; }));
    }

    root.SetNamedValue(NonLocalizable::DockLayoutsIds::NamedID, named);

    json::JsonObject namedPages{};
    for (const auto& [name, pageTrees] : m_namedPages)
    {
        std::map<std::wstring, std::map<std::wstring, Dock::Tree>> byMonitor; // Only for the shape of the JSON; the trees are cloned
        for (const auto& [key, tree] : pageTrees)
        {
            byMonitor[key.first][std::to_wstring(key.second)] = tree.Clone();
        }

        json::JsonObject monitors{};
        for (const auto& [monitorKey, trees] : byMonitor)
        {
            monitors.SetNamedValue(monitorKey, JsonUtils::ToJson(trees, [](const std::wstring& page) { return page; }));
        }

        namedPages.SetNamedValue(name, monitors);
    }

    root.SetNamedValue(NonLocalizable::DockLayoutsIds::NamedPagesID, namedPages);

    // Written aside and swapped in, so that a crash while writing doesn't lose the layouts
    const auto fileName = DockLayoutsFileName();
    const auto tempFileName = fileName + L".tmp";
    DeleteFileW(tempFileName.c_str());
    json::to_file(tempFileName, root);

    // to_file doesn't report a failed write: only a file that reads back replaces the good one
    if (!json::from_file(tempFileName) || !MoveFileExW(tempFileName.c_str(), fileName.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        Logger::error(L"Saving dock-layouts failed: {}", get_last_error_or_default(GetLastError()));
        DeleteFileW(tempFileName.c_str());
    }
}

void DockLayouts::SyncVirtualDesktops(const GUID& currentVirtualDesktop, const std::optional<std::vector<GUID>>& desktops)
{
    // Without the list of desktops there is no telling which ones are gone
    if (!desktops || desktops->empty())
    {
        return;
    }

    // Keys end with the id of the virtual desktop, see WorkAreaId::toString
    const auto isOnDesktop = [](const std::wstring& key, const GUID& desktop) {
        wchar_t id[39]{};
        return StringFromGUID2(desktop, id, ARRAYSIZE(id)) != 0 && key.ends_with(id);
    };

    const auto erased = std::erase_if(m_trees, [&](const auto& entry) {
        return !isOnDesktop(entry.first, currentVirtualDesktop) && !isOnDesktop(entry.first, GUID_NULL) &&
               std::none_of(desktops->begin(), desktops->end(), [&](const GUID& desktop) { return isOnDesktop(entry.first, desktop); });
    });

    if (erased != 0)
    {
        Logger::info(L"Dropped {} dock layouts of virtual desktops that are gone", erased);
        SaveData();
    }
}
