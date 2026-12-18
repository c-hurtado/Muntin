#include "pch.h"
#include "FancyZones.h"

#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/logger/call_tracer.h>
#include <common/utils/EventWaiter.h>
#include <common/utils/winapi_error.h>
#include <common/SettingsAPI/FileWatcher.h>

#include <FancyZonesLib/Arrange.h>
#include <FancyZonesLib/DesktopScroll.h>
#include <FancyZonesLib/DockMotion.h>
#include <FancyZonesLib/DockCaptionButtons.h>
#include <FancyZonesLib/DraggingState.h>
#include <FancyZonesLib/EditorParameters.h>
#include <FancyZonesLib/FancyZonesData.h>
#include <FancyZonesLib/FancyZonesData/AppliedLayouts.h>
#include <FancyZonesLib/FancyZonesData/AppZoneHistory.h>
#include <FancyZonesLib/FancyZonesData/CustomLayouts.h>
#include <FancyZonesLib/FancyZonesData/DefaultLayouts.h>
#include <FancyZonesLib/FancyZonesData/DockLayouts.h>
#include <FancyZonesLib/DecisionJournal.h>
#include <FancyZonesLib/SceneStore.h>
#include <common/utils/elevation.h>

#include <appmodel.h>
#include <atomic>
#include <thread>
#include <shlwapi.h>
#include <FancyZonesLib/FancyZonesData/LastUsedVirtualDesktop.h>
#include <FancyZonesLib/FancyZonesData/LayoutHotkeys.h>
#include <FancyZonesLib/FancyZonesData/LayoutTemplates.h>
#include <FancyZonesLib/FancyZonesWindowProcessing.h>
#include <FancyZonesLib/FancyZonesWindowProperties.h>
#include <FancyZonesLib/FancyZonesWinHookEventIDs.h>
#include <FancyZonesLib/KeyboardInput.h>
#include <FancyZonesLib/MonitorUtils.h>
#include <FancyZonesLib/on_thread_executor.h>
#include <FancyZonesLib/Settings.h>
#include <FancyZonesLib/SettingsObserver.h>
#include <FancyZonesLib/StageKeys.h>
#include <FancyZonesLib/StageMode.h>
#include <FancyZonesLib/trace.h>
#include <FancyZonesLib/util.h>
#include <FancyZonesLib/VirtualDesktop.h>
#include <FancyZonesLib/WindowMouseSnap.h>
#include <FancyZonesLib/WindowUtils.h>
#include <FancyZonesLib/WorkArea.h>
#include <FancyZonesLib/WorkAreaConfiguration.h>

// A middle click on a title bar expands the window into the open space beside it. The click is not swallowed:
// Windows does nothing with a middle click on a title bar, and tabs (Chrome, Terminal) are no title bar to the hit test.
// The hook has its own thread: every mouse event in the system waits for it, and the main thread can be busy moving windows.
namespace MiddleClick
{
    HHOOK hook{};
    std::thread thread;
    std::atomic<DWORD> threadId{};
    HWND target{}; // Gets WM_PRIV_DOCK_EXPAND, set before the thread starts

    LRESULT CALLBACK Proc(int code, WPARAM wparam, LPARAM lparam) noexcept
    {
        if (code == HC_ACTION && wparam == WM_MBUTTONDOWN)
        {
            // No SendMessage here, a low-level hook must return at once: the main thread hit-tests the point
            // Not from remote tools or scripts that send their own middle clicks
            const auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lparam);
            if (info->flags & LLMHF_INJECTED)
            {
                return CallNextHookEx(hook, code, wparam, lparam);
            }

            PostMessageW(target, WM_PRIV_DOCK_EXPAND, 0, MAKELPARAM(info->pt.x, info->pt.y));
        }

        return CallNextHookEx(hook, code, wparam, lparam);
    }

    // On the main thread: whether the point is on the title bar of the window
    bool OnCaption(HWND root, POINT pt) noexcept
    {
        // Apps that draw their own title bar (Chrome, Terminal) answer on the child window under the cursor. Its answer stands:
        // the top level window can call a whole band a title bar, tabs included. It is asked only when the child lets the point through.
        const auto child = WindowFromPoint(pt);
        for (const auto window : { child, root })
        {
            // The point in the coordinates the window sees: an app that isn't per monitor DPI aware hit-tests scaled points
            POINT local = pt;
            PhysicalToLogicalPointForPerMonitorDPI(window, &local);
            DWORD_PTR hit = HTNOWHERE;
            if (!SendMessageTimeoutW(window, WM_NCHITTEST, 0, MAKELPARAM(local.x, local.y), SMTO_ABORTIFHUNG, 100, &hit))
            {
                return false;
            }

            if (hit == HTCAPTION)
            {
                return true;
            }

            if (window == root || (static_cast<LRESULT>(hit) != HTTRANSPARENT && hit != HTNOWHERE))
            {
                return false;
            }
        }

        return false;
    }

    void Hook(HWND window) noexcept
    {
#if defined(DISABLE_LOWLEVEL_HOOKS_WHEN_DEBUGGED)
        if (IsDebuggerPresent())
        {
            return;
        }
#endif
        if (thread.joinable())
        {
            return;
        }

        target = window;
        thread = std::thread([] {
            threadId = GetCurrentThreadId();
            hook = SetWindowsHookExW(WH_MOUSE_LL, Proc, GetModuleHandleW(nullptr), 0);
            if (!hook)
            {
                Logger::error(L"Failed to hook the mouse for middle clicks on title bars");
                return;
            }

            MSG message;
            while (GetMessageW(&message, nullptr, 0, 0) > 0)
            {
                DispatchMessageW(&message);
            }

            UnhookWindowsHookEx(hook);
            hook = nullptr;
        });
    }

    void Unhook() noexcept
    {
        if (thread.joinable())
        {
            // The thread may not have its queue yet: retry until the quit message lands
            while (!PostThreadMessageW(threadId, WM_QUIT, 0, 0) && thread.joinable() && WaitForSingleObject(thread.native_handle(), 10) == WAIT_TIMEOUT)
            {
            }

            thread.join();
        }
    }
}

enum class DisplayChangeType
{
    WorkArea,
    DisplayChange,
    VirtualDesktop,
    Initialization
};

constexpr const wchar_t* DisplayChangeTypeName (const DisplayChangeType type){
    switch (type)
    {
    case DisplayChangeType::WorkArea:
        return L"WorkArea";
    case DisplayChangeType::DisplayChange:
        return L"DisplayChange";
    case DisplayChangeType::VirtualDesktop:
        return L"VirtualDesktop";
    case DisplayChangeType::Initialization:
        return L"Initialization";
    default:
        return L"";
    }
}

// Non-localizable strings
namespace NonLocalizable
{
    const auto& ToolWindowClassName = DockCommands::WindowClassName;
    const wchar_t FZEditorExecutablePath[] = L"PowerToys.FancyZonesEditor.exe";
}

namespace
{
    // Layouts the mouse wheel cycles through while dragging: the ones with quick-switch
    // hotkeys assigned (in hotkey order); when fewer than two of those exist, all custom
    // layouts in the order they appear in the editor.
    std::vector<GUID> WheelCycleLayoutIds() noexcept
    {
        auto ids = LayoutHotkeys::instance().GetLayoutIds();
        std::erase_if(ids, [](const GUID& id) { return !CustomLayouts::instance().GetCustomLayoutData(id).has_value(); });

        if (ids.size() < 2)
        {
            ids = CustomLayouts::instance().GetLayoutIdsInOrder();
        }

        return ids;
    }

    constexpr UINT_PTR MonitorRotationCommitTimerId = 0x4D525443;
    constexpr UINT MonitorRotationCommitDelayMillis = 760;

    constexpr UINT_PTR CaptionButtonsTimerId = 0x43425455;
    constexpr UINT CaptionButtonsRefreshMillis = 100; // Nothing reports a window that moved by itself outside a drag, so the buttons are polled

    constexpr UINT_PTR DockClaimTimerId = 0x444B434C;
    constexpr UINT DockClaimRetryMillis = 500;

    // A new window is looked at until it can be docked: it may start hidden, or the shell may not know it yet
    constexpr UINT_PTR DockNewWindowTimerId = 0x444B4E57;
    constexpr UINT DockNewWindowRetryMillis = 250;
    constexpr ULONGLONG DockNewWindowWaitMillis = 5000;
    constexpr ULONGLONG DockNewWindowHiddenWaitMillis = 30000; // An app that opens cloaked (a cold start) gets this long to show itself

    constexpr UINT_PTR DockSaveTimerId = 0x444B5356;
    constexpr UINT DockSaveDelayMillis = 1000;

    // Stage mode: the timer of its runtime, and the one that starts it a moment after the desktop scroll has returned its windows
    constexpr UINT_PTR StageTimerId = 0x53544731;
    constexpr UINT_PTR StageEnterTimerId = 0x53544732;
    constexpr UINT_PTR StageDragTimerId = 0x53544733; // live feedback of an edge drag, ~25 Hz
    constexpr UINT StageEnterDelayMillis = 700;

    // wparam of WM_PRIV_SNAP_HOTKEY; lparam is the key for the first two and the pixels for the last two
    constexpr WPARAM DockKeyMove = 0;
    constexpr WPARAM DockKeyFocus = 1;
    constexpr WPARAM DockKeyFlip = 2;
    constexpr WPARAM DockKeyGrowWidth = 3;
    constexpr WPARAM DockKeyGrowHeight = 4;
    constexpr WPARAM DockKeyPage = 5; // Shift+Win+Up/Down on a Stage page: take the window to the page above or below

    struct WindowRotationSnapshot
    {
        HWND window{};
        HMONITOR sourceMonitor{};
        RECT sourceRect{};
    };

    std::optional<size_t> FindMonitorIndex(HMONITOR monitor, const std::vector<std::pair<HMONITOR, RECT>>& monitors) noexcept
    {
        const auto iter = std::find_if(monitors.begin(), monitors.end(), [monitor](const auto& entry) {
            return entry.first == monitor;
        });

        if (iter == monitors.end())
        {
            return std::nullopt;
        }

        return static_cast<size_t>(std::distance(monitors.begin(), iter));
    }

    std::vector<WindowRotationSnapshot> CollectWindowRotationSnapshots()
    {
        std::vector<WindowRotationSnapshot> windows;
        EnumWindows(
            [](HWND window, LPARAM param) -> BOOL {
                if (!FancyZonesWindowProcessing::IsProcessableManually(window))
                {
                    return TRUE;
                }

                RECT rect{};
                if (!GetWindowRect(window, &rect) || rect.left == rect.right || rect.top == rect.bottom)
                {
                    return TRUE;
                }

                auto sourceMonitor = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
                if (!sourceMonitor)
                {
                    return TRUE;
                }

                auto& snapshots = *reinterpret_cast<std::vector<WindowRotationSnapshot>*>(param);
                snapshots.push_back({ .window = window, .sourceMonitor = sourceMonitor, .sourceRect = rect });
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&windows));

        return windows;
    }

    constexpr bool IsRotationPreviewReleaseKey(DWORD vkCode) noexcept
    {
        return vkCode == VK_LWIN || vkCode == VK_RWIN || vkCode == VK_CONTROL || vkCode == VK_LCONTROL || vkCode == VK_RCONTROL || vkCode == VK_MENU || vkCode == VK_LMENU || vkCode == VK_RMENU || vkCode == VK_SHIFT || vkCode == VK_LSHIFT || vkCode == VK_RSHIFT;
    }

    constexpr bool IsWinKey(DWORD vkCode) noexcept
    {
        return vkCode == VK_LWIN || vkCode == VK_RWIN;
    }

    constexpr bool IsCtrlKey(DWORD vkCode) noexcept
    {
        return vkCode == VK_CONTROL || vkCode == VK_LCONTROL || vkCode == VK_RCONTROL;
    }

    constexpr bool IsAltKey(DWORD vkCode) noexcept
    {
        return vkCode == VK_MENU || vkCode == VK_LMENU || vkCode == VK_RMENU;
    }

    constexpr bool IsShiftKey(DWORD vkCode) noexcept
    {
        return vkCode == VK_SHIFT || vkCode == VK_LSHIFT || vkCode == VK_RSHIFT;
    }

    constexpr int DigitFromVkCode(DWORD vkCode) noexcept
    {
        if ('0' <= vkCode && vkCode <= '9')
        {
            return vkCode - '0';
        }

        if (VK_NUMPAD0 <= vkCode && vkCode <= VK_NUMPAD9)
        {
            return vkCode - VK_NUMPAD0;
        }

        return -1;
    }

    size_t GetMonitorDisplayNumber(HMONITOR monitor, size_t fallback) noexcept
    {
        MONITORINFOEX monitorInfo{};
        monitorInfo.cbSize = sizeof(MONITORINFOEX);
        if (!GetMonitorInfoW(monitor, &monitorInfo))
        {
            return fallback;
        }

        std::wstring deviceName = monitorInfo.szDevice;
        const auto digitStart = deviceName.find_last_not_of(L"0123456789");
        if (digitStart == std::wstring::npos || digitStart + 1 >= deviceName.size())
        {
            return fallback;
        }

        try
        {
            return static_cast<size_t>(std::stoul(deviceName.substr(digitStart + 1)));
        }
        catch (...)
        {
            return fallback;
        }
    }
}

namespace MonitorRotation
{
    LONG ScaleCoordinate(LONG value, LONG sourceStart, LONG sourceSize, LONG targetStart, LONG targetSize) noexcept
    {
        if (sourceSize == 0)
        {
            return targetStart;
        }

        return targetStart + MulDiv(value - sourceStart, targetSize, sourceSize);
    }

    RECT MapRectBetweenMonitorWorkAreas(const RECT& windowRect, const RECT& sourceWorkArea, const RECT& targetWorkArea) noexcept
    {
        const LONG sourceWidth = sourceWorkArea.right - sourceWorkArea.left;
        const LONG sourceHeight = sourceWorkArea.bottom - sourceWorkArea.top;
        const LONG targetWidth = targetWorkArea.right - targetWorkArea.left;
        const LONG targetHeight = targetWorkArea.bottom - targetWorkArea.top;

        return RECT{
            .left = ScaleCoordinate(windowRect.left, sourceWorkArea.left, sourceWidth, targetWorkArea.left, targetWidth),
            .top = ScaleCoordinate(windowRect.top, sourceWorkArea.top, sourceHeight, targetWorkArea.top, targetHeight),
            .right = ScaleCoordinate(windowRect.right, sourceWorkArea.left, sourceWidth, targetWorkArea.left, targetWidth),
            .bottom = ScaleCoordinate(windowRect.bottom, sourceWorkArea.top, sourceHeight, targetWorkArea.top, targetHeight),
        };
    }

    size_t GetRotatedMonitorIndex(size_t sourceIndex, size_t monitorCount, bool reverse) noexcept
    {
        if (reverse)
        {
            return sourceIndex == 0 ? monitorCount - 1 : sourceIndex - 1;
        }

        return (sourceIndex + 1) % monitorCount;
    }
}

