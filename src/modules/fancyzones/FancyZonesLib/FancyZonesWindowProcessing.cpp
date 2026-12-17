#include "pch.h"
#include "FancyZonesWindowProcessing.h"
#include "DecisionJournal.h"

#include <common/utils/process_path.h>

#include <FancyZonesLib/FancyZonesWindowProperties.h>
#include <FancyZonesLib/Settings.h>
#include <FancyZonesLib/VirtualDesktop.h>
#include <FancyZonesLib/WindowUtils.h>

namespace
{
    using FancyZonesWindowProcessing::ProcessabilityType;

    const wchar_t* VerdictName(ProcessabilityType type) noexcept
    {
        switch (type)
        {
        case ProcessabilityType::Processable: return L"Processable";
        case ProcessabilityType::SplashScreen: return L"SplashScreen";
        case ProcessabilityType::Minimized: return L"Minimized";
        case ProcessabilityType::ToolWindow: return L"ToolWindow";
        case ProcessabilityType::NotVisible: return L"NotVisible";
        case ProcessabilityType::NonRootWindow: return L"NonRootWindow";
        case ProcessabilityType::NonProcessablePopupWindow: return L"PopupWindow";
        case ProcessabilityType::ChildWindow: return L"OwnedWindow";
        case ProcessabilityType::Excluded: return L"Excluded";
        case ProcessabilityType::NotCurrentVirtualDesktop: return L"OtherDesktop";
        }

        return L"Unknown";
    }

    std::wstring ReasonFor(HWND window, ProcessabilityType type)
    {
        switch (type)
        {
        case ProcessabilityType::Processable:
            return FancyZonesWindowUtils::IsMultiWindowApp(window) ? L"multi-window app rule matched" : L"normal top-level window";
        case ProcessabilityType::ToolWindow: return L"WS_EX_TOOLWINDOW";
        case ProcessabilityType::NotVisible: return L"not WS_VISIBLE";
        case ProcessabilityType::NonRootWindow: return L"not a root window";
        case ProcessabilityType::NonProcessablePopupWindow: return L"popup without frame and caption";
        case ProcessabilityType::ChildWindow: return L"owned by a visible window (and not a multi-window app)";
        case ProcessabilityType::Minimized: return L"minimized";
        case ProcessabilityType::NotCurrentVirtualDesktop: return L"on another virtual desktop";
        case ProcessabilityType::Excluded:
        {
            std::wstring path = get_process_path_waiting_uwp(window);
            CharUpperBuffW(path.data(), static_cast<DWORD>(path.length()));
            return FancyZonesWindowUtils::IsExcludedByUser(window, path) ? L"excluded by a rule (always float)" : L"excluded by default (system window, splash, Explorer tab proxy)";
        }
        default: return L"";
        }
    }

    // Journals the verdict once per window and verdict: DefineWindowType is asked many times for the same window
    void Journal(HWND window, ProcessabilityType type)
    {
        const std::wstring verdict = VerdictName(type);
        auto& journal = DecisionJournal::instance();
        if (!journal.IsNew(reinterpret_cast<uint64_t>(window), verdict))
        {
            return;
        }

        DecisionJournal::Entry entry;
        entry.window = reinterpret_cast<uint64_t>(window);
        entry.tick = GetTickCount64();
        entry.verdict = verdict;
        entry.style = GetWindowLong(window, GWL_STYLE);
        entry.exStyle = GetWindowLong(window, GWL_EXSTYLE);
        entry.reason = ReasonFor(window, type);

        wchar_t text[256]{};
        GetClassNameW(window, text, ARRAYSIZE(text));
        entry.windowClass = text;
        text[0] = 0;
        GetWindowTextW(window, text, ARRAYSIZE(text));
        entry.title = text;
        const std::wstring path = get_process_path(window);
        const auto slash = path.find_last_of(L"\\/");
        entry.process = slash == std::wstring::npos ? path : path.substr(slash + 1);
        RECT rect{};
        if (GetWindowRect(window, &rect))
        {
            entry.width = rect.right - rect.left;
            entry.height = rect.bottom - rect.top;
        }

        journal.Add(std::move(entry));
    }

    ProcessabilityType Classify(HWND window) noexcept;
}

