#include "pch.h"
#include "DesktopScroll.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <vector>

#include <dwmapi.h>

#include <common/SettingsAPI/settings_helpers.h>
#include <common/logger/logger.h>
#include <common/utils/elevation.h>

#include <FancyZonesLib/Arrange.h>
#include <FancyZonesLib/DockMotion.h>
#include <FancyZonesLib/ModuleConstants.h>
#include <FancyZonesLib/OverviewHit.h>
#include <FancyZonesLib/Settings.h>
#include <FancyZonesLib/WindowUtils.h>

namespace
{
    constexpr wchar_t WindowClassName[] = L"MuntinDesktopScroll";
    constexpr wchar_t BorderClassName[] = L"MuntinDesktopScrollBorder";
    constexpr wchar_t ShadeClassName[] = L"MuntinDesktopScrollShade";
    constexpr wchar_t ChipClassName[] = L"MuntinDesktopScrollChip";

    constexpr UINT WM_SCROLL_WHEEL = WM_APP + 1; // wparam: wheel delta, lparam: cursor
    constexpr UINT WM_SCROLL_FOLLOW = WM_APP + 2; // wparam: the window that became the foreground window
    constexpr UINT WM_SCROLL_RETURN_ALL = WM_APP + 3;
    constexpr UINT WM_SCROLL_CARRY_DOWN = WM_APP + 6; // wparam: the monitor, lparam: the window
    constexpr UINT WM_SCROLL_CARRY_UP = WM_APP + 7;
    constexpr UINT WM_SCROLL_MOVE_PAGES = WM_APP + 8; // Sent, lparam: a PageMove
    constexpr UINT WM_SCROLL_REST_ON_PAGE = WM_APP + 5; // wparam: the monitor, lparam: the window that docked

    constexpr ULONGLONG SettleMillis = 300; // The wheel stopped: the real windows take over from the thumbnails
    constexpr double EasePerFrame = 0.3; // Going to the page of a window
    constexpr double GlidePerFrame = 0.1; // Under the wheel: the windows keep gliding after the last notch
    constexpr double ZoomPerFrame = 0.2;
    constexpr double OverviewClickZoom = 0.9; // The overview is open enough to be clicked: before that a click goes to the windows
    constexpr ULONGLONG SwallowUpMillis = 5000; // A swallowed click's button-up is swallowed too, if it comes within this
    constexpr double ArrivedPixels = 1.0;
    constexpr double ArrivedZoom = 0.002;
    constexpr LONG BorderPixels = 2;
    constexpr double BorderMargin = 16; // Between the border and the windows, with the overview fully open
    constexpr double BorderOpacity = 51; // Of 255, with the overview fully open
    constexpr LONG BorderRadius = 24;
    constexpr double ShadeOpacity = 90; // Of 255, with the overview fully open: darkens the desktop around the border
    constexpr int ChipWidth = 72; // At 96 DPI, as the next two
    constexpr int ChipHeight = 28;
    constexpr int ChipInset = 8;
    constexpr ULONGLONG LandMillis = 150; // A window that doesn't respond by then arrives when it can
    constexpr BYTE MaskKey = 0xE8; // Unassigned. A key between Win down and Win up stops Win from opening Start.

    struct Entry
    {
        HWND window{};
        LONG left{};
        LONG canvasTop{}; // Top of the window with the scroll at 0
        LONG width{};
        LONG height{};
        RECT normal{}; // The rect a maximized window restores to
        bool maximized{}; // Maximized when the monitor shows it in its place, plain and as large otherwise
        LONG maximizedTop{};
        LONG parkedTop{}; // Top of the window while it is parked
        bool parked{};
    };

    struct Screen
    {
        LONG top{};
        LONG height{};
        double offset{};
        int page{};
        std::vector<Entry> entries; // Bottom of the z-order first
    };

    struct Thumbnail
    {
        HTHUMBNAIL id{};
        const Entry* entry{};
        RECT drawn{}; // DWM is only told what changed: each update is a call into it
        bool inSight{};
    };

    struct PageMove
    {
        HMONITOR monitor{};
        const std::vector<HWND>* windows{};
        bool away{};
        std::vector<HWND> moved;
    };

    // Read by the main thread, which must not move these windows
    std::mutex parkedLock;
    std::set<HWND> parkedWindows;

    std::mutex stagePagesLock;
    std::map<HMONITOR, unsigned> publishedStagePages;
    std::wstring publishedScene; // Under stagePagesLock too: both are what the chips show

    std::wstring ParkedFileName()
    {
        return PTSettingsHelper::get_module_save_folder_location(NonLocalizable::ModuleKey) + L"\\desktop-scroll.txt";
    }

    // The accent color of the Windows theme
    COLORREF AccentColor() noexcept
    {
        DWORD color{};
        DWORD size = sizeof(color);
        const auto result = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", RRF_RT_REG_DWORD, nullptr, &color, &size);
        return result == ERROR_SUCCESS ? color & 0xFFFFFF : RGB(255, 255, 255);
    }

    HFONT ChipFont(HWND window) noexcept
    {
        return CreateFontW(-MulDiv(14, GetDpiForWindow(window), USER_DEFAULT_SCREEN_DPI), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    }

    // A chip of the overview: its window text on a dark ground, or on the accent color when GWLP_USERDATA is set
    LRESULT CALLBACK ChipProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept
    {
        if (message != WM_PAINT)
        {
            return DefWindowProcW(window, message, wparam, lparam);
        }

        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(window, &paint);
        RECT rect{};
        GetClientRect(window, &rect);
        const bool accented = GetWindowLongPtrW(window, GWLP_USERDATA) != 0;
        const COLORREF back = accented ? AccentColor() : RGB(32, 32, 32);
        const HBRUSH brush = CreateSolidBrush(back);
        FillRect(dc, &rect, brush);
        DeleteObject(brush);

        const HFONT font = ChipFont(window);
        const auto previous = SelectObject(dc, font);
        const bool light = GetRValue(back) * 299 + GetGValue(back) * 587 + GetBValue(back) * 114 > 150 * 1000;
        SetTextColor(dc, light ? RGB(0, 0, 0) : RGB(255, 255, 255));
        SetBkMode(dc, TRANSPARENT);
        wchar_t text[512]{};
        InternalGetWindowText(window, text, ARRAYSIZE(text));
        DrawTextW(dc, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, previous);
        DeleteObject(font);
        EndPaint(window, &paint);
        return 0;
    }

    void ShowModeOnChip(HWND chip, bool stage) noexcept
    {
        SetWindowLongPtrW(chip, GWLP_USERDATA, stage);
        SetWindowTextW(chip, stage ? L"Stage" : L"Dock");
        InvalidateRect(chip, nullptr, FALSE);
    }

    bool IsDown(int key) noexcept
    {
        return (GetAsyncKeyState(key) & 0x8000) != 0;
    }

    // Puts the window at this height. Hidden: keeps the window out of sight, inside the width of the monitor,
    // so that no part of it reaches a monitor next to it.
    void Place(const Entry& entry, LONG top) noexcept
    {
        constexpr UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS;

        if (IsIconic(entry.window))
        {
            // Minimized while it was parked: moving it wouldn't change where it comes back
            RECT rect{ entry.left, top, entry.left + entry.width, top + entry.height };
            MONITORINFO info{ .cbSize = sizeof(MONITORINFO) };
            WINDOWPLACEMENT placement{ .length = sizeof(WINDOWPLACEMENT) };
            if (GetMonitorInfoW(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), &info) && GetWindowPlacement(entry.window, &placement))
            {
                placement.rcNormalPosition = rect;
                OffsetRect(&placement.rcNormalPosition, info.rcMonitor.left - info.rcWork.left, info.rcMonitor.top - info.rcWork.top);
                placement.flags |= WPF_ASYNCWINDOWPLACEMENT;
                SetWindowPlacement(entry.window, &placement);
            }
        }
        else if (entry.maximized && top == entry.maximizedTop)
        {
            const auto& r = entry.normal;
            SetWindowPos(entry.window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, flags);
            ShowWindowAsync(entry.window, SW_SHOWMAXIMIZED);
        }
        else if (entry.maximized)
        {
            if (IsZoomed(entry.window))
            {
                ShowWindowAsync(entry.window, SW_SHOWNOACTIVATE);
            }

            SetWindowPos(entry.window, nullptr, entry.left, top, entry.width, entry.height, flags);
        }
        else
        {
            SetWindowPos(entry.window, nullptr, entry.left, top, entry.width, entry.height, flags);
        }
    }