struct FancyZones : public winrt::implements<FancyZones, IFancyZones, IFancyZonesCallback>, public SettingsObserver
{
public:
    FancyZones(HINSTANCE hinstance, std::function<void()> disableModuleCallbackFunction) noexcept :
        SettingsObserver({ SettingId::EditorHotkey, SettingId::WindowSwitching, SettingId::PrevTabHotkey, SettingId::NextTabHotkey, SettingId::SpanZonesAcrossMonitors, SettingId::MonitorRotation, SettingId::MonitorRotationHotkey, SettingId::ArrangeMode, SettingId::PageModes }),
        m_hinstance(hinstance),
        m_draggingState([this]() {
            PostMessageW(m_window, WM_PRIV_LOCATIONCHANGE, NULL, NULL);
        },
        [this](bool up) {
            // Swallow the wheel event only when a switch is actually going to happen, otherwise
            // the window under the cursor would become unscrollable for nothing
            const auto workArea = m_workAreaConfiguration.GetWorkAreaFromCursor();
            if (!workArea || !NextWheelLayout(*workArea, up).has_value())
            {
                return false;
            }

            PostMessageW(m_window, WM_PRIV_WHEEL_LAYOUT_SWITCH, up ? 1 : 0, NULL);
            return true;
        })
    {
        if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL))
        {
            Logger::warn("Failed to set main thread priority");
        }

        this->disableModuleCallback = std::move(disableModuleCallbackFunction);

        FancyZonesSettings::instance().LoadSettings();

        FancyZonesDataInstance().ReplaceZoneSettingsFileFromOlderVersions();
        LayoutTemplates::instance().LoadData();
        CustomLayouts::instance().LoadData();
        LayoutHotkeys::instance().LoadData();
        AppliedLayouts::instance().LoadData();
        AppZoneHistory::instance().LoadData();
        DefaultLayouts::instance().LoadData();
        LastUsedVirtualDesktop::instance().LoadData();
    }

    // IFancyZones
    IFACEMETHODIMP_(void)
    Run() noexcept;
    IFACEMETHODIMP_(void)
    Destroy() noexcept;

    IFACEMETHODIMP_(void)
    HandleWinHookEvent(const WinHookEvent* data) noexcept
    {
        const auto wparam = reinterpret_cast<WPARAM>(data->hwnd);
        const LONG lparam = 0;
        switch (data->event)
        {
        case EVENT_SYSTEM_MOVESIZESTART:
            PostMessageW(m_window, WM_PRIV_MOVESIZESTART, wparam, lparam);
            break;
        case EVENT_SYSTEM_MOVESIZEEND:
            PostMessageW(m_window, WM_PRIV_MOVESIZEEND, wparam, lparam);
            break;
        case EVENT_OBJECT_LOCATIONCHANGE:
            PostMessageW(m_window, WM_PRIV_LOCATIONCHANGE, wparam, lparam);
            break;
        case EVENT_OBJECT_NAMECHANGE:
            PostMessageW(m_window, WM_PRIV_NAMECHANGE, wparam, lparam);
            break;

        case EVENT_OBJECT_UNCLOAKED:
        case EVENT_OBJECT_SHOW:
        case EVENT_OBJECT_CREATE:
            if (data->idObject == OBJID_WINDOW)
            {
                PostMessageW(m_window, WM_PRIV_WINDOWCREATED, wparam, lparam);
                if (data->event == EVENT_OBJECT_CREATE)
                {
                    PostMessageW(m_window, WM_PRIV_DOCK_NEW_WINDOW, wparam, lparam);
                }
            }
            break;

        case EVENT_OBJECT_DESTROY:
            if (data->idObject == OBJID_WINDOW)
            {
                PostMessageW(m_window, WM_PRIV_WINDOWDESTROYED, wparam, lparam);
            }
            break;

        case EVENT_SYSTEM_FOREGROUND:
            PostMessageW(m_window, WM_PRIV_CAPTION_BUTTONS_REFRESH, wparam, 0); // wparam: the window that took the foreground
            break;

        case EVENT_SYSTEM_MINIMIZESTART:
            PostMessageW(m_window, WM_PRIV_DOCK_VISIBILITY, wparam, TRUE);
            break;
        case EVENT_SYSTEM_MINIMIZEEND:
            PostMessageW(m_window, WM_PRIV_DOCK_VISIBILITY, wparam, FALSE);
            break;
        case EVENT_OBJECT_HIDE:
        case EVENT_OBJECT_CLOAKED:
            if (data->idObject == OBJID_WINDOW)
            {
                PostMessageW(m_window, WM_PRIV_DOCK_VISIBILITY, wparam, FALSE);
            }
            break;
        }
    }

    IFACEMETHODIMP_(void)
    VirtualDesktopChanged() noexcept;
    IFACEMETHODIMP_(bool)
    OnKeyDown(PKBDLLHOOKSTRUCT info) noexcept;
    IFACEMETHODIMP_(bool)
    OnKeyUp(PKBDLLHOOKSTRUCT info) noexcept;

    void MoveSizeStart(HWND window, HMONITOR monitor);
    void MoveSizeUpdate(HMONITOR monitor, POINT const& ptScreen);
    void MoveSizeEnd();
    void DockResizeFollow();
    void AbortMoveSize();

    void WindowCreated(HWND window) noexcept;
    void ToggleEditor() noexcept;

    LRESULT WndProc(HWND, UINT, WPARAM, LPARAM) noexcept;
    void OnKeyboardInput(WPARAM flags, HRAWINPUT hInput) noexcept;
    void OnDisplayChange(DisplayChangeType changeType) noexcept;
    bool AddWorkArea(HMONITOR monitor, const FancyZonesDataTypes::WorkAreaId& id, const FancyZonesUtils::Rect& rect) noexcept;

protected:
    static LRESULT CALLBACK s_WndProc(HWND, UINT, WPARAM, LPARAM) noexcept;

private:
    void UpdateWorkAreas(bool updateWindowPositions) noexcept;
    bool ShouldWorkAreasBeRecreated(const std::vector<FancyZonesDataTypes::MonitorId>& monitors, const GUID& virtualDesktop, const std::unordered_map<HMONITOR, std::unique_ptr<WorkArea>>& workAreas) noexcept;
    void CycleWindows(bool reverse) noexcept;
    void RotateWindowsAcrossMonitors(bool reverse) noexcept;
    void ShowMonitorRotationPreview(std::optional<bool> reverse = std::nullopt, bool animateRotation = false) noexcept;
    void HideMonitorRotationPreview() noexcept;
    void EnsureMonitorRotationContentNumbers(const std::vector<std::pair<HMONITOR, RECT>>& monitors) noexcept;
    void RotateMonitorRotationContentNumbers(bool reverse) noexcept;
    bool IsMonitorRotationActivatorKey(DWORD vkCode) const noexcept;
    bool IsMonitorRotationChordDown() const noexcept;

    void SyncVirtualDesktops() noexcept;

    void UpdateHotkey(int hotkeyId, const PowerToysSettings::HotkeyObject& hotkeyObject, bool enable) noexcept;
    
    bool MoveToAppLastZone(HWND window, HMONITOR monitor, GUID currentVirtualDesktop) noexcept;

    void RefreshLayouts() noexcept;
    void ApplyQuickLayout(int key) noexcept;
    void CycleLayoutByWheel(bool reverse) noexcept;
    std::optional<LayoutData> NextWheelLayout(const WorkArea& workArea, bool reverse) const noexcept;
    void SwitchLayout(WorkArea* workArea, const LayoutData& layout) noexcept;
    void FlashZones() noexcept;

    void DockClaim(HWND window) noexcept;
    void DockVisibility(HWND window, bool minimizing) noexcept;
    void DockSlot(int key, bool save) noexcept;
    void DockMoveByKey(DWORD vkCode) noexcept;
    void DockExpand(HWND window, POINT click) noexcept; // A middle click at that point, on the window or not
    void DockKey(WPARAM kind, LONG pixels) noexcept;
    void DockNewWindows() noexcept;
    bool DockAuto(HWND window) noexcept;
    void DockMoveWindow(HWND window, Dock::Edge edge) noexcept;
    bool DockMoveInLayout(HWND window, Dock::Edge edge) noexcept; // False: up or down, and nowhere to go on this page
    void DockMoveToPage(HWND window, Dock::Edge edge) noexcept;
    bool CanDockMove(HWND window) const noexcept;
    void UpdateCaptionButtons() noexcept;
    // Per-page modes: which monitors are in Stage now (their current page's mode); restarts Stage when that changed or force is set
    void RefreshPageModes(bool force = false) noexcept;
    void SyncCaptionButtonsTimer() noexcept;
    void DockFocusByKey(DWORD vkCode) noexcept;
    bool DockCommand(const std::wstring& verb, const std::wstring& name) noexcept;
    void DockLoad(std::wstring name) noexcept;
    bool IsDocked(HWND window) const noexcept;

    HMONITOR WorkAreaKeyFromWindow(HWND window) noexcept;

    virtual void SettingsUpdate(SettingId type) override;

    const HINSTANCE m_hinstance{};

    HWND m_window{};
    std::unique_ptr<WindowMouseSnap> m_windowMouseSnapper{};
    HWND m_resizedWindow{}; // Window being resized by the user
    RECT m_resizedWindowRect{}; // Its frame when the resize started
    RECT m_resizePreviewRect{}; // Its frame the last time the neighbors followed it live
    bool m_dockClaimPending{}; // The claim of the slots kept for apps is about to be tried again
    StageKeys::Gate m_stageKeyGate; // The stage chords that were swallowed (their key-up is swallowed too) and the actions waiting
    bool m_stageMaskSent{}; // A mask key went out during this Win press
    DWORD m_dockSlotKey{}; // Key of the dock hotkey that is held down, for those that act once per press
    struct DockNewWindow
    {
        HWND window;
        ULONGLONG until; // Pushed back while the window is still cloaked
        ULONGLONG hiddenUntil; // But no further than this
    };
    std::vector<DockNewWindow> m_dockNewWindows; // Windows waiting to be docked
    std::wstring m_dockLoadName; // Named dock layout to load on WM_PRIV_DOCK_LOAD, empty when none is pending
    std::map<std::wstring, ULONGLONG> m_dockLaunched; // Apps started by a named layout, and when
    std::unique_ptr<DockCaptionButtons::Overlays> m_captionButtons;
    std::unique_ptr<DesktopScroll> m_desktopScroll;
    std::unique_ptr<StageMode> m_stageMode;
    std::unique_ptr<DockMotion> m_dockMotion;
    HWND m_dockCarried{}; // Docked, on its way to another page, where it docks on the same side
    Dock::Edge m_dockCarriedSide{};
    WorkAreaConfiguration m_workAreaConfiguration;
    DraggingState m_draggingState;
    bool m_monitorRotationPreviewActive = false;
    MonitorRotation::KeyState m_monitorRotationKeyState;
    std::optional<bool> m_pendingMonitorRotationReverse;
    std::unordered_map<HMONITOR, size_t> m_monitorRotationContentNumbers;

    wil::unique_handle m_terminateEditorEvent; // Handle of FancyZonesEditor.exe we launch and wait on

    OnThreadExecutor m_dpiUnawareThread;

    // If non-recoverable error occurs, trigger disabling of entire FancyZones.
    static std::function<void()> disableModuleCallback;

    // Did we terminate the editor or was it closed cleanly?
    enum class EditorExitKind : byte
    {
        Exit,
        Terminate
    };

    // IDs used to register hot keys (keyboard shortcuts).
    enum class HotkeyId : int
    {
        Editor = 1,
        NextTab = 2,
        PrevTab = 3,
    };
};

std::function<void()> FancyZones::disableModuleCallback = {};

// IFancyZones
IFACEMETHODIMP_(void)
FancyZones::Run() noexcept
{
    WNDCLASSEXW wcex{};
    wcex.cbSize = sizeof(WNDCLASSEX);
    wcex.lpfnWndProc = s_WndProc;
    wcex.hInstance = m_hinstance;
    wcex.lpszClassName = NonLocalizable::ToolWindowClassName;
    RegisterClassExW(&wcex);

    BufferedPaintInit();

    m_window = CreateWindowExW(WS_EX_TOOLWINDOW, NonLocalizable::ToolWindowClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, m_hinstance, this);
    if (!m_window)
    {
        Logger::critical(L"Failed to create FancyZones window");
        return;
    }

    // "Muntin.exe load <name>" from a shortcut works when this instance runs as administrator too. The handler checks its input.
    ChangeWindowMessageFilterEx(m_window, WM_COPYDATA, MSGFLT_ALLOW, nullptr);

    m_captionButtons = std::make_unique<DockCaptionButtons::Overlays>(m_hinstance, [this](HWND window, Dock::Edge edge) {
        // A window that can't be moved isn't brought to the front for nothing
        if (CanDockMove(window))
        {
            FancyZonesWindowUtils::SwitchToWindow(window);
            DockMoveWindow(window, edge);
            UpdateCaptionButtons();
        }
    });
    SyncCaptionButtonsTimer();

    m_stageMode = std::make_unique<StageMode>(m_window, StageTimerId, StageDragTimerId);
    if (Arrange::IsStage())
    {
        SetTimer(m_window, StageEnterTimerId, StageEnterDelayMillis, nullptr); // Started in stage mode
    }
    else
    {
        StageMode::RecoverStateFile(); // A run that was stopped in stage mode left its windows moved: back they go
    }

    m_dockMotion = std::make_unique<DockMotion>(m_hinstance);
    if (StageMotion::Enabled)
    {
        // m_stageMode is reset before m_dockMotion (Destroy), so the pointer outlives the hooks
        m_stageMode->SetMotion({ [motion = m_dockMotion.get()](const std::vector<HWND>& windows) { motion->Hold(windows); },
                                 [motion = m_dockMotion.get()](bool moved) { motion->Release(moved); },
                                 [motion = m_dockMotion.get()](const std::vector<DockMotion::Held>& windows) { return motion->Hold(windows); } });
    }

    m_desktopScroll = std::make_unique<DesktopScroll>(m_hinstance, [window = m_window](HMONITOR monitor, int page) {
        PostMessageW(window, WM_PRIV_DESKTOP_SCROLL, reinterpret_cast<WPARAM>(monitor), page);
    });

    if (!KeyboardInput::Initialize(m_window))
    {
        Logger::critical(L"Failed to register raw input device");
        return;
    }

    // The zone editor hotkey isn't registered: there is no zone editor, and the key would be taken from other apps
    UpdateHotkey(static_cast<int>(HotkeyId::PrevTab), FancyZonesSettings::settings().prevTabHotkey, false);
    UpdateHotkey(static_cast<int>(HotkeyId::NextTab), FancyZonesSettings::settings().nextTabHotkey, false);

    // Initialize COM. Needed for WMI monitor identifying
    HRESULT comInitHres = CoInitializeEx(0, COINIT_MULTITHREADED);
    if (FAILED(comInitHres))
    {
        Logger::error(L"Failed to initialize COM library. {}", get_last_error_or_default(comInitHres));
        return;
    }

    // Initialize security. Needed for WMI monitor identifying
    HRESULT comSecurityInitHres = CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL);
    if (FAILED(comSecurityInitHres))
    {
        Logger::error(L"Failed to initialize security. {}", get_last_error_or_default(comSecurityInitHres));
        return;
    }

    m_dpiUnawareThread.submit(OnThreadExecutor::task_t{ [] {
                          SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
                          SetThreadDpiHostingBehavior(DPI_HOSTING_BEHAVIOR_MIXED);
                      } })
        .wait();

    SyncVirtualDesktops();

    // id format of applied-layouts and app-zone-history was changed in 0.60
    auto monitors = MonitorUtils::IdentifyMonitors();
    AppliedLayouts::instance().AdjustWorkAreaIds(monitors);
    AppZoneHistory::instance().AdjustWorkAreaIds(monitors);

    PostMessage(m_window, WM_PRIV_INIT, 0, 0);
}