FancyZonesWindowProcessing::ProcessabilityType FancyZonesWindowProcessing::DefineWindowType(HWND window) noexcept
{
    const auto type = Classify(window);
    try
    {
        Journal(window, type);
    }
    catch (...)
    {
    }

    return type;
}

namespace
{
ProcessabilityType Classify(HWND window) noexcept
{
    const bool windowMinimized = IsIconic(window);
    if (windowMinimized)
    {
        return ProcessabilityType::Minimized;
    }

    auto style = GetWindowLong(window, GWL_STYLE);
    auto exStyle = GetWindowLong(window, GWL_EXSTYLE);

    if (!FancyZonesWindowUtils::HasStyle(style, WS_VISIBLE))
    {
        return ProcessabilityType::NotVisible;
    }

    // Apps listed in muntin_multiwindow_apps (Unreal Editor): their detached tabs and panels are owned, popup or tool windows, so the
    // owner, popup and tool-window rules are skipped for any window of such an app that is big enough to be a real one
    bool multiWindow = false;
    if (FancyZonesWindowUtils::IsMultiWindowApp(window))
    {
        RECT rect{};
        multiWindow = GetWindowRect(window, &rect) &&
                      rect.right - rect.left >= FancyZonesWindowUtils::MultiWindowMinWidth &&
                      rect.bottom - rect.top >= FancyZonesWindowUtils::MultiWindowMinHeight &&
                      !FancyZonesWindowUtils::HasStyle(exStyle, WS_EX_NOACTIVATE);
    }

    if (!multiWindow && FancyZonesWindowUtils::HasStyle(exStyle, WS_EX_TOOLWINDOW))
    {
        return ProcessabilityType::ToolWindow;
    }

    if (!FancyZonesWindowUtils::IsRoot(window))
    {
        // child windows such as buttons, combo boxes, etc.
        return ProcessabilityType::NonRootWindow;
    }

    bool isPopup = FancyZonesWindowUtils::HasStyle(style, WS_POPUP);
    bool hasThickFrame = FancyZonesWindowUtils::HasStyle(style, WS_THICKFRAME);
    bool hasCaption = FancyZonesWindowUtils::HasStyle(style, WS_CAPTION);
    bool hasMinimizeMaximizeButtons = FancyZonesWindowUtils::HasStyle(style, WS_MINIMIZEBOX) || FancyZonesWindowUtils::HasStyle(style, WS_MAXIMIZEBOX);
    if (!multiWindow && isPopup && !(hasThickFrame && (hasCaption || hasMinimizeMaximizeButtons)))
    {
        // popup windows we want to snap: e.g. Calculator, Telegram   
        // popup windows we don't want to snap: start menu, notification popup, tray window, etc.
        // WS_CAPTION, WS_MINIMIZEBOX, WS_MAXIMIZEBOX are used for filtering out menus,
        // e.g., in Edge "Running as admin" menu when creating a new PowerToys issue.
        return ProcessabilityType::NonProcessablePopupWindow;
    }

    // allow child windows
    auto hasOwner = FancyZonesWindowUtils::HasVisibleOwner(window);
    if (hasOwner && !multiWindow && !FancyZonesSettings::settings().allowSnapChildWindows)
    {
        return ProcessabilityType::ChildWindow;
    }

    if (FancyZonesWindowUtils::IsExcluded(window))
    {
        return ProcessabilityType::Excluded;
    }

    // Switch between virtual desktops results with posting same windows messages that also indicate
    // creation of new window. We need to check if window being processed is on currently active desktop.
    if (!VirtualDesktop::instance().IsWindowOnCurrentDesktop(window))
    {
        return ProcessabilityType::NotCurrentVirtualDesktop;
    }

    return ProcessabilityType::Processable;
}
}

bool FancyZonesWindowProcessing::IsProcessableAutomatically(HWND window) noexcept
{
    auto type = DefineWindowType(window);
    if (type != ProcessabilityType::Processable)
    {
        return false;
    }

    // Ignore windows launched by Workspaces
    if (FancyZonesWindowProperties::IsLaunchedByWorkspaces(window))
    {
        return false;
    }

    return true;
}

bool FancyZonesWindowProcessing::IsProcessableManually(HWND window) noexcept
{
    auto type = DefineWindowType(window);
    return type == ProcessabilityType::Processable;
}
