#pragma once

#include <algorithm>
#include <string>
#include <string_view>

// The app rules are the two newline separated lists in settings.json: apps that always float (fancyzones_excluded_apps)
// and apps whose detached windows are real windows (muntin_multiwindow_apps). These edit such a list as text.
namespace AppRules
{
    inline bool SameApp(std::wstring_view a, std::wstring_view b) noexcept
    {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](wchar_t x, wchar_t y) { return towupper(x) == towupper(y); });
    }

    // A packaged app lives in a folder named after its version (WindowsApps\Name_Version_Arch_Resource_Publisher): the version and
    // architecture are left out, so that a layout saved before an update still finds the app
    inline std::wstring Unversioned(std::wstring_view path)
    {
        constexpr std::wstring_view folder = L"\\WindowsApps\\";
        const auto found = path.find(folder);
        if (found == std::wstring_view::npos)
        {
            return std::wstring{ path };
        }

        const auto start = found + folder.size();
        const auto end = path.find(L'\\', start);
        const auto package = path.substr(start, end == std::wstring_view::npos ? end : end - start);
        const auto first = package.find(L'_');
        if (first == std::wstring_view::npos)
        {
            return std::wstring{ path };
        }

        return std::wstring{ path.substr(0, start + first) } + std::wstring{ package.substr(package.rfind(L'_')) } +
               std::wstring{ end == std::wstring_view::npos ? std::wstring_view{} : path.substr(end) };
    }

    // The same program at two paths
    inline bool SameProgram(std::wstring_view a, std::wstring_view b)
    {
        return SameApp(Unversioned(a), Unversioned(b));
    }

    // A process file name only: no folders, no separators, no wildcards
    inline bool IsValidApp(std::wstring_view app) noexcept
    {
        return !app.empty() && app.size() <= 260 && app.find_first_of(L"\\/:*?\"<>|\r\n") == std::wstring_view::npos && app.find_first_not_of(L' ') != std::wstring_view::npos;
    }

    template<typename F>
    inline void ForEachLine(const std::wstring& list, F&& each)
    {
        size_t start = 0;
        while (start <= list.size())
        {
            auto end = list.find_first_of(L"\r\n", start);
            if (end == std::wstring::npos)
            {
                end = list.size();
            }

            auto line = std::wstring_view{ list }.substr(start, end - start);
            while (!line.empty() && line.front() == L' ')
            {
                line.remove_prefix(1);
            }

            while (!line.empty() && line.back() == L' ')
            {
                line.remove_suffix(1);
            }

            if (!line.empty())
            {
                each(line);
            }

            start = end + 1;
        }
    }

    inline bool Contains(const std::wstring& list, std::wstring_view app)
    {
        bool found = false;
        ForEachLine(list, [&](std::wstring_view line) { found = found || SameApp(line, app); });
        return found;
    }

    // The list with app on it once. A list that has it already comes back unchanged.
    inline std::wstring Add(const std::wstring& list, std::wstring_view app)
    {
        if (Contains(list, app))
        {
            return list;
        }

        std::wstring result = list;
        while (!result.empty() && (result.back() == L'\n' || result.back() == L'\r'))
        {
            result.pop_back();
        }

        return (result.empty() ? L"" : result + L"\r\n") + std::wstring{ app };
    }

    // The list without app, in the same order
    inline std::wstring Remove(const std::wstring& list, std::wstring_view app)
    {
        std::wstring result;
        ForEachLine(list, [&](std::wstring_view line) {
            if (!SameApp(line, app))
            {
                result += (result.empty() ? L"" : L"\r\n") + std::wstring{ line };
            }
        });
        return result;
    }
}