// IFancyZones
IFACEMETHODIMP_(void)
FancyZones::Destroy() noexcept
{
    if (m_window)
    {
        KillTimer(m_window, CaptionButtonsTimerId);
    }

    MiddleClick::Unhook();
    m_stageMode.reset(); // Puts every stage window back, and deletes the state file
    m_dockMotion.reset();
    m_desktopScroll.reset();
    DockLayouts::instance().SwitchPagesHome();
    m_captionButtons.reset();
    m_workAreaConfiguration.Clear();
    BufferedPaintUnInit();
    if (m_window)
    {
        DestroyWindow(m_window);
        m_window = nullptr;
    }

    CoUninitialize();
}

// IFancyZonesCallback
IFACEMETHODIMP_(void)
FancyZones::VirtualDesktopChanged() noexcept
{
    // VirtualDesktopChanged is called from a reentrant WinHookProc function, therefore we must postpone the actual logic
    // until we're in FancyZones::WndProc, which is not reentrant.
    PostMessage(m_window, WM_PRIV_VD_SWITCH, 0, 0);
}

void FancyZones::MoveSizeStart(HWND window, HMONITOR monitor)
{
    m_resizedWindow = nullptr;
    m_windowMouseSnapper = WindowMouseSnap::Create(window, m_workAreaConfiguration.GetAllWorkAreas());
    if (m_windowMouseSnapper)
    {
        if (FancyZonesSettings::settings().spanZonesAcrossMonitors)
        {
            monitor = NULL;
        }

        m_draggingState.Enable();
        m_draggingState.UpdateDraggingState();
        m_windowMouseSnapper->MoveSizeStart(monitor, m_draggingState.IsDragging());
    }
    else if (FancyZonesWindowUtils::IsCursorTypeIndicatingSizeEvent() && SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &m_resizedWindowRect, sizeof(m_resizedWindowRect))))
    {
        m_resizedWindow = window;
        m_resizePreviewRect = m_resizedWindowRect;
    }
}

void FancyZones::MoveSizeUpdate(HMONITOR monitor, POINT const& ptScreen)
{
    if (m_windowMouseSnapper)
    {
        if (FancyZonesSettings::settings().spanZonesAcrossMonitors)
        {
            monitor = NULL;
        }

        m_draggingState.UpdateDraggingState();
        m_windowMouseSnapper->MoveSizeUpdate(monitor, ptScreen, m_draggingState.IsDragging(), m_draggingState.IsSelectManyZonesState());
    }
}

// The docked neighbors of a window being resized follow its edges live; MoveSizeEnd commits the layout.
// Not throttled: a throttled last step would leave the neighbors behind while the mouse rests.
void FancyZones::DockResizeFollow()
{
    RECT rect{};
    if (FAILED(DwmGetWindowAttribute(m_resizedWindow, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect))) || EqualRect(&rect, &m_resizePreviewRect))
    {
        return;
    }

    m_resizePreviewRect = rect;
    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (workArea && workArea->DockResizePreview(m_resizedWindow, m_resizedWindowRect))
        {
            break;
        }
    }
}

void FancyZones::MoveSizeEnd()
{
    if (m_windowMouseSnapper)
    {
        m_windowMouseSnapper->MoveSizeEnd();
        m_windowMouseSnapper = nullptr;
    }

    if (m_resizedWindow)
    {
        // Resizing a docked window resizes its neighbors
        for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
        {
            if (workArea && workArea->DockResized(m_resizedWindow, m_resizedWindowRect))
            {
                break;
            }
        }

        m_resizedWindow = nullptr;
    }

    // Always disable dragging state, even if m_windowMouseSnapper was already null.
    // This prevents stuck drag state when a window is destroyed mid-drag.
    m_draggingState.Disable();
}

void FancyZones::AbortMoveSize()
{
    if (m_windowMouseSnapper)
    {
        m_windowMouseSnapper->Abort();
        m_windowMouseSnapper = nullptr;
    }

    m_draggingState.Disable();
}

bool FancyZones::MoveToAppLastZone(HWND window, HMONITOR monitor, GUID currentVirtualDesktop) noexcept
{
    const auto& workAreas = m_workAreaConfiguration.GetAllWorkAreas();
    WorkArea* workArea{ nullptr };
    ZoneIndexSet indexes{};

    if (monitor)
    {    
        if (workAreas.contains(monitor))
        {
            workArea = workAreas.at(monitor).get();
            if (workArea && workArea->UniqueId().virtualDesktopId == currentVirtualDesktop)
            {
                indexes = AppZoneHistory::instance().GetAppLastZoneIndexSet(window, workArea->UniqueId(), workArea->GetLayoutId());
            }
        }
        else
        {
            Logger::error(L"Unable to find work area for requested monitor on the active virtual desktop");
        }
    }
    else
    {
        for (const auto& [_, secondaryWorkArea] : workAreas)
        {
            if (secondaryWorkArea && secondaryWorkArea->UniqueId().virtualDesktopId == currentVirtualDesktop)
            {
                indexes = AppZoneHistory::instance().GetAppLastZoneIndexSet(window, secondaryWorkArea->UniqueId(), secondaryWorkArea->GetLayoutId());
                workArea = secondaryWorkArea.get();
                if (!indexes.empty())
                {
                    break;
                }
            }
        }
    }
    
    if (!indexes.empty() && workArea)
    {
        Trace::FancyZones::SnapNewWindowIntoZone(workArea->GetLayout().get(), workArea->GetLayoutWindows());
        workArea->Snap(window, indexes);

        return true;
    }

    return false;
}

void FancyZones::WindowCreated(HWND window) noexcept
{
    DockVisibility(window, false);
    DockClaim(window);

    // A claim fails while the shell doesn't know the new window yet (it isn't on any virtual desktop):
    // as long as a slot is kept for an app, the windows get another try a moment later
    if (!m_dockClaimPending && GetAncestor(window, GA_ROOT) == window)
    {
        for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
        {
            if (workArea && workArea->DockTree().HasSlotKeptForApp())
            {
                m_dockClaimPending = SetTimer(m_window, DockClaimTimerId, DockClaimRetryMillis, nullptr) != 0;
                break;
            }
        }
    }

    // Docking replaces zones, a new window goes to the slot kept for its app instead
    const bool moveToAppLastZone = false;
    const bool openOnActiveMonitor = FancyZonesSettings::settings().openWindowOnActiveMonitor;
    if (!moveToAppLastZone && !openOnActiveMonitor)
    {
        // Nothing to do here then.
        return;
    }

    if (!FancyZonesWindowProcessing::IsProcessableAutomatically(window))
    {
        return;
    }

    // Avoid already stamped (zoned) windows
    const bool isZoned = !FancyZonesWindowProperties::RetrieveZoneIndexProperty(window).empty();
    if (isZoned)
    {
        return;
    }

    HMONITOR primary = MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY);
    HMONITOR active = primary;

    POINT cursorPosition{};
    if (GetCursorPos(&cursorPosition))
    {
        active = MonitorFromPoint(cursorPosition, MONITOR_DEFAULTTOPRIMARY);
    }

    bool windowMovedToZone = false;
    auto currentVirtualDesktop = VirtualDesktop::instance().GetCurrentVirtualDesktopIdFromRegistry();
    if (moveToAppLastZone)
    {
        if (FancyZonesSettings::settings().spanZonesAcrossMonitors)
        {
            windowMovedToZone = MoveToAppLastZone(window, nullptr, currentVirtualDesktop);
        }
        else
        {
            // Search application history on currently active monitor.
            windowMovedToZone = MoveToAppLastZone(window, active, currentVirtualDesktop);

            if (!windowMovedToZone && primary != active)
            {
                // Search application history on primary monitor.
                windowMovedToZone = MoveToAppLastZone(window, primary, currentVirtualDesktop);
            }

            if (!windowMovedToZone)
            {
                // Search application history on remaining monitors.
                windowMovedToZone = MoveToAppLastZone(window, nullptr, currentVirtualDesktop);
            }
        }
    }
    

    // Open on active monitor if window wasn't zoned
    if (openOnActiveMonitor && !windowMovedToZone)
    {
        // window is recreated after switching virtual desktop
        // avoid moving already opened windows after switching vd
        bool isMoved = FancyZonesWindowProperties::RetrieveMovedOnOpeningProperty(window);
        if (!isMoved)
        {
            FancyZonesWindowProperties::StampMovedOnOpeningProperty(window);
            m_dpiUnawareThread.submit(OnThreadExecutor::task_t{ [&] { MonitorUtils::OpenWindowOnActiveMonitor(window, active); } }).wait();
        }
    }
}