    void Hide(const Entry& entry, const RECT& monitor) noexcept
    {
        Entry parking = entry;
        parking.width = (std::min)(entry.width, monitor.right - monitor.left); // Maximized windows are wider than the monitor
        parking.left = (std::max)(monitor.left, (std::min)(entry.left, monitor.right - parking.width));
        parking.maximizedTop = entry.parkedTop - 1; // Never the maximized place
        Place(parking, entry.parkedTop);
    }

    // Back on the first page, or wherever a monitor is, if its monitor is gone
    void Return(const Entry& entry, const Screen& screen) noexcept
    {
        constexpr LONG reachable = 64; // Of the title bar, above the bottom of the work area

        Entry home = entry;
        home.canvasTop = entry.canvasTop - DesktopScroll::PageOf(entry.canvasTop - screen.top, entry.height, screen.height) * screen.height;
        RECT rect{ home.left, home.canvasTop, home.left + home.width, home.canvasTop + home.height };
        if (!MonitorFromRect(&rect, MONITOR_DEFAULTTONULL))
        {
            MONITORINFO primary{ .cbSize = sizeof(MONITORINFO) };
            GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &primary);
            OffsetRect(&home.normal, primary.rcWork.left - home.normal.left, primary.rcWork.top - home.normal.top);
            home.left = primary.rcWork.left;
            home.canvasTop = primary.rcWork.top;
            rect = { home.left, home.canvasTop, home.left + home.width, home.canvasTop + home.height };
        }

        MONITORINFO info{ .cbSize = sizeof(MONITORINFO) };
        if (GetMonitorInfoW(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), &info))
        {
            home.canvasTop = (std::max)(info.rcWork.top, (std::min)(home.canvasTop, info.rcWork.bottom - reachable));
        }

        home.maximizedTop = home.canvasTop; // Maximized is how it goes back, wherever it was scrolled to
        Place(home, home.canvasTop);
    }

    bool IsScrollable(HWND window, HMONITOR monitor) noexcept
    {
        constexpr LONG_PTR skippedStyles = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;

        if (!IsWindowVisible(window))
        {
            return false;
        }

        DWORD process{};
        GetWindowThreadProcessId(window, &process);
        int cloaked{};
        DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));

        // InternalGetWindowText sends no message, so a hung app can't block this
        wchar_t title[2]{};
        wchar_t className[32]{};
        GetClassNameW(window, className, ARRAYSIZE(className));
        return process != GetCurrentProcessId() && !IsIconic(window) && !cloaked &&
               (GetWindowLongPtrW(window, GWL_EXSTYLE) & skippedStyles) == 0 &&
               InternalGetWindowText(window, title, ARRAYSIZE(title)) > 0 &&
               wcscmp(className, L"Progman") != 0 && wcscmp(className, L"WorkerW") != 0 &&
               MonitorFromWindow(window, MONITOR_DEFAULTTONULL) == monitor &&
               (is_process_elevated() || !IsProcessOfWindowElevated(window)); // These can't be moved from here
    }

    std::vector<HWND> TopLevelWindows()
    {
        std::vector<HWND> windows;
        EnumWindows([](HWND window, LPARAM param) {
            reinterpret_cast<std::vector<HWND>*>(param)->push_back(window);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&windows));
        std::reverse(windows.begin(), windows.end());
        return windows;
    }
}

struct DesktopScroll::Impl
{
    static inline Impl* self{};

    HINSTANCE instance{};
    PageChanged pageChanged;
    Dropped windowDropped;
    ModesChosen modesChosen;
    HWND window{};
    std::thread thread;
    std::atomic<DWORD> threadId{}; // The destructor ends the message loop through it, whatever became of the window
    HHOOK mouseHook{};
    HWINEVENTHOOK foregroundHook{};
    std::map<HMONITOR, Screen> screens;

    bool scrolling{};
    bool returnPending{};
    bool settleNow{};
    // Interactive overview: only touched on the scroll thread (the hook runs on it, through Pump)
    bool overviewOpen{};
    OverviewHit::View hitView{};
    std::vector<OverviewHit::Thumb> hitThumbs;
    RECT hitWork{}; // Only this part of the monitor is covered by the overview: the taskbar keeps its clicks
    int hitPages{};
    std::vector<HWND> chips; // One per page, while the overview is open
    SIZE chipSize{};
    LONG chipInset{};
    unsigned stagePages{}; // What the chips show
    RECT sceneRect{}; // The scene chip, which only shows: a click on it does nothing. Empty without one.
    int clickedPage{ -1 }; // Where the click in the overview goes
    HWND clickedWindow{}; // And the window it picked, if any
    bool swallowUp{}; // The click's button-up is not delivered either
    ULONGLONG swallowedAt{}; // 0: the button of a cancelled drag is still held, its up is swallowed however late it comes
    // A press on a thumbnail: a click when let go where it was, else a drag of that window
    HWND pressed{};
    POINT pressPoint{};
    int pressPage{};
    bool released{};
    POINT releasePoint{};
    bool dragging{};
    bool steering{}; // The wheel drives this scroll: others have a destination
    HWND followed{}; // The scroll goes to the page of this window, which came to the foreground
    HWND pendingFollow{}; // Came to the foreground during a scroll: the next one goes there
    HWND docked{}; // Goes to the page the scroll rests on, instead of staying where it was dropped
    HWND carried{}; // Stays where it is on the monitor while the pages scroll past
    std::atomic<HWND> landedRider{}; // Reached its page, for the page change to pick up
    HMONITOR pendingRest{}; // Asked for during a scroll
    HWND pendingRestWindow{};
    HMONITOR scrolledMonitor{};
    double target{};
    ULONGLONG lastWheel{};

    void Run(std::promise<void>& ready) noexcept
    {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        self = this;
        threadId = GetCurrentThreadId();

        WNDCLASSEXW wcex{};
        wcex.cbSize = sizeof(WNDCLASSEX);
        wcex.lpfnWndProc = WndProc;
        wcex.hInstance = instance;
        wcex.lpszClassName = WindowClassName;
        RegisterClassExW(&wcex);

        WNDCLASSEXW borderClass{};
        borderClass.cbSize = sizeof(WNDCLASSEX);
        borderClass.lpfnWndProc = DefWindowProcW;
        borderClass.hInstance = instance;
        borderClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
        borderClass.lpszClassName = BorderClassName;
        RegisterClassExW(&borderClass);

        WNDCLASSEXW shadeClass = borderClass;
        shadeClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        shadeClass.lpszClassName = ShadeClassName;
        RegisterClassExW(&shadeClass);

        WNDCLASSEXW chipClass = borderClass;
        chipClass.lpfnWndProc = ChipProc;
        chipClass.hbrBackground = nullptr; // Painted whole by ChipProc
        chipClass.lpszClassName = ChipClassName;
        RegisterClassExW(&chipClass);

        // Top level and never shown: it receives WM_DISPLAYCHANGE
        window = CreateWindowExW(WS_EX_TOOLWINDOW, WindowClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
        ready.set_value();
        if (!window)
        {
            Logger::error(L"Failed to create the desktop scroll window");
            return;
        }

        DesktopScroll::RecoverParkedFile();
        mouseHook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, GetModuleHandleW(nullptr), 0);
        if (!mouseHook)
        {
            Logger::error(L"Failed to hook the mouse for desktop scroll");
        }

        foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, ForegroundProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0)
        {
            DispatchMessageW(&message);
        }

