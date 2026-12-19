#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Shift+Win+mouse wheel scrolls the windows of a monitor up and down a tall canvas, and they stay wherever
// the scroll stops, cut off by the edge of the monitor if need be. While it scrolls, live DWM thumbnails
// slide over the desktop and the real windows wait out of sight. A window that is fully off the monitor
// waits as a one pixel sliver under the taskbar: that keeps it on its monitor, so its DPI doesn't change.
// Every stretch of the canvas as tall as the monitor is a page with its own dock layout, in force while
// the monitor shows exactly that page.
class DesktopScroll
{
public:
    // Runs on the scroll thread. monitor: the monitor that now shows mostly that page. Null: everything is back on page 0.
    using PageChanged = std::function<void(HMONITOR monitor, int page)>;

    // Runs on the scroll thread, after the page change if there is one. A window was dragged in the overview to another page of
    // the monitor, or to the monitor named here; it is already there, what remains is its place in the layouts. over: the window
    // it was let go on, whose Stage slot it takes, or null. On a Stage page that can be a window of the page it came from.
    using Dropped = std::function<void(HWND window, HMONITOR monitor, HWND over)>;

    // Runs on the scroll thread, after the page change if there is one. Mode chips of the overview were clicked: a bit per page,
    // changed: the pages that differ from what was published, stage: what every page shows now.
    using ModesChosen = std::function<void(HMONITOR monitor, unsigned changed, unsigned stage)>;

    static constexpr int ChipPages = 16; // Pages that get a mode chip: the two masks travel in one LPARAM

    DesktopScroll(HINSTANCE instance, PageChanged pageChanged, Dropped dropped, ModesChosen modesChosen);
    // Brings every window back to its place
    ~DesktopScroll();

    // The pages of each monitor that are in Stage mode (a bit per page), which the mode chips show. None: all dock.
    static void PublishStagePages(std::map<HMONITOR, unsigned> pages) noexcept;

    // The scene in force, which a chip of the overview names. Empty: none.
    static void PublishScene(std::wstring name) noexcept;

    // Brings every window back to its place on the first page, and every monitor to the top of its canvas
    void ReturnAll() noexcept;

    // Scrolls to the next page (pages 1) or the one before (pages -1), with the window staying where it is on the monitor
    void CarryToPage(HMONITOR monitor, HWND window, int pages) noexcept;

    // Without scrolling: parks the windows on the page next to the one the monitor shows (away), or brings them to the one it shows.
    // Returns the ones that moved. Waits for the scroll thread, and does nothing while it scrolls.
    std::vector<HWND> MoveBetweenPages(HMONITOR monitor, const std::vector<HWND>& windows, bool away) noexcept;

    // The window that the last page change carried, if any, once
    HWND TakeLandedWindow() noexcept;

    // Brings back the windows that a run which didn't end cleanly left parked, as desktop-scroll.txt says, and deletes the file.
    // Needs no instance: the watchdog process calls it too.
    static void RecoverParkedFile() noexcept;

    // The scroll holds the window: nothing else may move it
    static bool IsParked(HWND window) noexcept;

    // The scroll holds some window (a return is still on its way)
    static bool AnyParked() noexcept;

    // A layout only works on a whole page: docking between two pages scrolls to the nearest one, which
    // puts the layout in force. window: the window that docked, if any, which goes along to that page.
    static void RestOnPage(HMONITOR monitor, HWND window) noexcept;

    // Top of a window moved just far enough to lie on the page
    static constexpr LONG IntoPage(LONG canvasTop, LONG windowHeight, LONG page, LONG pageHeight) noexcept
    {
        const LONG pageTop = page * pageHeight;
        return (std::max)(pageTop, (std::min)(canvasTop, pageTop + pageHeight - windowHeight));
    }

    // How far a turn of the wheel scrolls. Positive: down the canvas.
    static constexpr double WheelPixels(int delta, LONG pageHeight) noexcept
    {
        constexpr double pagesPerNotch = 1.0 / 6;

        return -delta / static_cast<double>(WHEEL_DELTA) * pagesPerNotch * pageHeight;
    }

    static constexpr double OverviewZoom = 0.5;

    // Height on the monitor of a point of the canvas, with the pages zoomed around the middle of the monitor
    // and apart by a gap that opens up with the zoom. At zoom 1 it is simply where the point is.
    static constexpr double OverviewY(double canvasY, double offset, double pageHeight, double page, double zoom) noexcept
    {
        constexpr double gapOfPage = 0.1;

        const double gap = gapOfPage * pageHeight * (1.0 - zoom) / (1.0 - OverviewZoom);
        return pageHeight / 2 + zoom * (canvasY - pageHeight / 2 - offset) + gap * (page - offset / pageHeight);
    }

    // Where a scroll comes to rest: where it stopped, or on a page when that is very close
    static double RestingOffset(double offset, double pageHeight) noexcept
    {
        constexpr double closeEnough = 0.03;

        const double page = std::round(offset / pageHeight) * pageHeight;
        return std::abs(offset - page) < closeEnough * pageHeight ? page : offset;
    }

    // The page a window belongs to: the one that holds its middle
    static LONG PageOf(LONG canvasTop, LONG windowHeight, LONG pageHeight) noexcept
    {
        return static_cast<LONG>(std::floor((static_cast<double>(canvasTop) + windowHeight / 2.0) / pageHeight));
    }

    // How far a monitor scrolls: to the last of maxPages pages, empty or not, or further to the page of a window left
    // below them when the limit was lowered
    static double ScrollLimit(LONG lowestBottom, LONG pageHeight, int maxPages) noexcept
    {
        const double pagesUsed = std::ceil(static_cast<double>(lowestBottom) / pageHeight);
        return (std::max)(maxPages - 1.0, pagesUsed - 1.0) * pageHeight;
    }

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