// IFancyZonesCallback
IFACEMETHODIMP_(bool)
FancyZones::OnKeyDown(PKBDLLHOOKSTRUCT info) noexcept
{
    m_monitorRotationKeyState.Update(info->vkCode, true);

    // Return true to swallow the keyboard event
    bool const shift = GetAsyncKeyState(VK_SHIFT) & 0x8000;
    bool const win = GetAsyncKeyState(VK_LWIN) & 0x8000 || GetAsyncKeyState(VK_RWIN) & 0x8000;
    bool const alt = GetAsyncKeyState(VK_MENU) & 0x8000;
    bool const ctrl = GetAsyncKeyState(VK_CONTROL) & 0x8000;
    if (IsMonitorRotationChordDown())
    {
        if (!m_monitorRotationPreviewActive)
        {
            m_monitorRotationPreviewActive = true;
            PostMessageW(m_window, WM_PRIV_MONITOR_ROTATION_PREVIEW_SHOW, 0, 0);
        }

        if (info->vkCode == VK_LEFT || info->vkCode == VK_RIGHT)
        {
            if (!m_pendingMonitorRotationReverse.has_value())
            {
                const bool reverse = info->vkCode == VK_LEFT;
                PostMessageW(m_window, WM_PRIV_MONITOR_ROTATION_PREVIEW_ROTATE, static_cast<WPARAM>(reverse), 0);
            }

            m_monitorRotationKeyState.Consume(info->vkCode);
            return true;
        }

        if (IsMonitorRotationActivatorKey(info->vkCode))
        {
            m_monitorRotationKeyState.Consume(info->vkCode);
            return true;
        }

        if (IsRotationPreviewReleaseKey(info->vkCode))
        {
            return false;
        }
    }
    else if (m_monitorRotationPreviewActive)
    {
        m_monitorRotationPreviewActive = false;
        PostMessageW(m_window, WM_PRIV_MONITOR_ROTATION_PREVIEW_HIDE, 0, 0);
    }

    // Stage mode keys: only these chords, only when Stage holds the foreground window (or the last held one while the shell has the focus).
    // Everything else, and the dock keys below, are not touched in stage mode.
    if (Arrange::AnyStage() && m_stageMode && m_stageMode->Active())
    {
        m_stageKeyGate.Prune([](uint32_t vk) { return (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0; }, info->vkCode); // A key-up the hook never saw
        const auto action = StageKeys::Lookup(StageKeys::DefaultBindings(), StageKeys::Mods(win, shift, ctrl, alt), info->vkCode);
        StageKeys::Action usable = StageKeys::Action::None;
        HWND target = nullptr;
        if (action != StageKeys::Action::None)
        {
            target = m_stageMode->KeyTarget();
            usable = target ? action : StageKeys::Action::None;
        }

        const auto decision = m_stageKeyGate.OnDown(usable, info->vkCode);
        if (decision.fire)
        {
            PostMessageW(m_window, WM_PRIV_STAGE_KEY, static_cast<WPARAM>(usable), reinterpret_cast<LPARAM>(target));
        }

        if (decision.swallow)
        {
            return true;
        }
    }

    // Shift+Win+arrows move the foreground window in the dock layout
    const bool dockKeys = !Arrange::IsStageFor(GetForegroundWindow()); // Stage mode freezes the dock trees: the dock keys keep their Windows meaning
    if (dockKeys && win && shift && !ctrl && !alt && FancyZonesSettings::settings().overrideSnapHotkeys)
    {
        if (info->vkCode == VK_LEFT || info->vkCode == VK_RIGHT || info->vkCode == VK_UP || info->vkCode == VK_DOWN)
        {
            if (FancyZonesWindowProcessing::IsProcessableManually(GetForegroundWindow()))
            {
                PostMessageW(m_window, WM_PRIV_SNAP_HOTKEY, 0, info->vkCode);
                return true;
            }
        }
    }

    // Per-page modes: a Stage page has no dock keys, but the page keys still take its window to the page above or below
    // (otherwise a window carried to a Stage page could not come back)
    if (!dockKeys && Arrange::MonitorIsStage && win && shift && !ctrl && !alt && FancyZonesSettings::settings().overrideSnapHotkeys &&
        (info->vkCode == VK_UP || info->vkCode == VK_DOWN) && FancyZonesWindowProcessing::IsProcessableManually(GetForegroundWindow()))
    {
        PostMessageW(m_window, WM_PRIV_SNAP_HOTKEY, DockKeyPage, info->vkCode);
        return true;
    }

    // Win+arrows move the focus from a docked window to the docked window on that side
    if (dockKeys && win && !shift && !ctrl && !alt && FancyZonesSettings::settings().overrideSnapHotkeys)
    {
        if ((info->vkCode == VK_LEFT || info->vkCode == VK_RIGHT || info->vkCode == VK_UP || info->vkCode == VK_DOWN) && IsDocked(GetForegroundWindow()))
        {
            PostMessageW(m_window, WM_PRIV_SNAP_HOTKEY, TRUE, info->vkCode);
            return true;
        }
    }

    // Win+J turns the split of a docked window. Win+minus and Win+plus resize it: its width, with Shift its height; by a little with Alt,
    // by a lot with Ctrl. They repeat while held, and on any other window the keys keep their Windows meaning.
    if (dockKeys && win && FancyZonesSettings::settings().overrideSnapHotkeys && !m_windowMouseSnapper)
    {
        const bool grow = info->vkCode == VK_OEM_PLUS || info->vkCode == VK_ADD;
        const bool shrink = info->vkCode == VK_OEM_MINUS || info->vkCode == VK_SUBTRACT;
        if ((grow || shrink) && IsDocked(GetForegroundWindow()))
        {
            const LONG step = alt ? 25 : ctrl ? 300 : 100;
            PostMessageW(m_window, WM_PRIV_SNAP_HOTKEY, shift ? DockKeyGrowHeight : DockKeyGrowWidth, static_cast<LPARAM>(grow ? step : -step));
            return true;
        }

        if (info->vkCode == 'J' && !shift && !ctrl && !alt && IsDocked(GetForegroundWindow()))
        {
            if (m_dockSlotKey != info->vkCode)
            {
                m_dockSlotKey = info->vkCode;
                PostMessageW(m_window, WM_PRIV_SNAP_HOTKEY, DockKeyFlip, 0);
            }

            return true;
        }
    }

    if (dockKeys && win && ctrl && alt)
    {
        const int digit = DigitFromVkCode(info->vkCode);
        // Win+Ctrl+Alt+Shift+digit saves the dock layout, Win+Ctrl+Alt+digit recalls it.
        // The digit isn't swallowed when there is nothing to recall.
        if (digit != -1 && (shift || DockLayouts::instance().HasSlot(digit)))
        {
            // Not while a window is dragged (Shift is held to dock), and once per key press
            if (!m_windowMouseSnapper && m_dockSlotKey != info->vkCode)
            {
                m_dockSlotKey = info->vkCode;
                PostMessageW(m_window, WM_PRIV_DOCK_SLOT, shift, digit);
            }

            return true;
        }
    }

    if (FancyZonesSettings::settings().quickLayoutSwitch)
    {
        int digitPressed = -1;
        if ('0' <= info->vkCode && info->vkCode <= '9')
        {
            digitPressed = info->vkCode - '0';
        }
        else if (VK_NUMPAD0 <= info->vkCode && info->vkCode <= VK_NUMPAD9)
        {
            digitPressed = info->vkCode - VK_NUMPAD0;
        }

        bool dragging = m_draggingState.IsDragging();
        bool changeLayoutWhileNotDragging = !dragging && !shift && win && ctrl && alt && digitPressed != -1;
        // Require Win+Ctrl+Alt even while dragging to prevent accidental layout switches
        // when drag state is stuck (root cause of #410 "steals number keys")
        bool changeLayoutWhileDragging = dragging && win && ctrl && alt && digitPressed != -1;

        if (changeLayoutWhileNotDragging || changeLayoutWhileDragging)
        {
            auto layoutId = LayoutHotkeys::instance().GetLayoutId(digitPressed);
            if (layoutId.has_value())
            {
                PostMessageW(m_window, WM_PRIV_QUICK_LAYOUT_KEY, 0, static_cast<LPARAM>(digitPressed));
                Trace::FancyZones::QuickLayoutSwitched(changeLayoutWhileNotDragging);
                return true;
            }
        }
    }

    // Only suppress the bare Shift key itself during drag (used for drag-toggle).
    // Do NOT swallow Shift+<other key> combos - that steals keystrokes from apps.
    if (m_windowMouseSnapper &&
        (info->vkCode == VK_LSHIFT || info->vkCode == VK_RSHIFT))
    {
        // Record the press before swallowing it. Returning 1 removes the key from the input stream
        // for every listener - including this module's own WM_INPUT handler, which is what normally
        // calls SetShiftState - so without this the zones could never be switched off with Shift.
        m_draggingState.SetShiftState(true);
        return true;
    }
    return false;
}

IFACEMETHODIMP_(bool)
FancyZones::OnKeyUp(PKBDLLHOOKSTRUCT info) noexcept
{
    const bool wasMonitorRotationPreviewActive = m_monitorRotationPreviewActive;
    const bool isActivatorKey = IsMonitorRotationActivatorKey(info->vkCode);
    const bool wasConsumed = m_monitorRotationKeyState.ReleaseWasConsumed(info->vkCode);
    if (info->vkCode == m_dockSlotKey)
    {
        m_dockSlotKey = 0;
    }
    m_monitorRotationKeyState.Update(info->vkCode, false);
    const bool stageUp = m_stageKeyGate.OnUp(info->vkCode); // The key-up of a swallowed stage chord key: no stuck key
    if (info->vkCode == VK_LWIN || info->vkCode == VK_RWIN)
    {
        m_stageMaskSent = false;
    }

    if (wasMonitorRotationPreviewActive && !IsMonitorRotationChordDown())
    {
        m_monitorRotationPreviewActive = false;
        PostMessageW(m_window, WM_PRIV_MONITOR_ROTATION_PREVIEW_HIDE, 0, 0);
        return isActivatorKey || wasConsumed || stageUp;
    }

    return wasConsumed || stageUp;
}

bool FancyZones::IsMonitorRotationChordDown() const noexcept
{
    if (!FancyZonesSettings::settings().monitorRotation)
    {
        return false;
    }

    const auto& hotkey = FancyZonesSettings::settings().monitorRotationHotkey;
    const bool winDown = m_monitorRotationKeyState.IsAnyDown({ VK_LWIN, VK_RWIN });
    const bool ctrlDown = m_monitorRotationKeyState.IsAnyDown({ VK_CONTROL, VK_LCONTROL, VK_RCONTROL });
    const bool altDown = m_monitorRotationKeyState.IsAnyDown({ VK_MENU, VK_LMENU, VK_RMENU });
    const bool shiftDown = m_monitorRotationKeyState.IsAnyDown({ VK_SHIFT, VK_LSHIFT, VK_RSHIFT });
    return hotkey.win_pressed() == winDown &&
           hotkey.ctrl_pressed() == ctrlDown &&
           hotkey.alt_pressed() == altDown &&
           hotkey.shift_pressed() == shiftDown &&
           m_monitorRotationKeyState.IsDown(hotkey.get_code());
}

bool FancyZones::IsMonitorRotationActivatorKey(DWORD vkCode) const noexcept
{
    return vkCode == FancyZonesSettings::settings().monitorRotationHotkey.get_code();
}

void FancyZones::ToggleEditor() noexcept
{
    _TRACER_;

    if (m_terminateEditorEvent)
    {
        SetEvent(m_terminateEditorEvent.get());
        return;
    }

    m_terminateEditorEvent.reset(CreateEvent(nullptr, true, false, nullptr));

    if (!EditorParameters::Save(m_workAreaConfiguration, m_dpiUnawareThread))
    {
        Logger::error(L"Failed to save editor startup parameters");
        return;
    }

    SHELLEXECUTEINFO sei{ sizeof(sei) };
    sei.fMask = { SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI };
    sei.lpFile = NonLocalizable::FZEditorExecutablePath;
    sei.lpParameters = L"";
    sei.nShow = SW_SHOWDEFAULT;
    ShellExecuteEx(&sei);
    Trace::FancyZones::EditorLaunched(1);

    // Launch the editor on a background thread
    // Wait for the editor's process to exit
    // Post back to the main thread to update
    std::thread waitForEditorThread([window = m_window, processHandle = sei.hProcess, terminateEditorEvent = m_terminateEditorEvent.get()]() {
        HANDLE waitEvents[2] = { processHandle, terminateEditorEvent };
        auto result = WaitForMultipleObjects(2, waitEvents, false, INFINITE);
        if (result == WAIT_OBJECT_0 + 0)
        {
            // Editor exited
            // Update any changes it may have made
            PostMessage(window, WM_PRIV_EDITOR, 0, static_cast<LPARAM>(EditorExitKind::Exit));
        }
        else if (result == WAIT_OBJECT_0 + 1)
        {
            // User hit Win+~ while editor is already running
            // Shut it down
            TerminateProcess(processHandle, 2);
            PostMessage(window, WM_PRIV_EDITOR, 0, static_cast<LPARAM>(EditorExitKind::Terminate));
        }
        CloseHandle(processHandle);
    });

    waitForEditorThread.detach();
}

LRESULT FancyZones::WndProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept
{
    switch (message)
    {
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wparam)
        {
            // This window has no WM_DESTROY -> PostQuitMessage path, so it
            // cannot use handle_stateless_session_end_message.
            PostQuitMessage(0);
        }
        return 0;

    case WM_HOTKEY:
    {
        if (wparam == static_cast<WPARAM>(HotkeyId::Editor))
        {
            ToggleEditor();
        }
        else if (wparam == static_cast<WPARAM>(HotkeyId::NextTab) || wparam == static_cast<WPARAM>(HotkeyId::PrevTab))
        {
            bool reverse = wparam == static_cast<WPARAM>(HotkeyId::PrevTab);
            CycleWindows(reverse);
        }
    }
    break;

    case WM_INPUT:
    {
        OnKeyboardInput(wparam, reinterpret_cast<HRAWINPUT>(lparam));
    }
    break;

    case WM_SETTINGCHANGE:
    {
        if (wparam == SPI_SETWORKAREA)
        {
            // Changes in taskbar position resulted in different size of work area.
            // Invalidate cached work-areas so they can be recreated with latest information.
            OnDisplayChange(DisplayChangeType::WorkArea);
        }
    }
    break;

    case WM_COPYDATA:
    {
        // A command from Muntin.exe started with arguments, see main.cpp
        const auto data = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
        if (!data || data->dwData != DockCommands::CopyDataId || !data->lpData || data->cbData % sizeof(wchar_t) != 0 || data->cbData > 4096)
        {
            return FALSE;
        }

        const std::wstring text(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t));
        const auto separator = text.find(L'\n');
        return separator != std::wstring::npos && DockCommands::IsValidName(text.substr(separator + 1)) && DockCommand(text.substr(0, separator), text.substr(separator + 1));
    }

    case WM_DISPLAYCHANGE:
    {
        // Display resolution changed. Invalidate cached work-areas so they can be recreated with latest information.
        OnDisplayChange(DisplayChangeType::DisplayChange);
    }
    break;

    default:
    {
        POINT ptScreen;
        GetPhysicalCursorPos(&ptScreen);

        if (message == WM_PRIV_SNAP_HOTKEY)
        {
            if (wparam == DockKeyFocus)
            {
                DockFocusByKey(static_cast<DWORD>(lparam));
            }
            else if (wparam == DockKeyMove)
            {
                DockMoveByKey(static_cast<DWORD>(lparam));
            }
            else if (wparam == DockKeyPage)
            {
                DockMoveToPage(GetForegroundWindow(), lparam == VK_UP ? Dock::Edge::Top : Dock::Edge::Bottom);
            }
            else
            {
                DockKey(wparam, static_cast<LONG>(lparam));
            }
        }
        else if (message == WM_PRIV_STAGE_STRIP_CLICK)
        {
            if (m_stageMode)
            {
                m_stageMode->StripClick(reinterpret_cast<HWND>(wparam));
            }
        }
        else if (message == WM_PRIV_STAGE_KEY)
        {
            m_stageKeyGate.Completed();
            const bool winDown = (GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000);
            if (StageKeys::ShouldMask(m_stageMaskSent, winDown))
            {
                // The chord's key was swallowed: a key between Win down and Win up stops Win from opening Start (as DesktopScroll does).
                // Not when Win is already up: that press has had its Start, and the next one still needs its mask.
                m_stageMaskSent = true;
                INPUT inputs[2]{};
                inputs[0].type = inputs[1].type = INPUT_KEYBOARD;
                inputs[0].ki.wVk = inputs[1].ki.wVk = 0xE8;
                inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(ARRAYSIZE(inputs), inputs, sizeof(INPUT));
            }

            if (m_stageMode)
            {
                m_stageMode->KeyAction(static_cast<StageKeys::Action>(wparam), reinterpret_cast<HWND>(lparam));
            }
        }
        else if (message == WM_PRIV_INIT)
        {
            OnDisplayChange(DisplayChangeType::Initialization);
            MiddleClick::Hook(m_window);
        }
        else if (message == WM_PRIV_DOCK_EXPAND && !Arrange::IsStageOn(MonitorFromPoint(POINT{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) }, MONITOR_DEFAULTTONEAREST)) && FancyZonesSettings::settings().dockMiddleClickExpand)
        {
            const POINT pt{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
            DockExpand(GetAncestor(WindowFromPoint(pt), GA_ROOT), pt);
        }
        else if (message == WM_PRIV_VD_SWITCH)
        {
            m_desktopScroll->ReturnAll();
            OnDisplayChange(DisplayChangeType::VirtualDesktop);
        }
        else if (message == WM_PRIV_EDITOR)
        {
            // Clean up the event either way
            m_terminateEditorEvent.release();
        }
        else if (message == WM_PRIV_MOVESIZESTART)
        {
            auto hwnd = reinterpret_cast<HWND>(wparam);
            // Stage mode: the drag is not dock-by-drag's, the stage follows it (a held window; others are left alone)
            if (m_stageMode && Arrange::AnyStage())
            {
                m_stageMode->DragStart(hwnd);
            }

            if (auto monitor = Arrange::IsStageOn(MonitorFromPoint(ptScreen, MONITOR_DEFAULTTONEAREST)) ? nullptr : MonitorFromPoint(ptScreen, MONITOR_DEFAULTTONULL))
            {
                MoveSizeStart(hwnd, monitor);
                MoveSizeUpdate(monitor, ptScreen);
            }
        }
        else if (message == WM_PRIV_MOVESIZEEND)
        {
            MoveSizeEnd();
            if (m_stageMode && Arrange::AnyStage())
            {
                m_stageMode->DragEnd(reinterpret_cast<HWND>(wparam)); // Swap, shared-edge resize or snap back; else it may have been dropped on the other monitor
            }
        }
        else if (message == WM_PRIV_LOCATIONCHANGE)
        {
            if (m_resizedWindow && reinterpret_cast<HWND>(wparam) == m_resizedWindow)
            {
                DockResizeFollow();
            }

            if (auto monitor = MonitorFromPoint(ptScreen, MONITOR_DEFAULTTONULL))
            {
                MoveSizeUpdate(monitor, ptScreen);
            }
        }
        else if (message == WM_PRIV_WINDOWCREATED)
        {
            auto hwnd = reinterpret_cast<HWND>(wparam);
            WindowCreated(hwnd);
            if (m_stageMode && Arrange::AnyStage())
            {
                m_stageMode->WindowAppeared(hwnd);
            }
        }
        else if (message == WM_PRIV_WINDOWDESTROYED)
        {
            auto hwnd = reinterpret_cast<HWND>(wparam);
            if (m_stageMode)
            {
                m_stageMode->WindowDestroyed(hwnd);
            }

            // If the destroyed window was being dragged, abort the drag without
            // snapping. Calling MoveSizeEnd() here would snap the now-destroyed
            // HWND into a zone and corrupt the layout state.
            if (m_windowMouseSnapper && m_windowMouseSnapper->GetDraggedWindow() == hwnd)
            {
                Logger::info(L"Window destroyed during drag - aborting drag");
                AbortMoveSize();
            }

            if (m_resizedWindow == hwnd)
            {
                m_resizedWindow = nullptr;
            }

            // The window can be docked on a virtual desktop that isn't the current one
            if (DockLayouts::instance().RemoveWindow(hwnd))
            {
                for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
                {
                    if (workArea)
                    {
                        workArea->ApplyDockLayout();
                    }
                }
            }
        }
        else if (message == WM_PRIV_DOCK_VISIBILITY)
        {
            const auto hwnd = reinterpret_cast<HWND>(wparam);
            DockVisibility(hwnd, lparam != 0);
            if (m_stageMode && Arrange::AnyStage())
            {
                m_stageMode->WindowVisibility(hwnd, lparam != 0);
            }

            // A window that was minimized when the slot kept for its app came up takes it once it is restored
            if (lparam == 0 && !DockLayouts::IsHidden(hwnd))
            {
                DockClaim(hwnd);
            }
        }
        else if (message == WM_PRIV_DESKTOP_SCROLL)
        {
            if (const auto monitor = reinterpret_cast<HMONITOR>(wparam))
            {
                if (auto workArea = m_workAreaConfiguration.GetWorkArea(monitor))
                {
                    DockLayouts::instance().SwitchPage(workArea->UniqueId(), static_cast<int>(lparam));
                    RefreshPageModes();
                    if (Arrange::MonitorIsStage && Arrange::IsStageOn(monitor))
                    {
                        // A Stage page: nothing is docked here. The window that was carried takes its place in the stage.
                        const auto landed = m_desktopScroll->TakeLandedWindow();
                        m_dockCarried = nullptr;
                        if (landed && m_stageMode && m_stageMode->Active())
                        {
                            m_stageMode->WindowAppeared(landed);
                        }
                    }
                    else if (const auto landed = m_desktopScroll->TakeLandedWindow(); landed && landed == m_dockCarried)
                    {
                        DockLayouts::instance().RemoveWindow(landed); // The page it left closes the gap when it is back
                        workArea->DockOnSide(landed, m_dockCarriedSide);
                        m_dockCarried = nullptr;
                    }
                    else
                    {
                        workArea->ApplyDockLayout();
                    }
                }
            }
            else
            {
                m_dockCarried = nullptr;
                DockLayouts::instance().SwitchPagesHome();
                RefreshPageModes();
                for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
                {
                    if (workArea)
                    {
                        workArea->ApplyDockLayout();
                    }
                }
            }

            UpdateCaptionButtons();
        }
        else if (message == WM_PRIV_DOCK_LOAD)
        {
            DockLoad(m_dockLoadName);
        }
        else if (message == WM_PRIV_DOCK_SLOT)
        {
            DockSlot(static_cast<int>(lparam), wparam != 0);
        }
        else if (message == WM_PRIV_LAYOUT_HOTKEYS_FILE_UPDATE)
        {
            LayoutHotkeys::instance().LoadData();
        }
        else if (message == WM_PRIV_LAYOUT_TEMPLATES_FILE_UPDATE)
        {
            LayoutTemplates::instance().LoadData();
        }
        else if (message == WM_PRIV_CUSTOM_LAYOUTS_FILE_UPDATE)
        {
            CustomLayouts::instance().LoadData();
            RefreshLayouts();
        }
        else if (message == WM_PRIV_APPLIED_LAYOUTS_FILE_UPDATE)
        {
            AppliedLayouts::instance().LoadData();
            RefreshLayouts();
        }
        else if (message == WM_PRIV_DEFAULT_LAYOUTS_FILE_UPDATE)
        {
            DefaultLayouts::instance().LoadData();
        }
        else if (message == WM_PRIV_QUICK_LAYOUT_KEY)
        {
            ApplyQuickLayout(static_cast<int>(lparam));
        }
        else if (message == WM_PRIV_WHEEL_LAYOUT_SWITCH)
        {
            // wheel up cycles backwards, wheel down cycles forward
            CycleLayoutByWheel(wparam != 0);
        }
        else if (message == WM_PRIV_MONITOR_ROTATION_PREVIEW_SHOW)
        {
            ShowMonitorRotationPreview();
        }
        else if (message == WM_PRIV_MONITOR_ROTATION_PREVIEW_HIDE)
        {
            HideMonitorRotationPreview();
        }
        else if (message == WM_PRIV_MONITOR_ROTATION_PREVIEW_ROTATE)
        {
            const bool reverse = static_cast<bool>(wparam);
            m_pendingMonitorRotationReverse = reverse;
            ShowMonitorRotationPreview(reverse, true);
            if (SetTimer(m_window, MonitorRotationCommitTimerId, MonitorRotationCommitDelayMillis, nullptr) == 0)
            {
                m_pendingMonitorRotationReverse.reset();
                ShowMonitorRotationPreview();
            }
        }
        else if (message == WM_PRIV_CAPTION_BUTTONS_REFRESH || (message == WM_TIMER && wparam == CaptionButtonsTimerId))
        {
            if (message == WM_PRIV_CAPTION_BUTTONS_REFRESH && m_stageMode && Arrange::AnyStage())
            {
                m_stageMode->ScheduleRehome(); // Posted on a foreground change: a window may have been moved to the other monitor
                m_stageMode->NoteForeground(reinterpret_cast<HWND>(wparam)); // The last managed foreground, for the keys
            }

            UpdateCaptionButtons();
        }
        else if (message == WM_PRIV_DOCK_NEW_WINDOW)
        {
            const auto created = reinterpret_cast<HWND>(wparam);
            if (!Arrange::IsStageFor(created) && FancyZonesSettings::settings().dockAutoTile && GetAncestor(created, GA_ROOT) == created)
            {
                if (m_dockNewWindows.empty())
                {
                    SetTimer(m_window, DockNewWindowTimerId, DockNewWindowRetryMillis, nullptr);
                }

                const auto now = GetTickCount64();
                m_dockNewWindows.push_back({ created, now + DockNewWindowWaitMillis, now + DockNewWindowHiddenWaitMillis });
            }
        }
        else if (message == WM_TIMER && wparam == StageTimerId)
        {
            if (m_stageMode)
            {
                m_stageMode->OnTimer();
            }
        }
        else if (message == WM_TIMER && wparam == StageDragTimerId)
        {
            if (m_stageMode)
            {
                m_stageMode->OnDragTimer();
            }
        }
        else if (message == WM_TIMER && wparam == StageEnterTimerId)
        {
            KillTimer(m_window, StageEnterTimerId);
            Logger::info(L"Stage: enter timer fired, stage mode is {}", Arrange::IsStage() ? L"on" : L"off");
            if (m_stageMode && Arrange::AnyStage())
            {
                m_stageMode->Enter();
            }
        }
        else if (message == WM_TIMER && wparam == DockNewWindowTimerId)
        {
            DockNewWindows();
        }
        else if (message == WM_TIMER && wparam == DockSaveTimerId)
        {
            KillTimer(m_window, DockSaveTimerId);
            DockLayouts::instance().SaveData();
        }
        else if (message == WM_TIMER && wparam == DockClaimTimerId)
        {
            KillTimer(m_window, DockClaimTimerId);
            m_dockClaimPending = false;
            for (const auto& desktopWindow : VirtualDesktop::instance().GetWindowsFromCurrentDesktop())
            {
                DockClaim(desktopWindow);
            }
        }
        else if (message == WM_TIMER && wparam == MonitorRotationCommitTimerId)
        {
            KillTimer(m_window, MonitorRotationCommitTimerId);
            if (m_pendingMonitorRotationReverse.has_value())
            {
                const bool reverse = *m_pendingMonitorRotationReverse;
                const bool shouldShowCommitPreview = m_monitorRotationPreviewActive && IsMonitorRotationChordDown();
                m_pendingMonitorRotationReverse.reset();
                RotateWindowsAcrossMonitors(reverse);
                RotateMonitorRotationContentNumbers(reverse);
                if (shouldShowCommitPreview)
                {
                    ShowMonitorRotationPreview();
                }
            }
        }
        else if (message == WM_PRIV_SETTINGS_CHANGED)
        {
            FancyZonesSettings::instance().LoadSettings();

            SyncCaptionButtonsTimer();

            if (m_stageMode)
            {
                m_stageMode->SettingsChanged(); // Gap, margins, layout, cut, rows
            }

            // The gap between docked windows may have changed
            for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
            {
                if (workArea)
                {
                    workArea->ApplyDockLayout();
                }
            }
        }
        else if (message == WM_PRIV_SAVE_EDITOR_PARAMETERS)
        {
            if (!EditorParameters::Save(m_workAreaConfiguration, m_dpiUnawareThread))
            {
                Logger::warn(L"Failed to save editor-parameters.json");
            }
        }
        else
        {
            return DefWindowProc(window, message, wparam, lparam);
        }
    }
    break;
    }
    return 0;
}