        UnhookWinEvent(foregroundHook);
        UnhookWindowsHookEx(mouseHook);
        ReturnAllNow(false);
        DestroyWindow(window);
        self = nullptr;
    }

    static LRESULT CALLBACK MouseProc(int code, WPARAM wparam, LPARAM lparam) noexcept
    {
        if (code == HC_ACTION && self)
        {
            const auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lparam);
            if (wparam == WM_MOUSEWHEEL && !Arrange::IsStage() && (IsDown(VK_LWIN) || IsDown(VK_RWIN)) && IsDown(VK_SHIFT) && !IsDown(VK_CONTROL) && !IsDown(VK_MENU) && !IsDown(VK_LBUTTON))
            {
                PostMessageW(self->window, WM_SCROLL_WHEEL, static_cast<WPARAM>(static_cast<short>(HIWORD(info->mouseData))), MAKELPARAM(info->pt.x, info->pt.y));
                return 1;
            }

            if (wparam == WM_LBUTTONUP && self->pressed && !self->released)
            {
                self->released = true;
                self->releasePoint = info->pt;
                return 1;
            }

            // The button-up of a click the overview took: balanced with its down, and never kept for long
            if (wparam == WM_LBUTTONUP && self->swallowUp)
            {
                self->swallowUp = false;
                if (!self->swallowedAt || GetTickCount64() - self->swallowedAt < SwallowUpMillis)
                {
                    return 1;
                }
            }

            if (wparam == WM_LBUTTONDOWN)
            {
                self->swallowUp = false; // A new down means the old up is gone
            }

            if (wparam == WM_LBUTTONDOWN && self->overviewOpen && self->hitView.zoom < OverviewClickZoom && !self->settleNow && PtInRect(&self->hitWork, info->pt))
            {
                // Chips are on top of the thumbnails
                const int chip = OverviewHit::ChipAt(self->hitView, info->pt, static_cast<int>(self->chips.size()), self->chipSize.cx, self->chipSize.cy, self->chipInset);
                if (chip >= 0 && OverviewHit::ChipShown(OverviewHit::ChipRect(self->hitView, chip, self->chipSize.cx, self->chipSize.cy, self->chipInset), self->hitWork))
                {
                    self->stagePages ^= 1u << chip;
                    ShowModeOnChip(self->chips[chip], (self->stagePages >> chip) & 1u);
                    self->swallowUp = true;
                    self->swallowedAt = GetTickCount64();
                    return 1;
                }

                if (PtInRect(&self->sceneRect, info->pt))
                {
                    self->swallowUp = true;
                    self->swallowedAt = GetTickCount64();
                    return 1;
                }

                const auto window = OverviewHit::WindowAt(self->hitView, self->hitThumbs, info->pt);
                int page = OverviewHit::PageAt(self->hitView, info->pt, self->hitPages);
                if (window)
                {
                    const auto thumb = std::find_if(self->hitThumbs.begin(), self->hitThumbs.end(), [&](const OverviewHit::Thumb& candidate) { return candidate.window == window; });
                    page = DesktopScroll::PageOf(thumb->canvasTop, thumb->height, OverviewHit::ScreenHeight(self->hitView));
                }

                if (window)
                {
                    // Decided at the button-up: see DragStep
                    self->pressed = window;
                    self->pressPoint = info->pt;
                    self->pressPage = page;
                    self->released = false;
                    self->dragging = false;
                    return 1;
                }

                self->clickedPage = page;
                self->clickedWindow = nullptr;
                self->settleNow = true;
                self->swallowUp = true;
                self->swallowedAt = GetTickCount64();
                return 1;
            }

            if (self->scrolling && (wparam == WM_LBUTTONDOWN || wparam == WM_RBUTTONDOWN || wparam == WM_MBUTTONDOWN))
            {
                self->settleNow = true;
            }
        }

        return CallNextHookEx(nullptr, code, wparam, lparam);
    }

    static void CALLBACK ForegroundProc(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD) noexcept
    {
        if (self && window && object == OBJID_WINDOW)
        {
            PostMessageW(self->window, WM_SCROLL_FOLLOW, reinterpret_cast<WPARAM>(GetAncestor(window, GA_ROOT)), 0);
        }
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) noexcept
    {
        switch (message)
        {
        case WM_SCROLL_WHEEL:
            self->Wheel(static_cast<int>(static_cast<short>(wparam)), { static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)) });
            return 0;
        case WM_SCROLL_FOLLOW:
            self->Follow(reinterpret_cast<HWND>(wparam));
            return 0;
        case WM_SCROLL_CARRY_DOWN:
        case WM_SCROLL_CARRY_UP:
            self->Carry(reinterpret_cast<HMONITOR>(wparam), reinterpret_cast<HWND>(lparam), message == WM_SCROLL_CARRY_DOWN ? 1 : -1);
            return 0;
        case WM_SCROLL_MOVE_PAGES:
            self->MoveBetweenPages(*reinterpret_cast<PageMove*>(lparam));
            return 0;
        case WM_SCROLL_REST_ON_PAGE:
            self->RestOnPage(reinterpret_cast<HMONITOR>(wparam), reinterpret_cast<HWND>(lparam));
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_SCROLL_RETURN_ALL:
            self->RequestReturnAll();
            return 0;
        case WM_CLOSE:
            return 0; // Not a way to stop the thread: the destructor does that
        default:
            return DefWindowProcW(hwnd, message, wparam, lparam);
        }
    }

    void Wheel(int delta, POINT cursor) noexcept
    {
        // Not from the mouse hook: SendInput waits for the keyboard hook of the main thread
        INPUT inputs[2]{};
        inputs[0].type = inputs[1].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = inputs[1].ki.wVk = MaskKey;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(ARRAYSIZE(inputs), inputs, sizeof(INPUT));

        lastWheel = GetTickCount64();
        const auto monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{ .cbSize = sizeof(MONITORINFO) };
        if (!GetMonitorInfoW(monitor, &info))
        {
            return;
        }

        const double pixels = DesktopScroll::WheelPixels(delta, info.rcMonitor.bottom - info.rcMonitor.top);
        if (scrolling)
        {
            if (steering && monitor == scrolledMonitor)
            {
                target += pixels;
            }

            return;
        }

        Scroll(monitor, std::nullopt, pixels);
    }

    void Follow(HWND foreground) noexcept
    {
        if (scrolling)
        {
            if (!followed)
            {
                pendingFollow = foreground;
            }

            return;
        }

        for (auto& [monitor, screen] : screens)
        {
            // A dialog that just opened isn't on any page yet, its owner is
            const auto owner = GetAncestor(foreground, GA_ROOTOWNER);
            const auto entry = std::find_if(screen.entries.begin(), screen.entries.end(), [&](const Entry& candidate) { return candidate.window == foreground || candidate.window == owner; });
            if (entry != screen.entries.end() && entry->parked)
            {
                const LONG page = DesktopScroll::PageOf(entry->canvasTop - screen.top, entry->height, screen.height);
                const auto reached = monitor;
                followed = foreground;
                Scroll(reached, static_cast<double>(page) * screen.height, 0);
                followed = nullptr;
                return;
            }
        }
    }

    void Carry(HMONITOR monitor, HWND rider, int pages) noexcept
    {
        MONITORINFO info{ .cbSize = sizeof(MONITORINFO) };
        if (scrolling || !GetMonitorInfoW(monitor, &info))
        {
            return;
        }

        const double height = static_cast<double>(info.rcMonitor.bottom) - info.rcMonitor.top;
        const auto found = screens.find(monitor);
        const double page = std::round((found != screens.end() ? found->second.offset : 0.0) / height) + pages;
        if (page >= 0)
        {
            carried = rider;
            Scroll(monitor, page * height, 0);
        }
    }

    void MoveBetweenPages(PageMove& move) noexcept
    {
        MONITORINFO info{ .cbSize = sizeof(MONITORINFO) };
        if (scrolling || !GetMonitorInfoW(move.monitor, &info))
        {
            return;
        }

        // As in Scroll: with a monitor right below, a parked window would be on it
        const RECT below{ info.rcMonitor.left, info.rcMonitor.bottom, info.rcMonitor.right, info.rcMonitor.bottom + 1 };
        if (MonitorFromRect(&below, MONITOR_DEFAULTTONULL))
        {
            return;
        }

        auto& screen = screens[move.monitor];
        screen.top = info.rcMonitor.top;
        screen.height = info.rcMonitor.bottom - info.rcMonitor.top;
        Collect(screen, move.monitor, info);

        const LONG offset = std::lround(screen.offset);
        const LONG shown = std::lround(screen.offset / screen.height);
        const LONG destinationPage = !move.away ? shown : shown + 1 < FancyZonesSettings::settings().desktopScrollPages ? shown + 1 : shown - 1;
        if (destinationPage < 0) // One page only: nowhere to go
        {
            return;
        }

        for (auto& entry : screen.entries)
        {
            if (std::find(move.windows->begin(), move.windows->end(), entry.window) == move.windows->end())
            {
                continue;
            }

            entry.canvasTop += (destinationPage - DesktopScroll::PageOf(entry.canvasTop - screen.top, entry.height, screen.height)) * screen.height;
            entry.parked = move.away;
            if (move.away)
            {
                Hide(entry, info.rcMonitor);
            }
            else
            {
                Place(entry, entry.canvasTop - offset);
            }

            move.moved.push_back(entry.window);
        }

        PublishParked();
        SaveParked();
    }

    void RestOnPage(HMONITOR monitor, HWND dockedWindow) noexcept
    {
        if (scrolling)
        {
            pendingRest = monitor;
            pendingRestWindow = dockedWindow;
            return;
        }

        const auto found = screens.find(monitor);
        if (found != screens.end() && std::fmod(found->second.offset, found->second.height) != 0)
        {
            const auto& screen = found->second;
            docked = dockedWindow;
            Scroll(monitor, std::round(screen.offset / screen.height) * screen.height, 0);
        }
    }

    void ForgetOnOtherScreens(HWND candidate, const Screen& kept) noexcept
    {
        for (auto& [_, screen] : screens)
        {
            if (&screen != &kept)
            {
                std::erase_if(screen.entries, [&](const Entry& entry) { return entry.window == candidate; });
            }
        }
    }

    void PublishParked() const
    {
        std::lock_guard lock(parkedLock);
        parkedWindows.clear();
        for (const auto& [_, screen] : screens)
        {
            const bool onPage = std::fmod(screen.offset, screen.height) == 0;
            for (const auto& entry : screen.entries)
            {
                if (entry.parked || !onPage)
                {
                    parkedWindows.insert(entry.window);
                }
            }
        }
    }

    // Takes in the windows as they are now: whatever the user moved stays there, new windows join
    void Collect(Screen& screen, HMONITOR monitor, const MONITORINFO& info) noexcept
    {
        const LONG parkedTop = info.rcMonitor.bottom - 1;
        const LONG offset = std::lround(screen.offset);
        auto old = std::move(screen.entries);
        screen.entries.clear();
        for (const auto candidate : TopLevelWindows())
        {
            if (!IsScrollable(candidate, monitor))
            {
                continue;
            }

            RECT rect{};
            GetWindowRect(candidate, &rect);
            ForgetOnOtherScreens(candidate, screen);

            const auto known = std::find_if(old.begin(), old.end(), [&](const Entry& entry) { return entry.window == candidate; });
            // Still waiting, or a move the app hasn't got to yet: its place on the canvas stands
            if (known != old.end() && (rect.top == known->parkedTop || IsHungAppWindow(candidate)))
            {
                screen.entries.push_back(*known);
                screen.entries.back().parked = rect.top == known->parkedTop;
                old.erase(known);
                continue;
            }

            Entry entry{ .window = candidate };
            const LONG width = rect.right - rect.left;
            const LONG height = rect.bottom - rect.top;
            if (known != old.end() && known->maximized && known->width == width && known->height == height)
            {
                entry = *known; // Maximized on its page, cut off here
            }

            if (known != old.end())
            {
                old.erase(known);
            }

            entry.left = rect.left;
            entry.canvasTop = rect.top + offset;
            entry.width = width;
            entry.height = height;
            entry.parkedTop = parkedTop;
            entry.parked = false;
            if (IsZoomed(candidate))
            {
                WINDOWPLACEMENT placement{ .length = sizeof(WINDOWPLACEMENT) };
                GetWindowPlacement(candidate, &placement);
                entry.normal = placement.rcNormalPosition; // In work area coordinates
                OffsetRect(&entry.normal, info.rcWork.left - info.rcMonitor.left, info.rcWork.top - info.rcMonitor.top);
                entry.maximized = true;
                entry.maximizedTop = rect.top;
            }

            screen.entries.push_back(entry);
        }

        // Not in the list of windows: minimized meanwhile, it keeps its place on the canvas
        for (const auto& entry : old)
        {
            if (IsWindow(entry.window) && (entry.parked || IsIconic(entry.window)))
            {
                screen.entries.insert(screen.entries.begin(), entry);
            }
        }
    }

    // False once the thread has to stop. Keeps the mouse hook answering during a scroll.
    static bool Pump() noexcept
    {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            if (message.message == WM_QUIT)
            {
                PostQuitMessage(0);
                return false;
            }

            DispatchMessageW(&message);
        }

        return true;
    }

    void Scroll(HMONITOR monitor, std::optional<double> destination, double pixels) noexcept
    {
        MONITORINFO info{ .cbSize = sizeof(MONITORINFO) };
        if (!GetMonitorInfoW(monitor, &info))
        {
            return;
        }

        // ponytail: no scrolling with a monitor right below this one, a parked window would be on it. Park on another edge if that layout ever comes up.
        const RECT below{ info.rcMonitor.left, info.rcMonitor.bottom, info.rcMonitor.right, info.rcMonitor.bottom + 1 };
        if (MonitorFromRect(&below, MONITOR_DEFAULTTONULL))
        {
            return;
        }

        auto& screen = screens[monitor];
        screen.top = info.rcMonitor.top;
        screen.height = info.rcMonitor.bottom - info.rcMonitor.top;

        scrolling = true;
        settleNow = false;
        clickedPage = -1;
        clickedWindow = nullptr;
        pressed = nullptr;
        dragging = false;
        HMONITOR droppedOn{}; // Set with droppedWindow: a drag that moves something ends the overview
        HWND droppedWindow{};
        HWND droppedOver{};
        POINT grab{}; // Where in its thumbnail the dragged window is held
        POINT dragAt{};
        steering = !destination;
        scrolledMonitor = monitor;
        Collect(screen, monitor, info);
        const HWND seated = std::exchange(docked, nullptr);
        const HWND riding = std::exchange(carried, nullptr);
        if (destination)
        {
            const auto dropped = std::find_if(screen.entries.begin(), screen.entries.end(), [&](const Entry& entry) { return entry.window == seated; });
            if (dropped != screen.entries.end())
            {
                const LONG page = std::lround(*destination / screen.height);
                dropped->canvasTop = screen.top + DesktopScroll::IntoPage(dropped->canvasTop - screen.top, dropped->height, page, screen.height);
            }
        }

        LONG lowest = 0;
        for (const auto& entry : screen.entries)
        {
            if (entry.window != riding) // A carried window doesn't make the canvas longer, so it can't be carried past the last page
            {
                lowest = (std::max)(lowest, entry.canvasTop + entry.height - screen.top);
            }
        }

        const double limit = (std::max)(DesktopScroll::ScrollLimit(lowest, screen.height, FancyZonesSettings::settings().desktopScrollPages), std::ceil(screen.offset / screen.height) * screen.height);
        const auto clampTarget = [&] { target = std::clamp(target, 0.0, limit); };
        target = destination ? *destination : screen.offset + pixels;
        clampTarget();
        if (target == screen.offset)
        {
            PublishParked();
            scrolling = false;
            FinishReturn();
            return;
        }

        const auto rider = std::find_if(screen.entries.begin(), screen.entries.end(), [&](const Entry& entry) { return entry.window == riding; });
        if (destination && rider != screen.entries.end())
        {
            rider->canvasTop += std::lround(target - screen.offset);
            landedRider = riding;
        }

        const auto& work = info.rcWork;
        const HWND overlay = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, WindowClassName, L"", WS_POPUP, work.left, work.top, work.right - work.left, work.bottom - work.top, nullptr, nullptr, instance, nullptr);
        std::vector<Thumbnail> thumbnails;
        if (overlay)
        {
            for (const auto& entry : screen.entries)
            {
                HTHUMBNAIL id{};
                if (!IsIconic(entry.window) && SUCCEEDED(DwmRegisterThumbnail(overlay, entry.window, &id)))
                {
                    thumbnails.push_back({ id, &entry });
                }
            }
        }

        // The overview stays open while the keys are down, and always ends on a page
        const bool overview = !destination && overlay && FancyZonesSettings::settings().desktopScrollOverview;
        // Its own window, as the overlay can't draw anything but thumbnails. Painted whole once: from then on its region shows the border.
        const HWND border = overview ? CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, BorderClassName, L"", WS_POPUP, work.left, work.top, work.right - work.left, work.bottom - work.top, nullptr, nullptr, instance, nullptr) : nullptr;
        if (border)
        {
            // The class keeps a brush of the color of the theme as it was at the last scroll
            const auto brush = reinterpret_cast<LONG_PTR>(CreateSolidBrush(AccentColor()));
            DeleteObject(reinterpret_cast<HGDIOBJ>(SetClassLongPtrW(border, GCLP_HBRBACKGROUND, brush)));
            SetLayeredWindowAttributes(border, 0, 0, LWA_ALPHA);
            ShowWindow(border, SW_SHOWNOACTIVATE);
            UpdateWindow(border);
        }

        // Below the border, outside it
        const HWND shade = border ? CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, ShadeClassName, L"", WS_POPUP, work.left, work.top, work.right - work.left, work.bottom - work.top, nullptr, nullptr, instance, nullptr) : nullptr;
        if (shade)
        {
            SetLayeredWindowAttributes(shade, 0, 0, LWA_ALPHA);
            ShowWindow(shade, SW_SHOWNOACTIVATE);
            UpdateWindow(shade);
        }

        // A chip per page with its arrange mode, above everything else of the overview
        unsigned publishedStage = 0;
        std::wstring scene;
        {
            std::lock_guard lock(stagePagesLock);
            if (const auto found = publishedStagePages.find(monitor); found != publishedStagePages.end())
            {
                publishedStage = found->second;
            }

            scene = publishedScene;
        }

        const bool showChips = border && FancyZonesSettings::settings().overviewChips;

        // Top left of the work area, beside the zoomed pages
        sceneRect = {};
        const HWND sceneChip = showChips ? CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, ChipClassName, L"", WS_POPUP, work.left, work.top, 0, 0, nullptr, nullptr, instance, nullptr) : nullptr;
        if (sceneChip)
        {
            const auto label = scene.empty() ? std::wstring{ L"No scene" } : L"Scene: " + scene;
            SetWindowTextW(sceneChip, label.c_str());
            const auto dpi = GetDpiForWindow(sceneChip);
            SIZE text{};
            const HDC dc = GetDC(sceneChip);
            const HFONT font = ChipFont(sceneChip);
            const auto previous = SelectObject(dc, font);
            GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &text);
            SelectObject(dc, previous);
            DeleteObject(font);
            ReleaseDC(sceneChip, dc);

            const LONG inset = MulDiv(ChipInset * 2, dpi, USER_DEFAULT_SCREEN_DPI);
            // No wider than the room beside the open overview: it must not cover the pages or take their clicks
            const double middleX = (static_cast<double>(info.rcMonitor.left) + info.rcMonitor.right) / 2;
            const LONG pageLeft = std::lround(middleX + (info.rcMonitor.left - middleX) * DesktopScroll::OverviewZoom);
            const LONG room = pageLeft - std::lround(BorderMargin) - inset - (work.left + inset);
            const LONG width = (std::max)(0L, (std::min)(text.cx + inset * 2, room));
            sceneRect = { work.left + inset, work.top + inset, work.left + inset + width, work.top + inset + MulDiv(ChipHeight, dpi, USER_DEFAULT_SCREEN_DPI) };
            SetLayeredWindowAttributes(sceneChip, 0, 0, LWA_ALPHA);
            ShowWindow(sceneChip, SW_SHOWNOACTIVATE);
        }

        stagePages = publishedStage;
        chips.clear();
        const int chipCount = showChips ? (std::min)(static_cast<int>(std::lround(limit / screen.height)) + 1, ChipPages) : 0;
        for (int page = 0; page < chipCount; page++)
        {
            const HWND chip = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, ChipClassName, L"", WS_POPUP, work.left, work.top, 0, 0, nullptr, nullptr, instance, nullptr);
            if (!chip)
            {
                break;
            }

            const auto dpi = GetDpiForWindow(chip);
            chipSize = { MulDiv(ChipWidth, dpi, USER_DEFAULT_SCREEN_DPI), MulDiv(ChipHeight, dpi, USER_DEFAULT_SCREEN_DPI) };
            chipInset = MulDiv(ChipInset, dpi, USER_DEFAULT_SCREEN_DPI);
            ShowModeOnChip(chip, (stagePages >> page) & 1u);
            SetLayeredWindowAttributes(chip, 0, 0, LWA_ALPHA);
            ShowWindow(chip, SW_SHOWNOACTIVATE);
            chips.push_back(chip);
        }

        RECT borderDrawn{};
        BYTE borderOpacityDrawn{};
        const double middle = (static_cast<double>(info.rcMonitor.left) + info.rcMonitor.right) / 2;
        const double monitorWidth = static_cast<double>(info.rcMonitor.right) - info.rcMonitor.left;
        const auto draw = [&](double offset, double zoom) {
            hitView.offset = offset;
            hitView.zoom = zoom;
            for (auto& thumbnail : thumbnails)
            {
                const auto& entry = *thumbnail.entry;
                const LONG canvasY = entry.canvasTop - screen.top;
                const double page = DesktopScroll::PageOf(canvasY, entry.height, screen.height);
                const LONG top = std::lround(screen.top + DesktopScroll::OverviewY(canvasY, entry.window == riding ? target : offset, screen.height, page, zoom)) - work.top;
                const LONG left = std::lround(middle + (entry.left - middle) * zoom) - work.left;
                RECT place{ left, top, left + std::lround(entry.width * zoom), top + std::lround(entry.height * zoom) };
                if (dragging && entry.window == pressed)
                {
                    OffsetRect(&place, dragAt.x - work.left - grab.x - place.left, dragAt.y - work.top - grab.y - place.top);
                }

                if (EqualRect(&place, &thumbnail.drawn))
                {
                    continue;
                }

                thumbnail.drawn = place;
                const bool inSight = place.bottom > 0 && place.top < work.bottom - work.top && place.right > 0 && place.left < work.right - work.left;
                if (!inSight && !thumbnail.inSight)
                {
                    continue;
                }

                thumbnail.inSight = inSight;
                DWM_THUMBNAIL_PROPERTIES properties{ .dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_OPACITY | DWM_TNP_VISIBLE, .opacity = 255, .fVisible = inSight };
                properties.rcDestination = place;
                DwmUpdateThumbnailProperties(thumbnail.id, &properties);
            }

            const double opened = std::clamp((1.0 - zoom) / (1.0 - DesktopScroll::OverviewZoom), 0.0, 1.0);
            const LONG margin = std::lround(BorderMargin * opened);
            const LONG pageLeft = std::lround(middle + (info.rcMonitor.left - middle) * zoom) - work.left;
            const LONG left = pageLeft - margin;
            const LONG right = pageLeft + std::lround(monitorWidth * zoom) + margin;
            const double lastPage = std::round(limit / screen.height);
            const LONG top = std::lround(screen.top + DesktopScroll::OverviewY(0, offset, screen.height, 0, zoom)) - work.top - margin;
            const LONG bottom = std::lround(screen.top + DesktopScroll::OverviewY((lastPage + 1) * screen.height, offset, screen.height, lastPage, zoom)) - work.top + margin;
            const RECT borderPlace{ left, top, right, bottom };
            const auto borderOpacity = static_cast<BYTE>(std::lround(BorderOpacity * opened));
            if (border && (!EqualRect(&borderPlace, &borderDrawn) || borderOpacity != borderOpacityDrawn))
            {
                borderDrawn = borderPlace;
                borderOpacityDrawn = borderOpacity;
                const HRGN ring = CreateRoundRectRgn(left, top, right + 1, bottom + 1, BorderRadius * 2, BorderRadius * 2);
                const HRGN inside = CreateRoundRectRgn(left + BorderPixels, top + BorderPixels, right - BorderPixels + 1, bottom - BorderPixels + 1, (BorderRadius - BorderPixels) * 2, (BorderRadius - BorderPixels) * 2);
                CombineRgn(ring, ring, inside, RGN_DIFF);
                DeleteObject(inside);
                SetWindowRgn(border, ring, FALSE); // The window owns it now
                SetLayeredWindowAttributes(border, 0, borderOpacity, LWA_ALPHA);
                SetWindowPos(border, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                if (shade)
                {
                    const HRGN outside = CreateRectRgn(0, 0, work.right - work.left, work.bottom - work.top);
                    const HRGN pages = CreateRoundRectRgn(left, top, right + 1, bottom + 1, BorderRadius * 2, BorderRadius * 2);
                    CombineRgn(outside, outside, pages, RGN_DIFF);
                    DeleteObject(pages);
                    SetWindowRgn(shade, outside, FALSE);
                    SetLayeredWindowAttributes(shade, 0, static_cast<BYTE>(std::lround(ShadeOpacity * opened)), LWA_ALPHA);
                }

                if (sceneChip)
                {
                    SetLayeredWindowAttributes(sceneChip, 0, static_cast<BYTE>(std::lround(255 * opened)), LWA_ALPHA);
                    SetWindowPos(sceneChip, HWND_TOPMOST, sceneRect.left, sceneRect.top, sceneRect.right - sceneRect.left, sceneRect.bottom - sceneRect.top, SWP_NOACTIVATE);
                }

                // With the border, which was just raised: the chips move when it does
                for (size_t index = 0; index < chips.size(); index++)
                {
                    const RECT chip = OverviewHit::ChipRect(hitView, static_cast<int>(index), chipSize.cx, chipSize.cy, chipInset);
                    SetLayeredWindowAttributes(chips[index], 0, static_cast<BYTE>(OverviewHit::ChipShown(chip, work) ? std::lround(255 * opened) : 0), LWA_ALPHA);
                    SetWindowPos(chips[index], HWND_TOPMOST, chip.left, chip.top, chipSize.cx, chipSize.cy, SWP_NOACTIVATE);
                }
            }
        };

        double position = screen.offset;
        double zoom = 1.0;
        // The same rect and offsets the drawing uses, so the hit test and the picture agree
        hitView = { info.rcMonitor, position, zoom };
        hitWork = work;
        hitThumbs.clear();
        for (const auto& thumbnail : thumbnails)
        {
            const auto& entry = *thumbnail.entry;
            hitThumbs.push_back({ entry.window, entry.canvasTop - screen.top, entry.left, entry.width, entry.height });
        }

        hitPages = static_cast<int>(std::lround(limit / screen.height)) + 1;
        draw(position, zoom);
        DwmFlush();
        if (overlay)
        {
            SetWindowPos(overlay, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            DwmFlush();
        }

        for (auto& entry : screen.entries)
        {
            entry.parked = true;
        }

        // First the record and the claim on the windows, then the move
        SaveParked();
        PublishParked();
        for (const auto& entry : screen.entries)
        {
            Hide(entry, info.rcMonitor);
        }

        const auto restingOffset = [&](double offset) {
            const double resting = overview ? std::round(offset / screen.height) * screen.height : DesktopScroll::RestingOffset(offset, screen.height);
            return std::clamp(resting, 0.0, limit);
        };

        bool settling = destination.has_value() || !overlay;
        bool quit = false;
        overviewOpen = overview;
        // Going to a page: with the ease curve the position follows it over time, instead of closing in by a share per frame
        const bool easing = destination && FancyZonesSettings::settings().dockMotionCurve == 1;
        const bool pullBack = FancyZonesSettings::settings().dockAnticipation;
        const double from = position;
        const auto started = std::chrono::steady_clock::now();
        while (!quit)
        {
            if (!Pump())
            {
                quit = true;
                break;
            }

            clampTarget();
            const bool wheeling = overview ? (IsDown(VK_LWIN) || IsDown(VK_RWIN)) && IsDown(VK_SHIFT) : GetTickCount64() - lastWheel < SettleMillis;
            if (pressed)
            {
                POINT cursor = releasePoint;
                if (!released)
                {
                    GetCursorPos(&cursor);
                }

                dragAt = cursor;
                if (!dragging && OverviewHit::IsDrag(pressPoint, cursor, GetSystemMetrics(SM_CXDRAG), GetSystemMetrics(SM_CYDRAG)))
                {
                    dragging = true;
                    for (auto& thumbnail : thumbnails)
                    {
                        if (thumbnail.entry->window == pressed)
                        {
                            grab = { pressPoint.x - work.left - thumbnail.drawn.left, pressPoint.y - work.top - thumbnail.drawn.top };
                            // Registered again: the last one is drawn on top of the others
                            DwmUnregisterThumbnail(thumbnail.id);
                            thumbnail.id = nullptr;
                            DwmRegisterThumbnail(overlay, pressed, &thumbnail.id);
                            thumbnail.drawn = {};
                            thumbnail.inSight = false;
                        }
                    }
                }

                const auto entry = std::find_if(screen.entries.begin(), screen.entries.end(), [&](const Entry& candidate) { return candidate.window == pressed; });
                if (released && !dragging)
                {
                    clickedPage = pressPage;
                    clickedWindow = pressed;
                    settleNow = true;
                    pressed = nullptr;
                }
                else if (released)
                {
                    const auto other = MonitorFromPoint(cursor, MONITOR_DEFAULTTONULL);
                    const int page = PtInRect(&work, cursor) ? OverviewHit::DropPage(hitView, cursor, hitPages, pressPage) : -1;
                    if (entry != screen.entries.end() && IsWindow(pressed) && page >= 0)
                    {
                        entry->canvasTop = screen.top + DesktopScroll::IntoPage(entry->canvasTop - screen.top, entry->height, page, screen.height);
                        clickedPage = page;
                        droppedOn = monitor;
                        droppedOver = OverviewHit::WindowAt(hitView, hitThumbs, cursor, pressed);
                    }
                    else if (const HWND over = PtInRect(&work, cursor) ? OverviewHit::WindowAt(hitView, hitThumbs, cursor, pressed) : nullptr;
                             over && entry != screen.entries.end() && IsWindow(pressed) && pressPage >= 0 && pressPage < ChipPages && ((publishedStage >> pressPage) & 1u) && OverviewHit::PageAt(hitView, cursor, hitPages) == pressPage)
                    {
                        // Onto another slot of its own Stage page
                        clickedPage = pressPage;
                        droppedOn = monitor;
                        droppedOver = over;
                    }
                    else if (entry != screen.entries.end() && IsWindow(pressed) && other && other != monitor && !IsIconic(pressed)) // Minimized, it would stay parked
                    {
                        droppedOn = other;
                        // Not in this overview: the real window there
                        const HWND under = Arrange::IsStageOn(other) ? GetAncestor(WindowFromPoint(cursor), GA_ROOTOWNER) : nullptr; // A dialog stands for its owner
                        droppedOver = under != pressed ? under : nullptr;
                    }

                    if (droppedOn)
                    {
                        droppedWindow = clickedWindow = pressed;
                        settleNow = true;
                    }

                    pressed = nullptr;
                    dragging = false; // Back in its place in the picture when nothing moved
                }
                else if (settling || settleNow || !wheeling || IsDown(VK_ESCAPE))
                {
                    pressed = nullptr;
                    dragging = false;
                    swallowUp = true; // Its button-up is still to come
                    swallowedAt = 0;
                }
            }

            if (settling && !destination && !settleNow && wheeling)
            {
                settling = false; // The wheel moved again on its way to rest
            }

            if (settleNow)
            {
                // A click stops the glide: only the real windows can take the next one
                if (!destination)
                {
                    target = clickedPage >= 0 ? std::clamp(static_cast<double>(clickedPage) * screen.height, 0.0, limit) : restingOffset(position);
                }

                position = target;
                zoom = 1.0;
                settling = true;
            }
            else if (!settling && !wheeling)
            {
                target = restingOffset(target);
                settling = true;
            }

            if (easing && !settleNow)
            {
                const double progress = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() / DockMotion::EaseSeconds;
                position = from + (target - from) * DockMotion::Ease(progress, pullBack);
            }
            else
            {
                position += (target - position) * (destination || (overview && settling) ? EasePerFrame : GlidePerFrame);
            }

            if (overview)
            {
                zoom += ((settling ? 1.0 : DesktopScroll::OverviewZoom) - zoom) * ZoomPerFrame;
            }

            if (settling && std::abs(target - position) < ArrivedPixels && std::abs(1.0 - zoom) < ArrivedZoom)
            {
                position = target;
                draw(position, 1.0);
                DwmFlush();
                break;
            }

            draw(position, zoom);
            DwmFlush();
        }

        overviewOpen = false;
        hitThumbs.clear();
        if (pressed)
        {
            pressed = nullptr;
            swallowUp = true;
            swallowedAt = 0;
        }

        dragging = false;
        // A clicked thumbnail takes the focus when its page lands
        const HWND followedBefore = followed;
        if (clickedWindow && IsWindow(clickedWindow))
        {
            followed = clickedWindow;
        }

        const HWND foregroundBefore = GetForegroundWindow();
        const double previousOffset = screen.offset;
        screen.offset = std::clamp(std::round(quit ? position : target), 0.0, limit);
        const LONG offset = std::lround(screen.offset);
        std::vector<Entry*> shown;
        for (auto& entry : screen.entries)
        {
            const LONG top = entry.canvasTop - offset;
            if (entry.window == droppedWindow && droppedOn != monitor)
            {
                // Dragged to the other monitor: to the middle of its work area, from where the layouts take it
                MONITORINFO there{ .cbSize = sizeof(MONITORINFO) };
                if (GetMonitorInfoW(droppedOn, &there))
                {
                    // A maximized window goes with the size it restores to, and is maximized again over there
                    const LONG width = (std::min)(entry.maximized ? entry.normal.right - entry.normal.left : entry.width, there.rcWork.right - there.rcWork.left);
                    const LONG height = (std::min)(entry.maximized ? entry.normal.bottom - entry.normal.top : entry.height, there.rcWork.bottom - there.rcWork.top);
                    if (IsZoomed(entry.window))
                    {
                        ShowWindowAsync(entry.window, SW_SHOWNOACTIVATE);
                    }

                    SetWindowPos(entry.window, nullptr, (there.rcWork.left + there.rcWork.right - width) / 2, (there.rcWork.top + there.rcWork.bottom - height) / 2, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
                    if (entry.maximized)
                    {
                        ShowWindowAsync(entry.window, SW_SHOWMAXIMIZED);
                    }

                    entry.parked = false;
                    continue;
                }

                droppedOn = nullptr;
                droppedWindow = nullptr;
            }

            if (top < work.bottom && top + entry.height > work.top)
            {
                // Mostly below a shorter monitor, a window that crosses into the next one would move to that one
                Entry resting = entry;
                const RECT rect{ entry.left, top, entry.left + entry.width, top + entry.height };
                if (!entry.maximized && MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST) != monitor)
                {
                    resting.left = (std::max)(info.rcMonitor.left, info.rcMonitor.right - entry.width);
                }

                Place(resting, top);
                entry.parked = false;
                shown.push_back(&entry);
            }
        }

        WaitForLanding(shown, offset);
        DwmFlush();
        DwmFlush();
        for (const auto& thumbnail : thumbnails)
        {
            DwmUnregisterThumbnail(thumbnail.id);
        }

        if (shade)
        {
            DestroyWindow(shade);
        }

        if (border)
        {
            DestroyWindow(border);
        }

        for (const auto chip : chips)
        {
            DestroyWindow(chip);
        }

        if (sceneChip)
        {
            DestroyWindow(sceneChip);
        }

        sceneRect = {};
        const unsigned chosenStage = stagePages;
        const unsigned chosen = chips.empty() ? 0 : chosenStage ^ publishedStage;
        chips.clear();

        if (overlay)
        {
            DestroyWindow(overlay);
        }

        // Maximizing a window that lands activates it
        const auto wasForeground = std::find_if(screen.entries.begin(), screen.entries.end(), [&](const Entry& entry) { return entry.window == foregroundBefore; });
        if (!followed && !pendingFollow && GetForegroundWindow() != foregroundBefore && IsWindow(foregroundBefore) && (wasForeground == screen.entries.end() || !wasForeground->parked))
        {
            FancyZonesWindowUtils::SwitchToWindow(foregroundBefore);
        }

        if (!pendingFollow)
        {
            Refocus(screen, monitor, shown);
        }

        followed = followedBefore;
        clickedWindow = nullptr;
        const int page = static_cast<int>(std::lround(screen.offset / screen.height));
        const bool wasOnPage = previousOffset == std::floor(previousOffset / screen.height) * screen.height;
        const bool onPage = screen.offset == page * static_cast<double>(screen.height);
        const bool changed = page != screen.page || (onPage && !wasOnPage); // The layout comes back in force
        screen.page = page;
        if (droppedWindow && droppedOn != monitor)
        {
            std::erase_if(screen.entries, [&](const Entry& entry) { return entry.window == droppedWindow; });
        }

        PublishParked();
        SaveParked();
        scrolling = false;
        if (changed)
        {
            pageChanged(monitor, page);
        }

        if (droppedWindow)
        {
            windowDropped(droppedWindow, droppedOn, droppedOver);
        }

        // Applied only now, with the windows back: a mode change while they are parked would have Stage miss them
        if (chosen && !quit)
        {
            modesChosen(monitor, chosen, chosenStage);
        }

        FinishReturn();
        if (const auto next = std::exchange(pendingFollow, nullptr))
        {
            Follow(next);
        }

        if (const auto rest = std::exchange(pendingRest, nullptr))
        {
            RestOnPage(rest, pendingRestWindow);
        }
    }

    // The focus can't stay on a window that went out of sight
    void Refocus(const Screen& screen, HMONITOR monitor, const std::vector<Entry*>& shown) const noexcept
    {
        if (followed)
        {
            FancyZonesWindowUtils::SwitchToWindow(followed);
            return;
        }

        const auto foreground = GetAncestor(GetForegroundWindow(), GA_ROOT);
        const auto entry = std::find_if(screen.entries.begin(), screen.entries.end(), [&](const Entry& candidate) { return candidate.window == foreground; });
        if (entry != screen.entries.end() && entry->parked && MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL) == monitor)
        {
            const auto top = std::find_if(shown.rbegin(), shown.rend(), [](const Entry* candidate) { return IsWindow(candidate->window) && !IsIconic(candidate->window); });
            FancyZonesWindowUtils::SwitchToWindow(top != shown.rend() ? (*top)->window : GetShellWindow());
        }
    }

    static void WaitForLanding(const std::vector<Entry*>& entries, LONG offset) noexcept
    {
        const auto start = GetTickCount64();
        while (GetTickCount64() - start < LandMillis)
        {
            const bool landed = std::all_of(entries.begin(), entries.end(), [&](const Entry* entry) {
                const LONG top = entry->canvasTop - offset;
                if (entry->maximized && top == entry->maximizedTop)
                {
                    return IsZoomed(entry->window) != FALSE;
                }

                RECT rect{};
                return IsIconic(entry->window) || !GetWindowRect(entry->window, &rect) || rect.top == top;
            });
            if (landed || !Pump())
            {
                return;
            }

            MsgWaitForMultipleObjects(0, nullptr, FALSE, 2, QS_ALLINPUT);
        }
    }

    void RequestReturnAll() noexcept
    {
        if (scrolling)
        {
            returnPending = true;
        }
        else
        {
            ReturnAllNow(true);
        }
    }

    void FinishReturn() noexcept
    {
        if (returnPending)
        {
            returnPending = false;
            ReturnAllNow(true);
        }
    }

    void ReturnAllNow(bool notify) noexcept
    {
        bool any = false;
        for (const auto& [_, screen] : screens)
        {
            any |= screen.offset != 0 || screen.page != 0;
            const LONG offset = std::lround(screen.offset);
            for (const auto& entry : screen.entries)
            {
                // A window the user took elsewhere since the last scroll isn't the scroll's to bring back
                RECT rect{};
                const bool whereLeft = GetWindowRect(entry.window, &rect) && rect.top == entry.canvasTop - offset && rect.left == entry.left;
                if (entry.parked || rect.top == entry.parkedTop || (offset != 0 && (whereLeft || IsIconic(entry.window))))
                {
                    Return(entry, screen);
                }
            }
        }

        screens.clear();
        SaveParked();
        PublishParked();
        if (notify && any)
        {
            pageChanged(nullptr, 0);
        }
    }

    // A crash leaves the windows parked: the file tells the next run where they go
    void SaveParked() const noexcept
    {
        try
        {
            const auto fileName = ParkedFileName();
            const auto tempFileName = fileName + L".tmp";
            std::ofstream file(tempFileName, std::ios::trunc);
            bool any = false;
            for (const auto& [_, screen] : screens)
            {
                const bool held = screen.offset != 0 || std::any_of(screen.entries.begin(), screen.entries.end(), [](const Entry& entry) { return entry.parked; });
                for (const auto& entry : held ? screen.entries : std::vector<Entry>{})
                {
                    const auto& n = entry.normal;
                    DWORD process{};
                    GetWindowThreadProcessId(entry.window, &process);
                    file << reinterpret_cast<intptr_t>(entry.window) << ' ' << process << ' ' << entry.left << ' ' << entry.canvasTop << ' ' << entry.width << ' ' << entry.height << ' '
                         << n.left << ' ' << n.top << ' ' << n.right << ' ' << n.bottom << ' ' << entry.maximized << ' ' << entry.maximizedTop << ' ' << entry.parkedTop << ' '
                         << screen.top << ' ' << screen.height << ' ' << screen.offset << '\n';
                    any = true;
                }
            }

            file.close();
            if (!any)
            {
                DeleteFileW(tempFileName.c_str());
                DeleteFileW(fileName.c_str());
            }
            else if (file.fail() || !MoveFileExW(tempFileName.c_str(), fileName.c_str(), MOVEFILE_REPLACE_EXISTING))
            {
                Logger::error(L"Saving the parked windows failed");
            }
        }
        catch (const std::exception&)
        {
            Logger::error(L"Saving the parked windows failed");
        }
    }

};

