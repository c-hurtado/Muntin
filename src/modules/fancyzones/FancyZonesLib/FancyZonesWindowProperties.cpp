#include "pch.h"
#include "FancyZonesWindowProperties.h"


#include <common/logger/logger.h>
#include <common/utils/winapi_error.h>

#include <modules/Workspaces/WindowProperties/WorkspacesWindowPropertyUtils.h>

// Zoned window properties are not localized.
namespace ZonedWindowProperties
{

    const wchar_t PropertySortKeyWithinZone[] = L"FancyZones_TabSortKeyWithinZone";
}

void FancyZonesWindowProperties::StampMovedOnOpeningProperty(HWND window)
{
    ::SetPropW(window, ZonedWindowProperties::PropertyMovedOnOpening, reinterpret_cast<HANDLE>(1));
}

bool FancyZonesWindowProperties::RetrieveMovedOnOpeningProperty(HWND window)
{
    HANDLE handle = ::GetProp(window, ZonedWindowProperties::PropertyMovedOnOpening);
    return handle != nullptr;
}

std::optional<size_t> FancyZonesWindowProperties::GetTabSortKeyWithinZone(HWND window)
{
    auto rawTabSortKeyWithinZone = ::GetPropW(window, ZonedWindowProperties::PropertySortKeyWithinZone);
    if (rawTabSortKeyWithinZone == NULL)
    {
        return std::nullopt;
    }

    auto tabSortKeyWithinZone = reinterpret_cast<uint64_t>(rawTabSortKeyWithinZone) - 1;
    return tabSortKeyWithinZone;
}

void FancyZonesWindowProperties::SetTabSortKeyWithinZone(HWND window, std::optional<size_t> tabSortKeyWithinZone)
{
    if (!tabSortKeyWithinZone.has_value())
    {
        ::RemovePropW(window, ZonedWindowProperties::PropertySortKeyWithinZone);
    }
    else
    {
        auto rawTabSortKeyWithinZone = reinterpret_cast<HANDLE>(tabSortKeyWithinZone.value() + 1);
        ::SetPropW(window, ZonedWindowProperties::PropertySortKeyWithinZone, rawTabSortKeyWithinZone);
    }
}

bool FancyZonesWindowProperties::IsLaunchedByWorkspaces(HWND window)
{
    HANDLE handle = ::GetProp(window, WorkspacesWindowProperties::Properties::LaunchedByWorkspacesID);
    return handle != nullptr;
}