void FancyZones::OnKeyboardInput(WPARAM /*flags*/, HRAWINPUT hInput) noexcept
{
    auto input = KeyboardInput::OnKeyboardInput(hInput);
    if (!input.has_value())
    {
        return;
    }

    switch (input.value().vkKey)
    {
    case VK_SHIFT:
        {
            m_draggingState.SetShiftState(input.value().pressed);
        }
        break;
    default:
        break;
    }
}

void FancyZones::OnDisplayChange(DisplayChangeType changeType) noexcept
{
    Logger::info(L"Display changed, type: {}", DisplayChangeTypeName(changeType));

    if (m_stageMode)
    {
        m_stageMode->DisplayChanged();
    }

    bool updateWindowsPositions = false;

    switch (changeType)
    {
    case DisplayChangeType::WorkArea: // WorkArea size changed
    case DisplayChangeType::DisplayChange: // Resolution changed or display added
        updateWindowsPositions = FancyZonesSettings::settings().displayOrWorkAreaChange_moveWindows;
        break;
    case DisplayChangeType::VirtualDesktop: // Switched virtual desktop
        // The buttons of a window are a window of their own and stay on the desktop they were created on
        if (m_captionButtons)
        {
            m_captionButtons->Clear();
        }

        SyncVirtualDesktops();
        break;
    case DisplayChangeType::Initialization: // Initialization
        updateWindowsPositions = FancyZonesSettings::settings().zoneSetChange_moveWindows;
        break;
    default:
        break;
    }

    UpdateWorkAreas(updateWindowsPositions);
}

bool FancyZones::AddWorkArea(HMONITOR monitor, const FancyZonesDataTypes::WorkAreaId& id, const FancyZonesUtils::Rect& rect) noexcept
{
    auto virtualDesktopIdStr = FancyZonesUtils::GuidToString(id.virtualDesktopId);
    if (virtualDesktopIdStr)
    {
        Logger::debug(L"Add new work area on virtual desktop {}", virtualDesktopIdStr.value());
    }

    auto parentWorkAreaId = id;
    parentWorkAreaId.virtualDesktopId = LastUsedVirtualDesktop::instance().GetId();

    auto workArea = WorkArea::Create(m_hinstance, id, parentWorkAreaId, rect);
    if (!workArea)
    {
        Logger::error(L"Failed to create work area {}", id.toString());
        return false;
    }
    
    m_workAreaConfiguration.AddWorkArea(monitor, std::move(workArea));
    return true;
}

LRESULT CALLBACK FancyZones::s_WndProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept
{
    auto thisRef = reinterpret_cast<FancyZones*>(GetWindowLongPtr(window, GWLP_USERDATA));
    if (!thisRef && (message == WM_CREATE))
    {
        const auto createStruct = reinterpret_cast<LPCREATESTRUCT>(lparam);
        thisRef = static_cast<FancyZones*>(createStruct->lpCreateParams);
        SetWindowLongPtr(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(thisRef));
    }

    return thisRef ? thisRef->WndProc(window, message, wparam, lparam) :
                     DefWindowProc(window, message, wparam, lparam);
}

void FancyZones::UpdateWorkAreas(bool updateWindowPositions) noexcept
{
    Logger::debug(L"Update work areas, update windows positions: {}", updateWindowPositions);

    auto currentVirtualDesktop = VirtualDesktop::instance().GetCurrentVirtualDesktopIdFromRegistry();

    if (FancyZonesSettings::settings().spanZonesAcrossMonitors)
    {
        std::vector<FancyZonesDataTypes::MonitorId> monitors = { FancyZonesDataTypes::MonitorId{ .monitor = nullptr, .deviceId = { .id = ZonedWindowProperties::MultiMonitorName, .instanceId = ZonedWindowProperties::MultiMonitorInstance } } };
        if (ShouldWorkAreasBeRecreated(monitors, currentVirtualDesktop, m_workAreaConfiguration.GetAllWorkAreas()))
        {
            // WindowMouseSnap caches a raw WorkArea* in m_currentWorkArea and the
            // WorkArea map by reference. WorkAreaConfiguration::Clear() destroys
            // every unique_ptr<WorkArea> (and hence the inner ZonesOverlay and
            // its std::mutex). If a drag is in flight, the next MoveSizeUpdate
            // would dereference that dangling WorkArea* and lock the freed
            // mutex. Abort the active drag first so subsequent drag messages
            // hit the snapper's `if (m_windowMouseSnapper)` guard and no-op.
            AbortMoveSize();
            m_workAreaConfiguration.Clear();

            FancyZonesDataTypes::WorkAreaId workAreaId;
            workAreaId.virtualDesktopId = currentVirtualDesktop;
            workAreaId.monitorId = { .deviceId = { .id = ZonedWindowProperties::MultiMonitorName, .instanceId = ZonedWindowProperties::MultiMonitorInstance } };

            AddWorkArea(nullptr, workAreaId, FancyZonesUtils::GetAllMonitorsCombinedRect<&MONITORINFO::rcWork>());
        }
    }
    else
    {
        auto monitors = MonitorUtils::IdentifyMonitors();
        DockLayouts::instance().RekeyMonitors(monitors);
        const auto& workAreas = m_workAreaConfiguration.GetAllWorkAreas();

        if (ShouldWorkAreasBeRecreated(monitors, currentVirtualDesktop, workAreas))
        {
            // See comment above the matching Clear() in the span-zones branch.
            AbortMoveSize();
            m_workAreaConfiguration.Clear();
            for (const auto& monitor : monitors)
            {
                FancyZonesDataTypes::WorkAreaId workAreaId;
                workAreaId.virtualDesktopId = currentVirtualDesktop;
                workAreaId.monitorId = monitor;

                AddWorkArea(monitor.monitor, workAreaId, MonitorUtils::GetWorkAreaRect(monitor.monitor));
            }
        }
    }

    // The layouts weren't kept up to date while their virtual desktop wasn't the current one
    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (workArea)
        {
            DockLayouts::Refresh(workArea->DockTree());
        }
    }

    // Windows opened while FancyZones wasn't running take the slots kept for their apps
    for (const auto& window : VirtualDesktop::instance().GetWindowsFromCurrentDesktop())
    {
        DockClaim(window);
    }

    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (workArea)
        {
            workArea->ApplyDockLayout();
        }
    }

    RefreshPageModes();
}

