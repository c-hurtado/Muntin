#pragma once

#include <windows.h>

#include <cmath>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include <FancyZonesLib/DockTree.h>

// Placement undo (v-next #7): what the dock layouts and the moved windows looked like before a move, so that Win+Ctrl+Z can put
// them back. Kept in memory only: window handles mean nothing to another run.
namespace PlacementHistory
{
    constexpr size_t Limit = 20;

    struct Moved
    {
        HWND window{};
        RECT rect{};
        bool maximized{};
        WINDOWPLACEMENT placement{}; // For a maximized one: the size it restores to
    };

    struct Layout
    {
        std::wstring key; // Of the work area
        int page{};
        Dock::Tree tree;
    };

    struct Entry
    {
        std::vector<Moved> windows; // The windows the move was about: where they were, for those that were floating
        std::vector<Layout> layouts;
        std::vector<HWND> minimized; // Put out of the way by a loaded layout
        std::vector<HWND> paged; // The same, moved to another desktop page
        std::vector<HWND> broughtBack; // Taken from another page to fill a place of the layout
        std::vector<HWND> restored; // Un-minimized to fill one
        int stageScene{}; // Not 0: a loaded Stage scene, what it changed is kept under this number by FancyZones
        std::vector<HMONITOR> sceneMonitors; // Monitors a loaded Dock layout filled
        std::vector<HWND> arrived; // Docked by themselves since: not part of the move, so they keep their place in the layout
    };

    // The same splits and the same windows in them: a layout that putting back would not change
    inline bool SameShape(const Dock::Node* a, const Dock::Node* b) noexcept
    {
        if (!a || !b)
        {
            return a == b;
        }

        if (a->IsLeaf() || b->IsLeaf())
        {
            return a->IsLeaf() && b->IsLeaf() && a->window == b->window;
        }

        return a->sideBySide == b->sideBySide && std::abs(a->ratio - b->ratio) < 0.001f &&
               SameShape(a->first.get(), b->first.get()) && SameShape(a->second.get(), b->second.get());
    }

    // Takes out the windows that are gone. Collected first: taking one out can free other leaves of the tree.
    template<class Gone>
    void Prune(Dock::Tree& tree, const Gone& gone)
    {
        std::vector<HWND> windows;
        for (const auto leaf : tree.Leaves())
        {
            if (leaf->window && gone(leaf->window))
            {
                windows.push_back(leaf->window);
            }
        }

        for (const auto window : windows)
        {
            tree.Remove(window);
        }
    }

    class Stack
    {
    public:
        bool Empty() const noexcept { return m_entries.empty(); }
        size_t Size() const noexcept { return m_entries.size(); }

        void Push(Entry entry)
        {
            m_entries.push_back(std::move(entry));
            if (m_entries.size() > Limit)
            {
                m_entries.pop_front();
            }
        }

        void Arrived(HWND window)
        {
            for (auto& entry : m_entries)
            {
                entry.arrived.push_back(window);
            }
        }

        Entry* Top() noexcept { return m_entries.empty() ? nullptr : &m_entries.back(); }

        void DropTop() noexcept
        {
            if (!m_entries.empty())
            {
                m_entries.pop_back();
            }
        }

        // The newest entry that applies now, taken out. The newer ones that don't (another page, another desktop) stay.
        template<class Predicate>
        std::optional<Entry> TakeNewest(const Predicate& applies)
        {
            for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it)
            {
                if (applies(*it))
                {
                    Entry entry = std::move(*it);
                    m_entries.erase(std::next(it).base());
                    return entry;
                }
            }

            return std::nullopt;
        }

    private:
        std::deque<Entry> m_entries;
    };
}
