#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>

// A ring of the decisions Muntin made about windows: taken in, skipped, and why. Read by `Muntin why` and by the
// settings app, so that "why isn't this window tiled?" is answered without reading the log.
class DecisionJournal
{
public:
    struct Entry
    {
        uint64_t window{};
        unsigned long long tick{}; // GetTickCount64 when the verdict was first seen
        std::wstring process;
        std::wstring windowClass;
        std::wstring title;
        std::wstring verdict; // "Processable", "ToolWindow", "Excluded", ...
        std::wstring reason; // What decided it: a rule, a default, a style
        long style{};
        long exStyle{};
        int width{};
        int height{};
    };

    static constexpr size_t Capacity = 300;

    static DecisionJournal& instance()
    {
        static DecisionJournal journal;
        return journal;
    }

    // True when this is news: the window has no entry yet, or its verdict changed. The caller then builds the entry.
    bool IsNew(uint64_t window, const std::wstring& verdict)
    {
        std::lock_guard lock(m_mutex);
        const auto last = m_last.find(window);
        return last == m_last.end() || last->second != verdict;
    }

    void Add(Entry entry)
    {
        std::lock_guard lock(m_mutex);
        m_last[entry.window] = entry.verdict;
        m_entries.push_back(std::move(entry));
        while (m_entries.size() > Capacity)
        {
            m_entries.pop_front();
        }

        if (m_last.size() > Capacity * 4)
        {
            m_last.clear(); // Windows come and go: forgetting only means a verdict is logged once more
        }
    }

    std::deque<Entry> Entries() const
    {
        std::lock_guard lock(m_mutex);
        return m_entries;
    }

    // {"entries":[{"window":..,"process":"..",...}], newest last
    std::wstring ToJson() const
    {
        std::wstring out = L"{\"entries\":[";
        bool first = true;
        for (const auto& e : Entries())
        {
            out += first ? L"\n" : L",\n";
            first = false;
            out += L"{\"window\":" + std::to_wstring(e.window) + L",\"tick\":" + std::to_wstring(e.tick) + L",\"process\":\"" + Escape(e.process) +
                   L"\",\"class\":\"" + Escape(e.windowClass) + L"\",\"title\":\"" + Escape(e.title) + L"\",\"verdict\":\"" + Escape(e.verdict) +
                   L"\",\"reason\":\"" + Escape(e.reason) + L"\",\"style\":" + std::to_wstring(e.style) + L",\"exStyle\":" + std::to_wstring(e.exStyle) +
                   L",\"width\":" + std::to_wstring(e.width) + L",\"height\":" + std::to_wstring(e.height) + L"}";
        }

        return out + (first ? L"]}" : L"\n]}");
    }

    static std::wstring Escape(const std::wstring& text)
    {
        std::wstring out;
        for (const wchar_t c : text)
        {
            switch (c)
            {
            case L'"': out += L"\\\""; break;
            case L'\\': out += L"\\\\"; break;
            case L'\n': out += L"\\n"; break;
            case L'\r': break;
            case L'\t': out += L"\\t"; break;
            default:
                if (c < 0x20)
                {
                    out += L' ';
                }
                else
                {
                    out += c;
                }
            }
        }

        return out;
    }

private:
    mutable std::mutex m_mutex;
    std::deque<Entry> m_entries;
    std::unordered_map<uint64_t, std::wstring> m_last;
};