void FancyZones::RefreshPageModes(bool force) noexcept
{
    const auto& settings = FancyZonesSettings::settings();
    std::map<HMONITOR, bool> next;
    bool any = false;
    if (settings.perPageModes)
    {
        const PageModes::Mode global{ settings.arrangeMode, settings.arrangeMode == 1 ? settings.stageLayout : std::wstring{} };
        for (const auto& [monitor, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
        {
            if (!workArea)
            {
                continue;
            }

            const auto id = workArea->UniqueId();
            const auto mode = settings.pageModes.Resolve(id.monitorId.toString(), DockLayouts::instance().Page(id), global);
            next[monitor] = mode.arrange == 1;
            any = any || mode.arrange == 1;
        }
    }

    const bool wasOn = Arrange::MonitorIsStage != nullptr;
    bool changed;
    {
        std::lock_guard guard(Arrange::PerPage::lock);
        changed = Arrange::PerPage::stage != next;
        Arrange::PerPage::stage = std::move(next);
    }

    Arrange::AnyMonitorStage = any;
    Arrange::MonitorIsStage = settings.perPageModes ? &Arrange::PerPage::Lookup : nullptr;
    if (m_stageMode)
    {
        m_stageMode->SetMonitorFilter(settings.perPageModes ? &Arrange::PerPage::Lookup : nullptr);
    }

    if (!force && !changed && wasOn == settings.perPageModes)
    {
        return;
    }

    // The monitors Stage owns changed: it lets go of its windows and takes the ones on its monitors again (a page that left
    // Stage gets its windows back where they were, as when the arrange mode is switched)
    Logger::info(L"Per-page modes: {} monitor(s) in Stage", any ? 1 : 0);
    AbortMoveSize();
    KillTimer(m_window, StageEnterTimerId);
    if (m_stageMode)
    {
        m_stageMode->Leave(true);
    }

    m_stageKeyGate.Reset();
    m_stageMaskSent = false;
    if (Arrange::AnyStage())
    {
        m_dockNewWindows.clear();
        KillTimer(m_window, DockNewWindowTimerId);
        SetTimer(m_window, StageEnterTimerId, StageEnterDelayMillis, nullptr);
    }

    UpdateCaptionButtons();
}

bool FancyZones::ShouldWorkAreasBeRecreated(const std::vector<FancyZonesDataTypes::MonitorId>& monitors, const GUID& virtualDesktop, const std::unordered_map<HMONITOR, std::unique_ptr<WorkArea>>& workAreas) noexcept
{
    if (monitors.size() != workAreas.size())
    {
        Logger::trace(L"Monitor was added or removed");
        return true;
    }

    for (const auto& monitor : monitors)
    {
        auto iter = workAreas.find(monitor.monitor);
        if (iter == workAreas.end())
        {
            Logger::trace(L"WorkArea not found");
            return true;
        }

        if (iter->second->UniqueId().monitorId.deviceId != monitor.deviceId)
        {
            Logger::trace(L"DeviceId changed");
            return true;
        }

        if (iter->second->UniqueId().monitorId.serialNumber != monitor.serialNumber)
        {
            Logger::trace(L"Serial number changed");
            return true;
        }

        if (iter->second->UniqueId().virtualDesktopId != virtualDesktop)
        {
            Logger::trace(L"Virtual desktop changed");
            return true;
        }

        const auto rect = monitor.monitor ? MonitorUtils::GetWorkAreaRect(monitor.monitor) : FancyZonesUtils::Rect(FancyZonesUtils::GetMonitorsCombinedRect<&MONITORINFOEX::rcWork>(FancyZonesUtils::GetAllMonitorRects<&MONITORINFOEX::rcWork>()));
        if (iter->second->GetWorkAreaRect() != rect)
        {
            Logger::trace(L"WorkArea size changed");
            return true;
        }
    }

    return false;
}

void FancyZones::CycleWindows(bool reverse) noexcept
{
    auto window = GetForegroundWindow();
    HMONITOR current = WorkAreaKeyFromWindow(window);

    auto workArea = m_workAreaConfiguration.GetWorkArea(current);
    if (workArea)
    {
        workArea->CycleWindows(window, reverse);
    }
}

void FancyZones::ShowMonitorRotationPreview(std::optional<bool> reverse, bool animateRotation) noexcept
{
    auto windows = CollectWindowRotationSnapshots();
    std::unordered_map<HMONITOR, std::vector<RECT>> windowRectsByMonitor;
    for (const auto& window : windows)
    {
        windowRectsByMonitor[window.sourceMonitor].push_back(window.sourceRect);
    }

    auto monitors = FancyZonesUtils::GetAllMonitorRects<&MONITORINFOEX::rcWork>();
    FancyZonesUtils::OrderMonitors(monitors);
    EnsureMonitorRotationContentNumbers(monitors);

    if (FancyZonesSettings::settings().spanZonesAcrossMonitors)
    {
        auto workArea = m_workAreaConfiguration.GetWorkArea(nullptr);
        if (workArea)
        {
            std::vector<RECT> allWindowRects;
            allWindowRects.reserve(windows.size());
            for (const auto& window : windows)
            {
                allWindowRects.push_back(window.sourceRect);
            }

            workArea->ShowMonitorRotationPreview(allWindowRects, 1, reverse, animateRotation);
        }

        m_monitorRotationPreviewActive = true;
        return;
    }

    for (const auto& [monitor, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (!workArea)
        {
            continue;
        }

        const auto iter = windowRectsByMonitor.find(monitor);
        const std::vector<RECT> emptyRects;
        const auto monitorNumberIter = m_monitorRotationContentNumbers.find(monitor);
        const size_t monitorNumber = monitorNumberIter != m_monitorRotationContentNumbers.end() ? monitorNumberIter->second : GetMonitorDisplayNumber(monitor, 1);
        workArea->ShowMonitorRotationPreview(iter != windowRectsByMonitor.end() ? iter->second : emptyRects, monitorNumber, reverse, animateRotation);
    }

    m_monitorRotationPreviewActive = true;
}

void FancyZones::EnsureMonitorRotationContentNumbers(const std::vector<std::pair<HMONITOR, RECT>>& monitors) noexcept
{
    if (monitors.empty())
    {
        m_monitorRotationContentNumbers.clear();
        return;
    }

    bool shouldReinitialize = m_monitorRotationContentNumbers.size() != monitors.size();
    if (!shouldReinitialize)
    {
        for (const auto& [monitor, _] : monitors)
        {
            if (!m_monitorRotationContentNumbers.contains(monitor))
            {
                shouldReinitialize = true;
                break;
            }
        }
    }

    if (!shouldReinitialize)
    {
        return;
    }

    m_monitorRotationContentNumbers.clear();
    for (size_t monitorIndex = 0; monitorIndex < monitors.size(); monitorIndex++)
    {
        m_monitorRotationContentNumbers[monitors[monitorIndex].first] = GetMonitorDisplayNumber(monitors[monitorIndex].first, monitorIndex + 1);
    }
}

void FancyZones::RotateMonitorRotationContentNumbers(bool reverse) noexcept
{
    auto monitors = FancyZonesUtils::GetAllMonitorRects<&MONITORINFOEX::rcWork>();
    FancyZonesUtils::OrderMonitors(monitors);
    EnsureMonitorRotationContentNumbers(monitors);

    if (monitors.size() < 2)
    {
        return;
    }

    std::unordered_map<HMONITOR, size_t> rotatedContentNumbers;
    for (size_t sourceIndex = 0; sourceIndex < monitors.size(); sourceIndex++)
    {
        const size_t targetIndex = MonitorRotation::GetRotatedMonitorIndex(sourceIndex, monitors.size(), reverse);
        rotatedContentNumbers[monitors[targetIndex].first] = m_monitorRotationContentNumbers[monitors[sourceIndex].first];
    }

    m_monitorRotationContentNumbers = std::move(rotatedContentNumbers);
}

void FancyZones::HideMonitorRotationPreview() noexcept
{
    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (workArea)
        {
            workArea->HideZones();
        }
    }

    m_monitorRotationPreviewActive = false;
    if (!m_pendingMonitorRotationReverse.has_value())
    {
        KillTimer(m_window, MonitorRotationCommitTimerId);
    }
}

void FancyZones::RotateWindowsAcrossMonitors(bool reverse) noexcept
{
    auto monitors = FancyZonesUtils::GetAllMonitorRects<&MONITORINFOEX::rcWork>();
    FancyZonesUtils::OrderMonitors(monitors);
    if (monitors.size() < 2)
    {
        Logger::info(L"Monitor rotation skipped: fewer than two monitors are available");
        return;
    }

    auto windows = CollectWindowRotationSnapshots();
    if (windows.empty())
    {
        Logger::info(L"Monitor rotation skipped: no processable windows found");
        return;
    }

    size_t movedWindows = 0;
    for (const auto& window : windows)
    {
        const auto sourceIndex = FindMonitorIndex(window.sourceMonitor, monitors);
        if (!sourceIndex.has_value())
        {
            continue;
        }

        const size_t targetIndex = MonitorRotation::GetRotatedMonitorIndex(*sourceIndex, monitors.size(), reverse);
        const RECT targetRect = MonitorRotation::MapRectBetweenMonitorWorkAreas(
            window.sourceRect,
            monitors[*sourceIndex].second,
            monitors[targetIndex].second);
        if (!FancyZonesWindowProperties::RetrieveZoneIndexProperty(window.window).empty())
        {
            if (auto workArea = m_workAreaConfiguration.GetWorkAreaFromWindow(window.window))
            {
                workArea->Unsnap(window.window);
            }
        }

        FancyZonesWindowUtils::SizeWindowToRect(window.window, targetRect, false);
        movedWindows++;
    }

    Logger::info(L"Rotated {} windows across {} monitors", movedWindows, monitors.size());
}

void FancyZones::SyncVirtualDesktops() noexcept
{
    // Explorer persists current virtual desktop identifier to registry on a per session basis,
    // but only after first virtual desktop switch happens. If the user hasn't switched virtual
    // desktops in this session value in registry will be empty and we will use default GUID in
    // that case (00000000-0000-0000-0000-000000000000).

    auto lastUsed = LastUsedVirtualDesktop::instance().GetId();
    auto current = VirtualDesktop::instance().GetCurrentVirtualDesktopIdFromRegistry();
    auto guids = VirtualDesktop::instance().GetVirtualDesktopIdsFromRegistry();

    if (current != lastUsed)
    {
        LastUsedVirtualDesktop::instance().SetId(current);
        LastUsedVirtualDesktop::instance().SaveData();
    }

    AppliedLayouts::instance().SyncVirtualDesktops(current, lastUsed, guids);
    AppZoneHistory::instance().SyncVirtualDesktops(current, lastUsed, guids);
    DockLayouts::instance().SyncVirtualDesktops(current, guids);
}

void FancyZones::UpdateHotkey(int hotkeyId, const PowerToysSettings::HotkeyObject& hotkeyObject, bool enable) noexcept
{
    if (!m_window)
    {
        return;
    }

    UnregisterHotKey(m_window, hotkeyId);

    if (!enable)
    {
        return;
    }

    auto modifiers = hotkeyObject.get_modifiers();
    auto code = hotkeyObject.get_code();
    auto result = RegisterHotKey(m_window, hotkeyId, modifiers, code);

    if (!result)
    {
        Logger::error(L"Failed to register hotkey: {}", get_last_error_or_default(GetLastError()));
    }
}

void FancyZones::SettingsUpdate(SettingId id)
{
    switch (id)
    {
    case SettingId::WindowSwitching:
    {
        UpdateHotkey(static_cast<int>(HotkeyId::PrevTab), FancyZonesSettings::settings().prevTabHotkey, false);
        UpdateHotkey(static_cast<int>(HotkeyId::NextTab), FancyZonesSettings::settings().nextTabHotkey, false);
    }
    break;
    case SettingId::PrevTabHotkey:
    {
        UpdateHotkey(static_cast<int>(HotkeyId::PrevTab), FancyZonesSettings::settings().prevTabHotkey, false);
    }
    break;
    case SettingId::NextTabHotkey:
    {
        UpdateHotkey(static_cast<int>(HotkeyId::NextTab), FancyZonesSettings::settings().nextTabHotkey, false);
    }
    break;
    case SettingId::MonitorRotation:
    case SettingId::MonitorRotationHotkey:
    {
        m_pendingMonitorRotationReverse.reset();
        KillTimer(m_window, MonitorRotationCommitTimerId);
        m_monitorRotationKeyState.Reset();
        if (m_monitorRotationPreviewActive && !IsMonitorRotationChordDown())
        {
            HideMonitorRotationPreview();
        }
    }
    break;
    case SettingId::PageModes:
        RefreshPageModes(true);
        break;
    case SettingId::ArrangeMode:
    {
        if (FancyZonesSettings::settings().perPageModes)
        {
            RefreshPageModes(true); // The global mode is only the default of the pages now
            break;
        }

        // Entering Stage mode brings back what the desktop scroll parked; a drag in flight isn't the new mode's
        Logger::info(L"Stage: arrange mode is now {}", Arrange::IsStage() ? L"stage" : L"dock");
        if (Arrange::IsStage())
        {
            AbortMoveSize();
            m_dockNewWindows.clear();
            KillTimer(m_window, DockNewWindowTimerId);
            if (m_desktopScroll)
            {
                m_desktopScroll->ReturnAll();
            }

            // The scroll brings its windows back on its own thread: stage mode takes the windows once they are there
            SetTimer(m_window, StageEnterTimerId, StageEnterDelayMillis, nullptr);
        }
        else
        {
            KillTimer(m_window, StageEnterTimerId);
            if (m_stageMode)
            {
                m_stageMode->Leave(true); // Every window goes back where it was
            }

            m_stageKeyGate.Reset();
            m_stageMaskSent = false;
        }

        UpdateCaptionButtons();
    }
    break;
    case SettingId::SpanZonesAcrossMonitors:
    {
        // See UpdateWorkAreas() - same WindowMouseSnap dangling-WorkArea*
        // hazard if the user toggles this setting mid-drag.
        AbortMoveSize();
        m_workAreaConfiguration.Clear();
        PostMessageW(m_window, WM_PRIV_INIT, NULL, NULL);
    }
    break;
    default:
        break;
    }
}

void FancyZones::RefreshLayouts() noexcept
{
    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (workArea)
        {
            workArea->InitLayout();

            if (FancyZonesSettings::settings().zoneSetChange_moveWindows)
            {
                workArea->UpdateWindowPositions();
            }
        }
    }
}

void FancyZones::ApplyQuickLayout(int key) noexcept
{
    auto layoutId = LayoutHotkeys::instance().GetLayoutId(key);
    if (!layoutId)
    {
        return;
    }

    // Find a custom zone set with this uuid and apply it
    auto layout = CustomLayouts::instance().GetLayout(layoutId.value());
    if (!layout)
    {
        return;
    }

    auto workArea = m_workAreaConfiguration.GetWorkAreaFromCursor();
    if (workArea)
    {
        SwitchLayout(workArea, layout.value());
    }
}

void FancyZones::CycleLayoutByWheel(bool reverse) noexcept
{
    auto workArea = m_workAreaConfiguration.GetWorkAreaFromCursor();
    if (!workArea)
    {
        return;
    }

    const auto layout = NextWheelLayout(*workArea, reverse);
    if (layout.has_value())
    {
        SwitchLayout(workArea, layout.value());
    }
}

// The layout the wheel would switch the work area to, or nothing when no switch is possible
std::optional<LayoutData> FancyZones::NextWheelLayout(const WorkArea& workArea, bool reverse) const noexcept
{
    const auto ids = WheelCycleLayoutIds();
    if (ids.size() < 2)
    {
        return std::nullopt;
    }

    std::optional<GUID> currentId{};
    if (const auto current = AppliedLayouts::instance().GetDeviceLayout(workArea.UniqueId()); current.has_value())
    {
        currentId = current->uuid;
    }

    const auto nextId = FancyZonesUtils::PickNextLayoutId(ids, currentId, reverse);
    if (!nextId.has_value())
    {
        return std::nullopt;
    }

    return CustomLayouts::instance().GetLayout(nextId.value());
}

// Applies a custom layout picked by a quick switch (hotkey or wheel) to the given work area
void FancyZones::SwitchLayout(WorkArea* workArea, const LayoutData& layout) noexcept
{
    if (!AppliedLayouts::instance().ApplyLayout(workArea->UniqueId(), layout))
    {
        return;
    }

    RefreshLayouts();

    // While dragging, the highlighted zones would keep reflecting the previous layout until the
    // pointer moves, so recompute them against the new layout at the current cursor position
    POINT ptScreen{};
    if (m_windowMouseSnapper && GetPhysicalCursorPos(&ptScreen))
    {
        if (auto monitor = MonitorFromPoint(ptScreen, MONITOR_DEFAULTTONULL))
        {
            MoveSizeUpdate(monitor, ptScreen);
        }
    }

    FlashZones();
    AppliedLayouts::instance().SaveData();

    if (const auto layoutData = CustomLayouts::instance().GetCustomLayoutData(layout.uuid); layoutData.has_value())
    {
        workArea->ShowLayoutNameLabel(layoutData->name);
    }
}

void FancyZones::FlashZones() noexcept
{
    if (FancyZonesSettings::settings().flashZonesOnQuickSwitch && !m_draggingState.IsDragging())
    {
        for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
        {
            if (workArea)
            {
                workArea->FlashZones();
            }
        }
    }
}

void FancyZones::DockClaim(HWND window) noexcept
{
    // Events come for every child window and control too. A window on another scroll page isn't free to take a slot.
    if (Arrange::IsStageFor(window) || GetAncestor(window, GA_ROOT) != window || Arrange::HandsOff(window))
    {
        return;
    }

    const auto& workAreas = m_workAreaConfiguration.GetAllWorkAreas();
    for (const auto& [_, workArea] : workAreas)
    {
        if (workArea && workArea->DockTree().Find(window))
        {
            return;
        }
    }

    for (const auto& [_, workArea] : workAreas)
    {
        if (workArea && workArea->DockClaim(window))
        {
            return;
        }
    }
}

void FancyZones::DockVisibility(HWND window, bool minimizing) noexcept
{
    if (GetAncestor(window, GA_ROOT) != window)
    {
        return;
    }

    const bool hidden = minimizing || DockLayouts::IsHidden(window);
    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (workArea)
        {
            workArea->DockSetHidden(window, hidden);
        }
    }
}