void DesktopScroll::RecoverParkedFile() noexcept
{
    try
    {
        const auto fileName = ParkedFileName();
        std::ifstream file(fileName);
        intptr_t handle{};
        DWORD process{};
        Entry entry;
        Screen screen;
        while (file >> handle >> process >> entry.left >> entry.canvasTop >> entry.width >> entry.height >> entry.normal.left >> entry.normal.top >> entry.normal.right >> entry.normal.bottom >> entry.maximized >> entry.maximizedTop >> entry.parkedTop >> screen.top >> screen.height >> screen.offset)
        {
            entry.window = reinterpret_cast<HWND>(handle);
            RECT rect{};
            DWORD owner{};
            // Handles get reused: only a window of that process where the scroll left it is one of ours
            const LONG top = entry.canvasTop - std::lround(screen.offset);
            if (GetWindowThreadProcessId(entry.window, &owner) && owner == process && GetWindowRect(entry.window, &rect) && (rect.top == entry.parkedTop || rect.top == top || IsIconic(entry.window)))
            {
                Return(entry, screen);
            }
        }

        file.close();
        DeleteFileW(fileName.c_str());
    }
    catch (const std::exception&)
    {
        Logger::error(L"Recovering the parked windows failed");
    }
}

bool DesktopScroll::IsParked(HWND window) noexcept
{
    std::lock_guard lock(parkedLock);
    return parkedWindows.contains(window);
}

