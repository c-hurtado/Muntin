#pragma once

#include <Windows.h>

// disabling warning 4458 - declaration of 'identifier' hides class member
// to avoid warnings from GDI files - can't add winRT directory to external code
// in the Cpp.Build.props
#pragma warning(push)
#pragma warning(disable : 4458)
#include "gdiplus.h"
#pragma warning(pop)

#include <string>
#include <vector>

namespace FancyZonesWindowUtils
{
    bool IsWindowMaximized(HWND window) noexcept;
    bool HasVisibleOwner(HWND window) noexcept;
    bool IsRoot(HWND window) noexcept;
    
    constexpr bool HasStyle(LONG style, LONG styleToCheck) noexcept
    {
        return ((style & styleToCheck) == styleToCheck);
    }

    bool IsProcessOfWindowElevated(HWND window); // If HWND is already dead, we assume it wasn't elevated
    
    bool IsExcluded(HWND window);
    bool IsExcludedByUser(const HWND& hwnd, const std::wstring& processPath) noexcept;
    // The window's app is in muntin_multiwindow_apps (matched on the process path only, never the title). processPath: upper case.
    bool IsMultiWindowApp(const std::wstring& processPath) noexcept;
    bool IsMultiWindowApp(HWND window) noexcept;
    // The window is too small to be a real window of a multi-window app (a tooltip, a drop-down, a toolbar flyout)
    constexpr int MultiWindowMinWidth = 200;
    constexpr int MultiWindowMinHeight = 120;
    bool IsExcludedByDefault(const HWND& hwnd, const std::wstring& processPath) noexcept;

    void SwitchToWindow(HWND window) noexcept;
    void SizeWindowToRect(HWND window, RECT rect, BOOL snapZone = true) noexcept; // Parameter rect must be in screen coordinates (e.g. obtained from GetWindowRect)
    void SaveWindowSizeAndOrigin(HWND window) noexcept;
    void RestoreWindowSize(HWND window) noexcept;
    void RestoreWindowOrigin(HWND window) noexcept;
    void MakeWindowTransparent(HWND window);
    RECT AdjustRectForSizeWindowToRect(HWND window, RECT rect, HWND windowOfRect) noexcept; // Parameter rect is in windowOfRect coordinates

    void DisableRoundCorners(HWND window) noexcept;
    void ResetRoundCornersPreference(HWND window) noexcept;

    bool IsCursorTypeIndicatingSizeEvent();
}