void FancyZones::DockMoveByKey(DWORD vkCode) noexcept
{
    const auto edge = vkCode == VK_LEFT ? Dock::Edge::Left : vkCode == VK_RIGHT ? Dock::Edge::Right : vkCode == VK_UP ? Dock::Edge::Top : Dock::Edge::Bottom;
    DockMoveWindow(GetForegroundWindow(), edge);
    UpdateCaptionButtons();
}

void FancyZones::DockExpand(HWND window, POINT click) noexcept
{
    if (!window || !CanDockMove(window))
    {
        return;
    }

    WorkArea* target = m_workAreaConfiguration.GetWorkAreaFromWindow(window);
    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (workArea && workArea->DockTree().Find(window))
        {
            target = workArea.get();
        }
    }

    // The cheap checks first: every middle click in the system lands here, and the hit test asks another process
    if (!target || !target->DockExpand(window, false) || !MiddleClick::OnCaption(window, click))
    {
        return;
    }

    if (FancyZonesWindowUtils::IsWindowMaximized(window))
    {
        ShowWindow(window, SW_RESTORE);
    }

    // No docked window shows on the monitor and another floating window is there: the clicked window docks on the half
    // it's on and the other one, nearest the top of the z-order, takes the other half. Minimized windows and slots kept
    // for apps don't count, they pile up (closed Settings windows stay docked but cloaked). They leave the layout.
    HWND partner = nullptr;
    const auto cloaked = [](HWND hwnd) {
        BOOL value = FALSE;
        DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &value, sizeof(value));
        return value != FALSE;
    };
    const bool pairing = !m_windowMouseSnapper && !target->DockTree().ShowsWindow() && m_workAreaConfiguration.GetWorkAreaFromWindow(window) == target;
    for (auto other = pairing ? GetTopWindow(nullptr) : nullptr; other && !partner; other = GetWindow(other, GW_HWNDNEXT))
    {
        // The cheap checks first. Always-on-top windows (Task Manager), windows parked on another desktop page
        // and the clicked window's own dialogs (or the window that owns it) don't count.
        if (other != window && IsWindowVisible(other) && FancyZonesWindowUtils::HasStyle(GetWindowLong(other, GWL_STYLE), WS_THICKFRAME) &&
            !FancyZonesWindowUtils::HasStyle(GetWindowLong(other, GWL_EXSTYLE), WS_EX_TOPMOST) &&
            GetWindow(other, GW_OWNER) != window && GetWindow(window, GW_OWNER) != other &&
            m_workAreaConfiguration.GetWorkAreaFromWindow(other) == target && !Arrange::HandsOff(other) && !IsDocked(other) &&
            !cloaked(other) && CanDockMove(other))
        {
            partner = other;
        }
    }

    if (!partner)
    {
        target->DockExpand(window, true);
        UpdateCaptionButtons();
        return;
    }

    RECT rect{};
    GetWindowRect(window, &rect);
    const auto& area = target->GetWorkAreaRect();
    const bool sideBySide = area.width() >= area.height();
    const bool first = sideBySide ? rect.left + rect.right < area.left() + area.right() : rect.top + rect.bottom < area.top() + area.bottom();
    if (FancyZonesWindowUtils::IsWindowMaximized(partner))
    {
        ShowWindow(partner, SW_SHOWNOACTIVATE); // The layout skips maximized windows
    }

    target->DockPair(window, partner, first, sideBySide);

    // Placing a window restores it, which activates it: bring the clicked window to the front. The placement is
    // asynchronous, so a partner app that is slow to handle it can still come in front afterwards.
    FancyZonesWindowUtils::SwitchToWindow(window);
    UpdateCaptionButtons();
}

void FancyZones::DockKey(WPARAM kind, LONG pixels) noexcept
{
    const auto window = GetForegroundWindow();
    if (!CanDockMove(window))
    {
        return;
    }

    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (workArea && workArea->DockTree().Find(window))
        {
            if (kind == DockKeyFlip)
            {
                workArea->DockToggleSplit(window);
            }
            else if (workArea->DockGrow(window, kind == DockKeyGrowWidth, pixels))
            {
                SetTimer(m_window, DockSaveTimerId, DockSaveDelayMillis, nullptr);
            }

            break;
        }
    }

    UpdateCaptionButtons();
}

void FancyZones::DockNewWindows() noexcept
{
    if (!Arrange::MonitorIsStage && Arrange::IsStage()) // Per-page modes: DockClaim leaves a window of a Stage monitor alone
    {
        m_dockNewWindows.clear();
        KillTimer(m_window, DockNewWindowTimerId);
        return;
    }

    const auto now = GetTickCount64();
    std::erase_if(m_dockNewWindows, [&](DockNewWindow& item) {
        const auto window = item.window;
        if (!IsWindow(window) || now > item.until)
        {
            return true;
        }

        // A window that isn't on screen yet (apps that open cloaked) waits: docked now, its slot would be empty space.
        // The usual wait starts again from when it shows.
        if (DockLayouts::IsHidden(window))
        {
            item.until = (std::max)(item.until, (std::min)(now + DockNewWindowWaitMillis, item.hiddenUntil));
            return false;
        }

        // A slot kept for its app comes first
        DockClaim(window);
        if (IsDocked(window))
        {
            return true;
        }

        // A window that opens maximized or can't be resized stays as it is
        const bool resizable = FancyZonesWindowUtils::HasStyle(GetWindowLong(window, GWL_STYLE), WS_THICKFRAME) && !FancyZonesWindowUtils::IsWindowMaximized(window);
        return !m_windowMouseSnapper && resizable && FancyZonesWindowProcessing::IsProcessableAutomatically(window) && CanDockMove(window) && DockAuto(window);
    });

    if (m_dockNewWindows.empty())
    {
        KillTimer(m_window, DockNewWindowTimerId);
    }

    UpdateCaptionButtons();
}

bool FancyZones::DockAuto(HWND window) noexcept
{
    const auto workArea = m_workAreaConfiguration.GetWorkAreaFromWindow(window);
    if (!workArea)
    {
        return false;
    }

    // It stays on the monitor it opened on. The docked window nearest the top of the z-order is the one last in use there:
    // the new window itself already has the focus.
    for (auto other = GetTopWindow(nullptr); other; other = GetWindow(other, GW_HWNDNEXT))
    {
        const auto leaf = other != window ? workArea->DockTree().Find(other) : nullptr;
        if (leaf && !leaf->hidden)
        {
            return workArea->DockAuto(window, other);
        }
    }

    return workArea->DockAuto(window, nullptr);
}

void FancyZones::SyncCaptionButtonsTimer() noexcept
{
    if (FancyZonesSettings::settings().dockCaptionButtons)
    {
        SetTimer(m_window, CaptionButtonsTimerId, CaptionButtonsRefreshMillis, nullptr);
    }
    else
    {
        KillTimer(m_window, CaptionButtonsTimerId);
        UpdateCaptionButtons();
    }
}

void FancyZones::UpdateCaptionButtons() noexcept
{
    if (!m_captionButtons)
    {
        return;
    }

    // Not on a window being dragged or resized, the buttons would trail behind it
    if (m_windowMouseSnapper || m_resizedWindow)
    {
        m_captionButtons->Hide();
        return;
    }

    std::vector<HWND> windows;
    if ((Arrange::MonitorIsStage || !Arrange::IsStage()) && FancyZonesSettings::settings().dockCaptionButtons && !FancyZonesSettings::settings().spanZonesAcrossMonitors)
    {
        for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
        {
            for (const auto leaf : workArea ? workArea->DockTree().Leaves() : std::vector<Dock::Node*>{})
            {
                if (leaf->window && !leaf->hidden && !Arrange::IsStageFor(leaf->window))
                {
                    windows.push_back(leaf->window);
                }
            }
        }
    }

    m_captionButtons->Update(windows);
}

bool FancyZones::CanDockMove(HWND window) const noexcept
{
    if (!FancyZonesWindowProcessing::IsProcessableManually(window) || FancyZonesSettings::settings().spanZonesAcrossMonitors)
    {
        return false;
    }

    // A window of an elevated app can't be moved from here
    return is_process_elevated() || !IsProcessOfWindowElevated(window);
}

void FancyZones::DockMoveWindow(HWND window, Dock::Edge edge) noexcept
{
    if (!CanDockMove(window))
    {
        return;
    }

    bool moved = false;
    const bool sideways = edge == Dock::Edge::Left || edge == Dock::Edge::Right;
    if (!Arrange::IsStageFor(window) && FancyZonesSettings::settings().dockAnimation && m_dockMotion && (sideways || IsDocked(window)))
    {
        std::vector<HWND> windows{ window };
        for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
        {
            for (const auto leaf : workArea ? workArea->DockTree().Leaves() : std::vector<Dock::Node*>{})
            {
                windows.push_back(leaf->window);
            }
        }

        m_dockMotion->Hold(windows);
        moved = DockMoveInLayout(window, edge);
        m_dockMotion->Release(moved);
    }
    else
    {
        moved = DockMoveInLayout(window, edge);
    }

    if (!moved)
    {
        DockMoveToPage(window, edge);
    }
}

void FancyZones::DockMoveToPage(HWND window, Dock::Edge edge) noexcept
{
    const auto monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    const auto workArea = m_workAreaConfiguration.GetWorkArea(monitor);
    const bool down = edge == Dock::Edge::Bottom;
    if (!workArea || !m_desktopScroll)
    {
        return;
    }

    const bool docked = workArea->DockTree().Find(window) != nullptr;
    if (!down && DockLayouts::instance().Page(workArea->UniqueId()) == 0)
    {
        // No page above: a floating window docks at the top as it did
        if (!docked)
        {
            workArea->DockAtEdge(window, edge);
        }

        return;
    }

    // The last page allowed has no page below
    const int pages = FancyZonesSettings::settings().desktopScrollPages;
    if (down && pages > 0 && DockLayouts::instance().Page(workArea->UniqueId()) + 1 >= pages)
    {
        return;
    }

    m_dockCarried = docked ? window : nullptr;
    if (docked)
    {
        m_dockCarriedSide = workArea->DockSide(window);
    }

    m_desktopScroll->CarryToPage(monitor, window, down ? 1 : -1);
}

bool FancyZones::DockMoveInLayout(HWND window, Dock::Edge edge) noexcept
{
    const bool sideways = edge == Dock::Edge::Left || edge == Dock::Edge::Right;
    const auto& workAreas = m_workAreaConfiguration.GetAllWorkAreas();

    WorkArea* current = nullptr;
    for (const auto& [_, workArea] : workAreas)
    {
        if (workArea && workArea->DockTree().Find(window))
        {
            current = workArea.get();
        }
    }

    if (!current)
    {
        if (!sideways)
        {
            return false;
        }

        // Not docked yet: dock it on that side of its monitor
        if (const auto workArea = m_workAreaConfiguration.GetWorkAreaFromWindow(window))
        {
            if (FancyZonesWindowUtils::IsWindowMaximized(window))
            {
                ShowWindow(window, SW_RESTORE);
            }

            workArea->DockAtEdge(window, edge);
        }

        return true;
    }

    if (current->DockMove(window, edge))
    {
        return true;
    }

    // No neighbor on that side: go on to the monitor on that side, entering it by the edge the window comes from
    const auto toRect = [](const FancyZonesUtils::Rect& rect) { return RECT{ rect.left(), rect.top(), rect.right(), rect.bottom() }; };
    const RECT from = toRect(current->GetWorkAreaRect());
    WorkArea* next = nullptr;
    LONG nearest = 0;
    for (const auto& [_, workArea] : workAreas)
    {
        if (!workArea || workArea.get() == current)
        {
            continue;
        }

        const RECT to = toRect(workArea->GetWorkAreaRect());
        const LONG distance = edge == Dock::Edge::Left ? from.left - to.right : edge == Dock::Edge::Right ? to.left - from.right : edge == Dock::Edge::Top ? from.top - to.bottom : to.top - from.bottom;
        const LONG overlap = sideways ? (std::min)(from.bottom, to.bottom) - (std::max)(from.top, to.top) : (std::min)(from.right, to.right) - (std::max)(from.left, to.left);
        if (distance >= 0 && overlap > 0 && (!next || distance < nearest))
        {
            next = workArea.get();
            nearest = distance;
        }
    }

    if (next)
    {
        const auto opposite = edge == Dock::Edge::Left ? Dock::Edge::Right : edge == Dock::Edge::Right ? Dock::Edge::Left : edge == Dock::Edge::Top ? Dock::Edge::Bottom : Dock::Edge::Top;
        current->UndockWindow(window);
        next->DockAtEdge(window, opposite);
        return true;
    }

    return sideways;
}