bool DesktopScroll::AnyParked() noexcept
{
    std::lock_guard lock(parkedLock);
    return !parkedWindows.empty();
}

void DesktopScroll::PublishStagePages(std::map<HMONITOR, unsigned> pages) noexcept
{
    std::lock_guard lock(stagePagesLock);
    publishedStagePages = std::move(pages);
}

void DesktopScroll::PublishScene(std::wstring name) noexcept
{
    std::lock_guard lock(stagePagesLock);
    publishedScene = std::move(name);
}

std::vector<HWND> DesktopScroll::MoveBetweenPages(HMONITOR monitor, const std::vector<HWND>& windows, bool away) noexcept
{
    PageMove move{ monitor, &windows, away };
    if (m_impl->window && !windows.empty())
    {
        SendMessageW(m_impl->window, WM_SCROLL_MOVE_PAGES, 0, reinterpret_cast<LPARAM>(&move));
    }

    return std::move(move.moved);
}

HWND DesktopScroll::TakeLandedWindow() noexcept
{
    return m_impl->landedRider.exchange(nullptr);
}

void DesktopScroll::CarryToPage(HMONITOR monitor, HWND window, int pages) noexcept
{
    if (m_impl->window)
    {
        PostMessageW(m_impl->window, pages > 0 ? WM_SCROLL_CARRY_DOWN : WM_SCROLL_CARRY_UP, reinterpret_cast<WPARAM>(monitor), reinterpret_cast<LPARAM>(window));
    }
}

