#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include <FancyZonesLib/DesktopScroll.h>

// Interactive overview (v-next #3), the part that can be proved without a screen: where the overview draws a window, which window or
// page is under a point, with the same arithmetic as the drawing in DesktopScroll.cpp (DesktopScroll::OverviewY). All values are
// physical pixels of the virtual screen, which is what a low-level mouse hook reports in a per-monitor DPI aware process, so a
// 100% monitor next to a 150% one needs no scaling here.
namespace OverviewHit
{
    // One monitor's overview at an instant
    struct View
    {
        RECT screen{}; // The monitor's work area in virtual screen pixels
        double offset{}; // Scroll offset in canvas pixels (page * screen height at rest)
        double zoom{ 1.0 }; // 1 = no overview, DesktopScroll::OverviewZoom = fully open
    };

    // A window as the canvas holds it: canvasTop is relative to the screen top, left is a screen x
    struct Thumb
    {
        HWND window{};
        LONG canvasTop{};
        LONG left{};
        LONG width{};
        LONG height{};
    };

    inline LONG ScreenHeight(const View& view) noexcept { return view.screen.bottom - view.screen.top; }

    inline double MiddleX(const View& view) noexcept { return (static_cast<double>(view.screen.left) + view.screen.right) / 2; }

    // Where DesktopScroll.cpp draws the thumbnail of this window (screen pixels)
    inline RECT Place(const View& view, const Thumb& thumb) noexcept
    {
        const LONG height = ScreenHeight(view);
        const double page = DesktopScroll::PageOf(thumb.canvasTop, thumb.height, height);
        const LONG top = std::lround(view.screen.top + DesktopScroll::OverviewY(thumb.canvasTop, view.offset, height, page, view.zoom));
        const LONG left = std::lround(MiddleX(view) + (thumb.left - MiddleX(view)) * view.zoom);
        return { left, top, left + std::lround(thumb.width * view.zoom), top + std::lround(thumb.height * view.zoom) };
    }

    // The window under the point: the last of the list that contains it (drawn last, so on top), or null. except: the window
    // being dragged, to find what it is held over.
    inline HWND WindowAt(const View& view, const std::vector<Thumb>& thumbs, POINT point, HWND except = nullptr) noexcept
    {
        HWND found = nullptr;
        for (const auto& thumb : thumbs)
        {
            const RECT place = Place(view, thumb);
            if (thumb.window != except && PtInRect(&place, point))
            {
                found = thumb.window;
            }
        }

        return found;
    }

    // The screen band of one page: the page's top and bottom edges as the overview draws them
    inline RECT PageBand(const View& view, int page) noexcept
    {
        const LONG height = ScreenHeight(view);
        const double top = view.screen.top + DesktopScroll::OverviewY(static_cast<double>(page) * height, view.offset, height, page, view.zoom);
        const double bottom = view.screen.top + DesktopScroll::OverviewY(static_cast<double>(page + 1) * height, view.offset, height, page, view.zoom);
        return { view.screen.left, std::lround(top), view.screen.right, std::lround(bottom) };
    }

    // The page a point belongs to: the one whose band contains it, or in the gap between two the nearer one. -1 outside the monitor.
    inline int PageAt(const View& view, POINT point, int pages) noexcept
    {
        if (pages <= 0 || point.x < view.screen.left || point.x >= view.screen.right)
        {
            return -1;
        }

        int best = -1;
        double bestDistance = (std::numeric_limits<double>::max)();
        for (int page = 0; page < pages; page++)
        {
            const RECT band = PageBand(view, page);
            const double distance = point.y < band.top ? band.top - point.y : point.y > band.bottom ? point.y - band.bottom : 0.0;
            if (distance < bestDistance)
            {
                bestDistance = distance;
                best = page;
            }
        }

        // Far from every page (above the first or below the last by more than a page): no drop target
        return bestDistance <= ScreenHeight(view) * 0.25 ? best : -1;
    }

    // The mode chip of a page: inside the top-left corner of the page as drawn (width, height, inset: pixels of this monitor)
    inline RECT ChipRect(const View& view, int page, LONG width, LONG height, LONG inset) noexcept
    {
        const LONG left = std::lround(MiddleX(view) + (view.screen.left - MiddleX(view)) * view.zoom) + inset;
        const LONG top = PageBand(view, page).top + inset;
        return { left, top, left + width, top + height };
    }

    // A chip is a window of its own, which nothing clips: it shows only while it lies whole inside the overview (bounds), so it
    // never reaches a monitor above or a taskbar
    inline bool ChipShown(const RECT& chip, const RECT& bounds) noexcept
    {
        return chip.left >= bounds.left && chip.top >= bounds.top && chip.right <= bounds.right && chip.bottom <= bounds.bottom;
    }

    // The page whose chip is under the point, or -1
    inline int ChipAt(const View& view, POINT point, int pages, LONG width, LONG height, LONG inset) noexcept
    {
        for (int page = 0; page < pages; page++)
        {
            const RECT chip = ChipRect(view, page, width, height, inset);
            if (PtInRect(&chip, point))
            {
                return page;
            }
        }

        return -1;
    }

    // A press that moved this far is a drag, not a click (cx, cy: the system's drag box, SM_CXDRAG and SM_CYDRAG)
    inline bool IsDrag(POINT from, POINT to, int cx, int cy) noexcept
    {
        return std::abs(to.x - from.x) > cx || std::abs(to.y - from.y) > cy;
    }

    // The page a window dragged from sourcePage lands on when let go at the point; -1: nothing moves
    inline int DropPage(const View& view, POINT point, int pages, int sourcePage) noexcept
    {
        const int page = PageAt(view, point, pages);
        return page == sourcePage ? -1 : page;
    }

    // Which monitor a point is on, of several overviews (cross-monitor drops); -1 when none
    inline int ViewAt(const std::vector<View>& views, POINT point) noexcept
    {
        for (size_t i = 0; i < views.size(); i++)
        {
            if (PtInRect(&views[i].screen, point))
            {
                return static_cast<int>(i);
            }
        }

        return -1;
    }
}