bool FancyZones::IsDocked(HWND window) const noexcept
{
    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (workArea && workArea->DockTree().Find(window))
        {
            return true;
        }
    }

    return false;
}

void FancyZones::DockFocusByKey(DWORD vkCode) noexcept
{
    // The places of the docked windows, in screen coordinates. The places and not the frames of the windows:
    // a window can be larger than its place, or maximized.
    std::vector<std::pair<HWND, RECT>> places;
    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (!workArea)
        {
            continue;
        }

        const auto& workAreaRect = workArea->GetWorkAreaRect();
        const RECT area = workArea->DockArea();
        for (auto [placedWindow, rect] : workArea->DockTree().WindowRects(area, FancyZonesSettings::settings().dockGap))
        {
            OffsetRect(&rect, workAreaRect.left(), workAreaRect.top());
            places.emplace_back(placedWindow, rect);
        }
    }

    const auto window = GetForegroundWindow();
    const auto from = std::find_if(places.begin(), places.end(), [&](const auto& place) { return place.first == window; });
    if (from == places.end())
    {
        return;
    }

    // The nearest docked window on that side, on any monitor, and of those the one sharing the longest border
    HWND target = nullptr;
    std::pair<LONG, LONG> best{};
    for (const auto& [placedWindow, to] : places)
    {
        const RECT& rect = from->second;
        const bool sideways = vkCode == VK_LEFT || vkCode == VK_RIGHT;
        const LONG distance = vkCode == VK_LEFT ? rect.left - to.right : vkCode == VK_RIGHT ? to.left - rect.right : vkCode == VK_UP ? rect.top - to.bottom : to.top - rect.bottom;
        const LONG overlap = sideways ? (std::min)(rect.bottom, to.bottom) - (std::max)(rect.top, to.top) : (std::min)(rect.right, to.right) - (std::max)(rect.left, to.left);
        const std::pair<LONG, LONG> candidate{ distance, -overlap };
        if (placedWindow != window && distance >= 0 && overlap > 0 && (!target || candidate < best))
        {
            target = placedWindow;
            best = candidate;
        }
    }

    if (target)
    {
        FancyZonesWindowUtils::SwitchToWindow(target);
    }
}

namespace
{
    // How a named layout starts the app of a place again
    std::wstring LaunchCommandOf(const Dock::Node& leaf)
    {
        if (leaf.window)
        {
            // A packaged app (Store, WindowsApps) is started by its id, its exe can't be run directly
            DWORD processId = 0;
            GetWindowThreadProcessId(leaf.window, &processId);
            wil::unique_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId));
            wchar_t id[APPLICATION_USER_MODEL_ID_MAX_LENGTH]{};
            UINT32 length = ARRAYSIZE(id);
            if (process && GetApplicationUserModelId(process.get(), &length, id) == ERROR_SUCCESS)
            {
                return std::wstring{ L"shell:AppsFolder\\" } + id;
            }
        }

        if (!leaf.launch.empty())
        {
            return leaf.launch;
        }

        return leaf.app.find(L"\\WindowsApps\\") == std::wstring::npos ? leaf.app : std::wstring{};
    }
}

bool FancyZones::DockCommand(const std::wstring& verb, const std::wstring& name) noexcept
{
    if (verb == L"inspect")
    {
        // The decision journal for `Muntin why`, written next to the settings
        try
        {
            const std::wstring path = PTSettingsHelper::get_module_save_folder_location(NonLocalizable::ModuleKey) + L"\\journal.json";
            const auto text = winrt::to_string(DecisionJournal::instance().ToJson());
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file.write(text.data(), static_cast<std::streamsize>(text.size()));
            return file.good();
        }
        catch (...)
        {
            return false; // Never take the running instance down for a diagnostic
        }
    }

    auto& layouts = DockLayouts::instance();
    if (Arrange::IsStage() && verb != L"delete")
    {
        if (const auto workArea = m_workAreaConfiguration.GetWorkAreaFromCursor())
        {
            workArea->ShowLayoutNameLabel(L"Layouts are off in Stage mode");
        }

        return false;
    }

    if (FancyZonesSettings::settings().spanZonesAcrossMonitors && verb != L"delete")
    {
        if (const auto workArea = m_workAreaConfiguration.GetWorkAreaFromCursor())
        {
            workArea->ShowLayoutNameLabel(L"Layouts are off while zones span monitors");
        }

        return false;
    }

    if (verb == L"delete")
    {
        auto scenes = SceneStore::Load();
        if (scenes.erase(name) != 0)
        {
            SceneStore::Save(scenes);
        }

        return layouts.DeleteNamed(name);
    }

    if (verb == L"load")
    {
        if (!layouts.HasNamed(name))
        {
            if (const auto workArea = m_workAreaConfiguration.GetWorkAreaFromCursor())
            {
                workArea->ShowLayoutNameLabel(L"No layout named " + name);
            }

            return false;
        }

        // The page modes of the scene, if it has them: written to settings, which Muntin reloads
        const auto scenes = SceneStore::Load();
        if (const auto scene = scenes.find(name); scene != scenes.end())
        {
            const auto& settings = FancyZonesSettings::settings();
            const PageModes::Mode global{ settings.arrangeMode, settings.arrangeMode == 1 ? settings.stageLayout : std::wstring{} };
            bool perPage = false;
            const auto table = SceneStore::ModesOf(scene->second, global, perPage);
            FancyZonesSettings::SaveValues({ { NonLocalizable::PerPageModesID, json::value(perPage) }, { NonLocalizable::PageModesID, json::value(PageModes::ToJson(table)) } });
        }

        // Loaded from the message loop: when FancyZones was started by the command, its work areas don't exist yet.
        // A second load before that one ran is dropped.
        if (m_dockLoadName.empty())
        {
            m_dockLoadName = name;
            PostMessageW(m_window, WM_PRIV_DOCK_LOAD, 0, 0);
        }

        return true;
    }

    if (verb != L"save")
    {
        return false;
    }

    // Page 0 is the tree of the monitor, as named layouts always were; pages 1 and up go beside them
    std::map<std::wstring, Dock::Tree> trees;
    DockLayouts::PageTreeMap pageTrees;
    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (!workArea)
        {
            continue;
        }

        const auto monitorKey = workArea->UniqueId().monitorId.toString();
        for (auto& [page, tree] : layouts.PageTrees(workArea->UniqueId()))
        {
            for (auto leaf : tree.Leaves())
            {
                leaf->launch = LaunchCommandOf(*leaf);
            }

            if (page == 0)
            {
                trees[monitorKey] = std::move(tree);
            }
            else
            {
                pageTrees[{ monitorKey, page }] = std::move(tree);
            }
        }
    }

    const bool anything = !trees.empty() || !pageTrees.empty();

    for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
    {
        if (workArea)
        {
            workArea->ShowLayoutNameLabel(!anything ? L"No docked windows to save" : L"Layout " + name + L" saved");
        }
    }

    if (!anything)
    {
        return false;
    }

    layouts.SaveNamed(name, std::move(trees), std::move(pageTrees));

    // The mode of every page, so that the scene brings back how each page is arranged and not only what is docked
    {
        const auto& settings = FancyZonesSettings::settings();
        const PageModes::Mode global{ settings.arrangeMode, settings.arrangeMode == 1 ? settings.stageLayout : std::wstring{} };
        Scenes::Scene scene;
        for (const auto& [_, workArea] : m_workAreaConfiguration.GetAllWorkAreas())
        {
            if (!workArea)
            {
                continue;
            }

            const auto key = workArea->UniqueId().monitorId.toString();
            auto& monitor = scene.monitors[key];
            monitor.pages.clear();
            for (int page = 0; page < settings.desktopScrollPages; page++)
            {
                const auto mode = settings.perPageModes ? settings.pageModes.Resolve(key, page, global) : global;
                Scenes::Page entry;
                entry.mode = mode.arrange;
                entry.layout = mode.layout;
                monitor.pages.push_back(std::move(entry));
            }
        }

        auto scenes = SceneStore::Load();
        scenes[name] = std::move(scene);
        if (!SceneStore::Save(scenes))
        {
            Logger::error(L"Saving scenes failed");
        }
    }

    return true;
}

void FancyZones::DockLoad(std::wstring name) noexcept
{
    m_dockLoadName.clear();
    auto trees = DockLayouts::instance().Named(name);
    auto pageTrees = DockLayouts::instance().NamedPages(name);
    const auto& workAreas = m_workAreaConfiguration.GetAllWorkAreas();
    std::vector<WorkArea*> loaded;
    for (const auto& [_, workArea] : workAreas)
    {
        if (!workArea)
        {
            continue;
        }

        // The other pages of the monitor get their trees now (slots for the apps, no windows: a window of the saved layout is not on that page
        // now). The page the monitor is on takes its tree below, with its windows.
        const auto& monitor = workArea->UniqueId().monitorId;
        const int current = DockLayouts::instance().Page(workArea->UniqueId());
        std::optional<Dock::Tree> currentTree;
        const auto home = DockCommands::FindMonitor(trees, monitor);
        // A layout saved before pages (or with page 0 only) has one tree per monitor, and it goes where the monitor is, as it always did
        const bool hasPages = std::any_of(pageTrees.begin(), pageTrees.end(), [&](const auto& entry) {
            return entry.first.first == monitor.toString() || DockCommands::IsKeyOfMonitor(entry.first.first, monitor);
        });
        if (home != trees.end() && (current == 0 || !hasPages))
        {
            currentTree = std::move(home->second);
        }

        for (auto& [pageKey, tree] : pageTrees)
        {
            if (pageKey.first != monitor.toString() && !DockCommands::IsKeyOfMonitor(pageKey.first, monitor))
            {
                continue;
            }

            if (pageKey.second == current)
            {
                currentTree = std::move(tree);
            }
            else
            {
                for (auto leaf : tree.Leaves())
                {
                    leaf->window = nullptr;
                }

                DockLayouts::instance().SetPageTree(workArea->UniqueId(), pageKey.second, std::move(tree));
            }
        }

        if (home != trees.end() && current != 0 && hasPages)
        {
            // Page 0 is not the one shown
            auto first = std::move(home->second);
            for (auto leaf : first.Leaves())
            {
                leaf->window = nullptr;
            }

            DockLayouts::instance().SetPageTree(workArea->UniqueId(), 0, std::move(first));
        }

        if (!currentTree)
        {
            continue;
        }

        // A window is docked in one place only
        for (const auto leaf : currentTree->Leaves())
        {
            for (const auto& [otherKey, other] : workAreas)
            {
                if (leaf->window && other && other != workArea)
                {
                    other->UndockWindow(leaf->window);
                }
            }
        }

        workArea->DockRecall(std::move(*currentTree));
        loaded.push_back(workArea.get());
    }

    if (loaded.empty())
    {
        if (const auto workArea = m_workAreaConfiguration.GetWorkAreaFromCursor())
        {
            workArea->ShowLayoutNameLabel(L"Layout " + name + L": none of its monitors is connected");
        }

        return;
    }

    // Open windows of the apps take their places, the apps that aren't open are started and take them as they appear
    for (const auto& window : VirtualDesktop::instance().GetWindowsFromCurrentDesktop())
    {
        DockClaim(window);
    }

    // Elevated, the apps would be started elevated too, from commands anyone can write in dock-layouts.json
    const bool launch = !is_process_elevated();
    if (!launch)
    {
        Logger::warn(L"Layout {}: Muntin runs as administrator, apps that aren't open are not started", name);
    }

    const auto now = GetTickCount64();
    std::erase_if(m_dockLaunched, [&](const auto& entry) { return now - entry.second > 15000; });
    const auto recentlyLaunched = m_dockLaunched;
    for (const auto workArea : loaded)
    {
        for (const auto leaf : workArea->DockTree().Leaves())
        {
            // Only an app id, or an exe that exists. The window of an app started a moment ago may not be there yet.
            const bool runnable = leaf->launch.starts_with(L"shell:AppsFolder\\") ||
                                  (leaf->launch.ends_with(L".exe") && PathIsRelativeW(leaf->launch.c_str()) == FALSE && GetFileAttributesW(leaf->launch.c_str()) != INVALID_FILE_ATTRIBUTES);
            if (launch && !leaf->window && runnable && !recentlyLaunched.contains(leaf->launch))
            {
                m_dockLaunched[leaf->launch] = now;
                const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, nullptr, leaf->launch.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
                if (result <= 32)
                {
                    Logger::error(L"Layout {}: starting {} failed, {}", name, leaf->launch, result);
                }
            }
        }

        workArea->ShowLayoutNameLabel(L"Layout " + name);
    }
}

void FancyZones::DockSlot(int key, bool save) noexcept
{
    auto workArea = m_workAreaConfiguration.GetWorkAreaFromCursor();
    if (!workArea || FancyZonesSettings::settings().spanZonesAcrossMonitors)
    {
        return;
    }

    if (save)
    {
        // Nothing docked here: the layout saved under that digit is kept
        if (!workArea->DockTree().root)
        {
            workArea->ShowLayoutNameLabel(L"No docked windows to save");
            return;
        }

        DockLayouts::instance().SaveSlot(key, workArea->DockTree());
        workArea->ShowLayoutNameLabel(L"Dock layout " + std::to_wstring(key) + L" saved");
        return;
    }

    auto tree = DockLayouts::instance().Slot(key);
    if (!tree)
    {
        return;
    }

    // A window is docked in one place only
    for (const auto leaf : tree->Leaves())
    {
        for (const auto& [_, other] : m_workAreaConfiguration.GetAllWorkAreas())
        {
            if (other && other.get() != workArea)
            {
                other->UndockWindow(leaf->window);
            }
        }
    }

    workArea->DockRecall(std::move(tree.value()));

    for (const auto& window : VirtualDesktop::instance().GetWindowsFromCurrentDesktop())
    {
        DockClaim(window);
    }

    workArea->ShowLayoutNameLabel(L"Dock layout " + std::to_wstring(key));
}

HMONITOR FancyZones::WorkAreaKeyFromWindow(HWND window) noexcept
{
    if (FancyZonesSettings::settings().spanZonesAcrossMonitors)
    {
        return NULL;
    }
    else
    {
        return MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
    }
}

winrt::com_ptr<IFancyZones> MakeFancyZones(HINSTANCE hinstance, std::function<void()> disableCallback) noexcept
{
    return winrt::make_self<FancyZones>(hinstance, disableCallback);
}