void DesktopScroll::RestOnPage(HMONITOR monitor, HWND window) noexcept
{
    if (Impl::self)
    {
        PostMessageW(Impl::self->window, WM_SCROLL_REST_ON_PAGE, reinterpret_cast<WPARAM>(monitor), reinterpret_cast<LPARAM>(window));
    }
}

DesktopScroll::DesktopScroll(HINSTANCE instance, PageChanged pageChanged, Dropped dropped, ModesChosen modesChosen) :
    m_impl(std::make_unique<Impl>())
{
    m_impl->instance = instance;
    m_impl->pageChanged = std::move(pageChanged);
    m_impl->windowDropped = std::move(dropped);
    m_impl->modesChosen = std::move(modesChosen);

    std::promise<void> ready;
    m_impl->thread = std::thread([this, &ready] { m_impl->Run(ready); });
    ready.get_future().wait();
}

DesktopScroll::~DesktopScroll()
{
    if (m_impl->thread.joinable())
    {
        PostThreadMessageW(m_impl->threadId, WM_QUIT, 0, 0);
        m_impl->thread.join();
    }
}

void DesktopScroll::ReturnAll() noexcept
{
    if (m_impl->window)
    {
        PostMessageW(m_impl->window, WM_SCROLL_RETURN_ALL, 0, 0);
    }
}
