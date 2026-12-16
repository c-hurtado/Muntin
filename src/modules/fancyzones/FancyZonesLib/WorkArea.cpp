#include "pch.h"
#include "WorkArea.h"

#include <cfloat>

#include <common/logger/logger.h>
#include <common/utils/elevation.h>
#include <common/utils/process_path.h>

#include "FancyZonesData/AppliedLayouts.h"
#include "FancyZonesData/AppZoneHistory.h"
#include "FancyZonesData/CustomLayouts.h"
#include "Arrange.h"
#include "DesktopScroll.h"
#include "FancyZonesData/DockLayouts.h"
#include "ZonesOverlay.h"
#include "Settings.h"
#include <FancyZonesLib/FancyZonesWindowProcessing.h>
#include <FancyZonesLib/FancyZonesWindowProperties.h>
#include <FancyZonesLib/VirtualDesktop.h>
#include <FancyZonesLib/WindowUtils.h>

// disabling warning 4458 - declaration of 'identifier' hides class member
// to avoid warnings from GDI files - can't add winRT directory to external code
// in the Cpp.Build.props
#pragma warning(push)
#pragma warning(disable : 4458)
#include <gdiplus.h>
#pragma warning(pop)

// Non-Localizable strings
namespace NonLocalizable
{
    const wchar_t ToolWindowClassName[] = L"FancyZones_ZonesOverlay";
    const wchar_t ToolWindowName[] = L"FancyZones_ZonesOverlay";
}

using namespace FancyZonesUtils;

namespace
{
    // The reason for using this class is the need to call ShowWindow(window, SW_SHOWNORMAL); on each
    // newly created window for it to be displayed properly. The call sometimes has side effects when
    // a fullscreen app is running, and happens when the resolution change event is triggered
    // (e.g. when running some games).
    // This class will serve as a pool of windows for which this call was already done.
    class WindowPool
    {
        std::vector<HWND> m_pool;
        std::mutex m_mutex;

        HWND ExtractWindow()
        {
            std::unique_lock lock(m_mutex);

            if (m_pool.empty())
            {
                return NULL;
            }

            HWND window = m_pool.back();
            m_pool.pop_back();
            return window;
        }

    public:
        HWND NewZonesOverlayWindow(Rect position, HINSTANCE hinstance, WorkArea* owner)
        {
            HWND windowFromPool = ExtractWindow();
            if (windowFromPool == NULL)
            {
                HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, NonLocalizable::ToolWindowClassName, NonLocalizable::ToolWindowName, WS_POPUP, position.left(), position.top(), position.width(), position.height(), nullptr, nullptr, hinstance, owner);
                Logger::info("Creating new ZonesOverlay window, hWnd = {}", (void*)window);
                FancyZonesWindowUtils::MakeWindowTransparent(window);

                // According to ShowWindow docs, we must call it with SW_SHOWNORMAL the first time
                ShowWindow(window, SW_SHOWNORMAL);
                ShowWindow(window, SW_HIDE);
                return window;
            }
            else
            {
                Logger::info("Reusing ZonesOverlay window from pool, hWnd = {}", (void*)windowFromPool);
                SetWindowLongPtrW(windowFromPool, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(owner));
                MoveWindow(windowFromPool, position.left(), position.top(), position.width(), position.height(), TRUE);
                return windowFromPool;
            }
        }

        void FreeZonesOverlayWindow(HWND window)
        {
            Logger::info("Freeing ZonesOverlay window into pool, hWnd = {}", (void*)window);
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            ShowWindow(window, SW_HIDE);

            std::unique_lock lock(m_mutex);
            m_pool.push_back(window);
        }

        ~WindowPool()
        {
            for (HWND window : m_pool)
            {
                DestroyWindow(window);
            }
        }
    };

    WindowPool windowPool;
}

WorkArea::WorkArea(HINSTANCE hinstance, const FancyZonesDataTypes::WorkAreaId& uniqueId, const FancyZonesUtils::Rect& workAreaRect) :
    m_workAreaRect(workAreaRect),
    m_uniqueId(uniqueId),
    m_dockKey(uniqueId.toString())
{
    WNDCLASSEXW wcex{};
    wcex.cbSize = sizeof(WNDCLASSEX);
    wcex.lpfnWndProc = s_WndProc;
    wcex.hInstance = hinstance;
    wcex.lpszClassName = NonLocalizable::ToolWindowClassName;
    wcex.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wcex);
}

WorkArea::~WorkArea()
{
    // Tear down the renderer (joining its background thread) before returning
    // the HWND to the pool. Otherwise, the render thread can still be drawing
    // through m_renderTarget into an HWND that has already been recycled by a
    // subsequent NewZonesOverlayWindow call.
    m_zonesOverlay.reset();
    windowPool.FreeZonesOverlayWindow(m_window);
}

bool WorkArea::Snap(HWND window, const ZoneIndexSet& zones, bool updatePosition)
{
    if (!m_layout || zones.empty())
    {
        return false;
    }

    for (ZoneIndex zone : zones)
    {
        if (static_cast<size_t>(zone) >= m_layout->Zones().size())
        {
            return false;
        }
    }

    m_layoutWindows.Assign(window, zones);
    AppZoneHistory::instance().SetAppLastZones(window, m_uniqueId, m_layout->Id(), zones);

    if (updatePosition)
    {
        const auto rect = m_layout->GetCombinedZonesRect(zones);
        const auto adjustedRect = FancyZonesWindowUtils::AdjustRectForSizeWindowToRect(window, rect, m_window);
        FancyZonesWindowUtils::SaveWindowSizeAndOrigin(window);
        FancyZonesWindowUtils::SizeWindowToRect(window, adjustedRect);
    }

    return FancyZonesWindowProperties::StampZoneIndexProperty(window, zones);
}

bool WorkArea::Unsnap(HWND window)
{
    if (!m_layout)
    {
        return false;
    }
    
    m_layoutWindows.Dismiss(window);
    AppZoneHistory::instance().RemoveAppLastZone(window, m_uniqueId, m_layout->Id());
    FancyZonesWindowProperties::RemoveZoneIndexProperty(window);

    return true;
}

const GUID WorkArea::GetLayoutId() const noexcept
{
    if (m_layout)
    {
        return m_layout->Id();
    }

    return GUID{};
}

void WorkArea::ShowZones(const ZoneIndexSet& highlight, HWND draggedWindow/* = nullptr*/)
{
    if (m_layout && m_zonesOverlay)
    {
        SetWorkAreaWindowAsTopmost(draggedWindow);
        m_zonesOverlay->DrawActiveZoneSet(m_layout->Zones(), highlight, Colors::GetZoneColors(), FancyZonesSettings::settings().showZoneNumber);
        m_zonesOverlay->Show();
    }
}

void WorkArea::HideZones()
{
    m_dockPreview.reset();
    m_dockColors.reset();
    if (m_zonesOverlay)
    {
        m_zonesOverlay->Hide();
    }
}

void WorkArea::FlashZones()
{
    if (m_layout && m_zonesOverlay)
    {
        SetWorkAreaWindowAsTopmost(nullptr);
        m_zonesOverlay->DrawActiveZoneSet(m_layout->Zones(), {}, Colors::GetZoneColors(), FancyZonesSettings::settings().showZoneNumber);
        m_zonesOverlay->Flash();
    }
}

void WorkArea::ShowLayoutNameLabel(const std::wstring& name)
{
    if (m_zonesOverlay && FancyZonesSettings::settings().layoutNameLabelEnabled)
    {
        const auto& settings = FancyZonesSettings::settings();
        const ZonesOverlay::LayoutNameLabelOptions options{
            .textColor = FancyZonesUtils::HexToRGB(settings.layoutNameLabelTextColor),
            .backgroundColor = FancyZonesUtils::HexToRGB(settings.layoutNameLabelBackgroundColor, RGB(38, 38, 38)),
            .fontSize = settings.layoutNameLabelFontSize,
            .padding = settings.layoutNameLabelPadding,
            .durationMillis = settings.layoutNameLabelDuration,
            .placement = settings.layoutNameLabelPlacement,
        };
        m_zonesOverlay->ShowLayoutName(name, options);
    }
}

void WorkArea::ShowMonitorRotationPreview(const std::vector<RECT>& windowRects, size_t monitorNumber, std::optional<bool> reverse, bool animateRotation)
{
    if (!m_zonesOverlay)
    {
        return;
    }

    std::vector<RECT> localWindowRects;
    localWindowRects.reserve(windowRects.size());
    for (const auto& rect : windowRects)
    {
        localWindowRects.push_back(RECT{
            .left = rect.left - m_workAreaRect.left(),
            .top = rect.top - m_workAreaRect.top(),
            .right = rect.right - m_workAreaRect.left(),
            .bottom = rect.bottom - m_workAreaRect.top(),
        });
    }

    SetWorkAreaWindowAsTopmost(nullptr);
    m_zonesOverlay->DrawMonitorRotationPreview(localWindowRects, monitorNumber, reverse, animateRotation);
    m_zonesOverlay->Show();
}

void WorkArea::InitLayout()
{
    InitLayout({});

    if (m_window && m_layout)
    {
        m_zonesOverlay->DrawActiveZoneSet(m_layout->Zones(), {}, Colors::GetZoneColors(), FancyZonesSettings::settings().showZoneNumber);
    }
}

void WorkArea::UpdateWindowPositions()
{
    const auto& snappedWindows = m_layoutWindows.SnappedWindows();
    for (const auto& [window, zones] : snappedWindows)
    {
        Snap(window, zones, true);
    }
}

void WorkArea::CycleWindows(HWND window, bool reverse)
{
    m_layoutWindows.CycleWindows(window, reverse);
}

#pragma region docking

namespace
{
    int DockGap() noexcept
    {
        return FancyZonesSettings::settings().dockGap;
    }

    RECT InsetByMargins(const RECT& full) noexcept
    {
        const auto& settings = FancyZonesSettings::settings();
        const RECT inset{ full.left + settings.dockMarginLeft, full.top + settings.dockMarginTop, full.right - settings.dockMarginRight, full.bottom - settings.dockMarginBottom };
        return inset.right > inset.left && inset.bottom > inset.top ? inset : full; // Margins that leave nothing are ignored
    }

    // full is the whole work area: the cursor in a margin still docks, as at the edge
    std::optional<Dock::Target> DockTarget(Dock::Tree& tree, const RECT& full, POINT pt, bool edgesOnly)
    {
        const auto& settings = FancyZonesSettings::settings();
        const RECT area = InsetByMargins(full);
        if (PtInRect(&full, pt))
        {
            pt.x = std::clamp(pt.x, area.left, area.right - 1);
            pt.y = std::clamp(pt.y, area.top, area.bottom - 1);
        }

        // ponytail: no docking when one work area spans all monitors, halves would straddle the bezels. Dock per monitor inside the span if that mode is ever wanted.
        if (settings.spanZonesAcrossMonitors)
        {
            return std::nullopt;
        }

        return tree.TargetFromPoint(area, pt, settings.dockGap, edgesOnly ? settings.dockEdgeSnapBand : settings.dockEdgeBand, settings.dockWindowEdgePercent / 100.0f, edgesOnly);
    }
    // SizeWindowToRect moves windows asynchronously: a window isn't where it was sent right away
    constexpr ULONGLONG PlacementSettleMillis = 1000;
}

RECT WorkArea::DockArea() const noexcept
{
    return InsetByMargins({ 0, 0, m_workAreaRect.width(), m_workAreaRect.height() });
}

Dock::Tree& WorkArea::DockTree() const
{
    return DockLayouts::instance().Tree(m_dockKey);
}

void WorkArea::ShowDockPreview(POINT pt, HWND draggedWindow, bool edgesOnly)
{
    if (!m_zonesOverlay)
    {
        return;
    }

    const RECT area{ 0, 0, m_workAreaRect.width(), m_workAreaRect.height() }; // Whole work area, for the edge glow
    const auto target = DockTarget(DockTree(), area, pt, edgesOnly);

    // Glow on the nearest work area edge, stronger the closer the cursor gets to the dock band
    const auto& settings = FancyZonesSettings::settings();
    const float band = static_cast<float>(edgesOnly ? settings.dockEdgeSnapBand : settings.dockEdgeBand);
    const float reach = band * 3.f;
    if (!m_dockColors)
    {
        // GetZoneColors reads WinRT UISettings: once per drag, not per mouse move
        m_dockColors = Colors::GetZoneColors();
    }
    const std::pair<ZonesOverlay::EdgeGuide::Side, float> distances[] = {
        { ZonesOverlay::EdgeGuide::Side::Left, static_cast<float>(pt.x - area.left) },
        { ZonesOverlay::EdgeGuide::Side::Top, edgesOnly ? FLT_MAX : static_cast<float>(pt.y - area.top) },
        { ZonesOverlay::EdgeGuide::Side::Right, static_cast<float>(area.right - pt.x) },
        { ZonesOverlay::EdgeGuide::Side::Bottom, edgesOnly ? FLT_MAX : static_cast<float>(area.bottom - pt.y) },
    };
    const auto nearest = std::min_element(std::begin(distances), std::end(distances), [](const auto& a, const auto& b) { return a.second < b.second; });
    std::optional<ZonesOverlay::EdgeGuide> guide;
    // Outside the work area (taskbar, other monitor) nothing docks, so no guide either
    if (!settings.spanZonesAcrossMonitors && PtInRect(&area, pt) && nearest->second < reach)
    {
        const float t = std::clamp((reach - (std::max)(nearest->second, band)) / (reach - band), 0.f, 1.f);
        const float maxDepth = static_cast<float>((std::min)(area.right, area.bottom)) / 4.f;
        guide = ZonesOverlay::EdgeGuide{ nearest->first, t * t * (3.f - 2.f * t), (std::min)((std::max)(band * 1.5f, 72.f), maxDepth), m_dockColors->highlightColor };
    }

    if (!target && !guide)
    {
        HideZones();
        return;
    }

    m_zonesOverlay->SetEdgeGuide(guide);

    if (!target)
    {
        // Only the glow: the cursor is near an edge but nothing would dock yet
        m_dockPreview.reset();
        m_zonesOverlay->DrawActiveZoneSet({}, {}, *m_dockColors, false);
        SetWorkAreaWindowAsTopmost(draggedWindow);
        m_zonesOverlay->Show();
        return;
    }

    if (m_dockPreview && EqualRect(&m_dockPreview.value(), &target->preview))
    {
        return;
    }

    m_dockPreview = target->preview;

    ZonesMap preview;
    preview.emplace(0, Zone(target->preview, 0));
    SetWorkAreaWindowAsTopmost(draggedWindow);
    m_zonesOverlay->DrawActiveZoneSet(preview, { 0 }, *m_dockColors, false, true);
    m_zonesOverlay->Show();
}

bool WorkArea::DockWindow(HWND window, POINT pt, bool edgesOnly)
{
    auto& tree = DockTree();
    const bool removed = tree.Remove(window);

    const RECT area{ 0, 0, m_workAreaRect.width(), m_workAreaRect.height() };
    const auto target = DockTarget(tree, area, pt, edgesOnly);
    if (target)
    {
        tree.Insert(window, get_process_path(window), target.value());
    }

    if (removed || target)
    {
        ApplyDockLayout();
        DockLayouts::instance().SaveData();
    }

    if (target)
    {
        DesktopScroll::RestOnPage(m_uniqueId.monitorId.monitor, window);
    }

    return target.has_value();
}

void WorkArea::DockAtEdge(HWND window, Dock::Edge edge)
{
    auto& tree = DockTree();
    tree.Remove(window);

    const RECT area = DockArea();
    tree.InsertAtEdge(window, get_process_path(window), area, DockGap(), edge);
    ApplyDockLayout();
    DockLayouts::instance().SaveData();
    DesktopScroll::RestOnPage(m_uniqueId.monitorId.monitor, window);
}

void WorkArea::DockPair(HWND window, HWND partner, bool windowFirst, bool sideBySide)
{
    const auto app = get_process_path(window);
    const auto partnerApp = get_process_path(partner);
    windowFirst ? DockTree().Pair(window, app, partner, partnerApp, sideBySide) : DockTree().Pair(partner, partnerApp, window, app, sideBySide);
    ApplyDockLayout();
    DockLayouts::instance().SaveData();
    DesktopScroll::RestOnPage(m_uniqueId.monitorId.monitor, window);
}

Dock::Edge WorkArea::DockSide(HWND window)
{
    const RECT area = DockArea();
    for (const auto& [docked, rect] : DockTree().WindowRects(area, DockGap()))
    {
        if (docked == window)
        {
            return Dock::SideOf(rect, area);
        }
    }

    return Dock::Edge::Left;
}

void WorkArea::DockOnSide(HWND window, Dock::Edge side)
{
    auto& tree = DockTree();
    tree.Remove(window);

    const RECT area = DockArea();
    const auto slot = tree.AutoTarget(area, DockGap(), nullptr);
    tree.Insert(window, get_process_path(window), slot && slot->fill ? slot.value() : Dock::Target{ .node = nullptr, .edge = side });
    ApplyDockLayout();
    DockLayouts::instance().SaveData();
}

bool WorkArea::DockAuto(HWND window, HWND focused)
{
    auto& tree = DockTree();
    const RECT area = DockArea();
    const auto target = tree.AutoTarget(area, DockGap(), focused);
    if (!target)
    {
        return false;
    }

    tree.Insert(window, get_process_path(window), target.value());
    ApplyDockLayout();
    DockLayouts::instance().SaveData();
    DesktopScroll::RestOnPage(m_uniqueId.monitorId.monitor, window);
    return true;
}

bool WorkArea::DockExpand(HWND window, bool apply)
{
    auto& tree = DockTree();
    const RECT area = DockArea();
    if (!apply && tree.Clone().Expand(window, L"", area, DockGap()))
    {
        return true;
    }

    if (apply && tree.Expand(window, get_process_path(window), area, DockGap()))
    {
        ApplyDockLayout();
        DockLayouts::instance().SaveData();
        DesktopScroll::RestOnPage(m_uniqueId.monitorId.monitor, window);
        return true;
    }

    // Nothing docked here: a floating window takes the work area, without being maximized
    if (tree.ShowsWindow())
    {
        return false;
    }

    if (!apply)
    {
        return true;
    }

    FancyZonesWindowUtils::SaveWindowSizeAndOrigin(window);
    FancyZonesWindowUtils::SizeWindowToRect(window, FancyZonesWindowUtils::AdjustRectForSizeWindowToRect(window, area, m_window));
    return true;
}

bool WorkArea::DockToggleSplit(HWND window)
{
    const RECT area = DockArea();
    if (!DockTree().ToggleSplit(window, area, DockGap()))
    {
        return false;
    }

    ApplyDockLayout();
    DockLayouts::instance().SaveData();
    DesktopScroll::RestOnPage(m_uniqueId.monitorId.monitor, window);
    return true;
}

bool WorkArea::DockGrow(HWND window, bool sideBySide, LONG delta)
{
    const RECT area = DockArea();
    if (!DockTree().Grow(window, area, DockGap(), sideBySide, delta))
    {
        return false;
    }

    ApplyDockLayout();
    DesktopScroll::RestOnPage(m_uniqueId.monitorId.monitor, window);
    return true;
}

bool WorkArea::DockMove(HWND window, Dock::Edge direction)
{
    const RECT area = DockArea();
    if (!DockTree().Move(window, area, DockGap(), direction))
    {
        return false;
    }

    ApplyDockLayout();
    DockLayouts::instance().SaveData();
    DesktopScroll::RestOnPage(m_uniqueId.monitorId.monitor, window);
    return true;
}

bool WorkArea::UndockWindow(HWND window)
{
    if (!DockTree().Remove(window))
    {
        return false;
    }

    ApplyDockLayout();
    DockLayouts::instance().SaveData();
    return true;
}

bool WorkArea::DockResized(HWND window, const RECT& fromScreenRect)
{
    auto& tree = DockTree();
    if (Arrange::IsStage() || !tree.Find(window)) // Stage mode froze the dock trees (it may have come on mid-drag)
    {
        return false;
    }

    RECT rect{};
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect))))
    {
        RECT fromRect = fromScreenRect;
        MapWindowRect(nullptr, m_window, &fromRect);
        MapWindowRect(nullptr, m_window, &rect);

        const RECT area = DockArea();
        if (tree.Resize(window, area, DockGap(), fromRect, rect))
        {
            DockLayouts::instance().SaveData();
        }
    }

    // Also puts the window back when it was resized on a side that has no neighbor
    ApplyDockLayout();
    return true;
}

bool WorkArea::DockResizePreview(HWND window, const RECT& fromScreenRect)
{
    if (Arrange::IsStage() || !DockTree().Find(window))
    {
        return false;
    }

    RECT rect{};
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect))))
    {
        return true;
    }

    RECT fromRect = fromScreenRect;
    MapWindowRect(nullptr, m_window, &fromRect);
    MapWindowRect(nullptr, m_window, &rect);

    // On a copy: an edge dragged back to where it was, or Esc, leaves the layout as it was
    auto preview = DockTree().Clone();
    const RECT area = DockArea();
    preview.Resize(window, area, DockGap(), fromRect, rect);

    for (const auto& [other, otherRect] : preview.WindowRects(area, DockGap()))
    {
        // The dragged window is the user's. Same skips as ApplyDockLayout.
        if (other == window || FancyZonesWindowUtils::IsWindowMaximized(other) || otherRect.right <= otherRect.left || otherRect.bottom <= otherRect.top || Arrange::HandsOff(other))
        {
            continue;
        }

        // Already there: no placement (each one restores the window, and a drag sends many)
        RECT frame{};
        if (SUCCEEDED(DwmGetWindowAttribute(other, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame))))
        {
            MapWindowRect(nullptr, m_window, &frame);
            if (EqualRect(&frame, &otherRect))
            {
                continue;
            }
        }

        const auto adjustedRect = FancyZonesWindowUtils::AdjustRectForSizeWindowToRect(other, otherRect, m_window);
        FancyZonesWindowUtils::SizeWindowToRect(other, adjustedRect);
    }

    return true;
}

bool WorkArea::DockSetHidden(HWND window, bool hidden)
{
    auto leaf = DockTree().Find(window);
    if (!leaf || leaf->hidden == hidden)
    {
        return false;
    }

    leaf->hidden = hidden;
    ApplyDockLayout();
    return true;
}

bool WorkArea::DockClaim(HWND window)
{
    // Asked on every window event: most trees keep no slot, and need no list of their leaves
    auto& tree = DockTree();
    if (!tree.HasSlotKeptForApp())
    {
        return false;
    }

    std::wstring app;
    for (auto leaf : tree.Leaves())
    {
        if (leaf->window || leaf->app.empty())
        {
            continue;
        }

        if (app.empty())
        {
            // A window of an elevated app can't be moved from here
            if (!FancyZonesWindowProcessing::IsProcessableAutomatically(window) || (!is_process_elevated() && IsProcessOfWindowElevated(window)))
            {
                return false;
            }

            app = get_process_path(window);
        }

        // ponytail: the first window of the app gets the slot, whatever it shows. Match on the title too if the wrong window of an app keeps landing in a slot.
        if (leaf->app == app)
        {
            leaf->window = window;
            leaf->hidden = DockLayouts::IsHidden(window); // No event may come to say so: a hidden window takes no space
            leaf->placedAt = 0;
            ApplyDockLayout();
            DockLayouts::instance().SaveData();
            return true;
        }
    }

    return false;
}

void WorkArea::DockRecall(Dock::Tree tree)
{
    DockTree() = std::move(tree);
    ApplyDockLayout();
    DockLayouts::instance().SaveData();
    DesktopScroll::RestOnPage(m_uniqueId.monitorId.monitor, nullptr);
}

void WorkArea::ApplyDockLayout()
{
    // Stage mode freezes the dock trees: they keep their windows and places for when the mode is switched back
    if (Arrange::IsStage())
    {
        return;
    }

    // The work areas are recreated a moment after a virtual desktop switch: until then this one is not on screen
    if (VirtualDesktop::instance().GetCurrentVirtualDesktopIdFromRegistry() != m_uniqueId.virtualDesktopId)
    {
        return;
    }

    auto& tree = DockTree();
    const auto now = GetTickCount64();

    // A window that was moved away without a drag (Windows Snap, Win+Shift+arrows, monitor rotation)
    // leaves the layout, otherwise it would be pulled back
    std::vector<HWND> movedAway;
    for (const auto leaf : tree.Leaves())
    {
        const bool settled = leaf->placedAt != 0 && now - leaf->placedAt > PlacementSettleMillis;
        if (!leaf->window || leaf->hidden || !settled || Arrange::HandsOff(leaf->window))
        {
            continue;
        }

        const auto monitor = m_uniqueId.monitorId.monitor;
        const bool onOtherMonitor = monitor && MonitorFromWindow(leaf->window, MONITOR_DEFAULTTONULL) != monitor;
        if (onOtherMonitor || IsWindowArranged(leaf->window))
        {
            movedAway.push_back(leaf->window);
        }
    }

    for (const auto window : movedAway)
    {
        tree.Remove(window);
    }

    const RECT area = DockArea();
    for (const auto& [window, rect] : tree.WindowRects(area, DockGap()))
    {
        if (auto leaf = tree.Find(window); leaf && leaf->placedAt == 0)
        {
            leaf->placedAt = now;
        }

        // Moving a maximized window would restore it. A place squeezed to nothing by the gaps is no place.
        if (FancyZonesWindowUtils::IsWindowMaximized(window) || rect.right <= rect.left || rect.bottom <= rect.top || Arrange::HandsOff(window))
        {
            continue;
        }

        const auto adjustedRect = FancyZonesWindowUtils::AdjustRectForSizeWindowToRect(window, rect, m_window);
        FancyZonesWindowUtils::SaveWindowSizeAndOrigin(window);
        FancyZonesWindowUtils::SizeWindowToRect(window, adjustedRect);
    }

    if (!movedAway.empty())
    {
        DockLayouts::instance().SaveData();
    }
}

#pragma endregion

#pragma region private

bool WorkArea::InitWindow(HINSTANCE hinstance)
{
    m_window = windowPool.NewZonesOverlayWindow(m_workAreaRect, hinstance, this);
    if (!m_window)
    {
        Logger::error(L"No work area window");
        return false;
    }

    m_zonesOverlay = std::make_unique<ZonesOverlay>(m_window);
    return true;
}

void WorkArea::InitLayout(const FancyZonesDataTypes::WorkAreaId& parentUniqueId)
{
    Logger::info(L"Initialize layout on {}, work area rect = {}x{}", m_uniqueId.toString(), m_workAreaRect.width(), m_workAreaRect.height());

    const bool isLayoutAlreadyApplied = AppliedLayouts::instance().IsLayoutApplied(m_uniqueId);
    if (!isLayoutAlreadyApplied)
    {
        if (!AppliedLayouts::instance().CloneLayout(parentUniqueId, m_uniqueId))
        {
            AppliedLayouts::instance().ApplyDefaultLayout(m_uniqueId);
        }

        AppliedLayouts::instance().SaveData();
    }

    CalculateZoneSet();
}

void WorkArea::InitSnappedWindows()
{
    static bool updatePositionOnceOnStartFlag = true;
    Logger::info(L"Init work area {} windows, update positions = {}", m_uniqueId.toString(), updatePositionOnceOnStartFlag);

    for (const auto& window : VirtualDesktop::instance().GetWindowsFromCurrentDesktop())
    {
        auto indexes = FancyZonesWindowProperties::RetrieveZoneIndexProperty(window);
        if (indexes.size() == 0)
        {
            continue;
        }

        if (!m_uniqueId.monitorId.monitor) // one work area across monitors
        {
            Snap(window, indexes, updatePositionOnceOnStartFlag);
        }
        else
        {
            const auto monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
            if (monitor && m_uniqueId.monitorId.monitor == monitor)
            {
                // prioritize snapping on the current monitor if the window was snapped to several work areas
                Snap(window, indexes, updatePositionOnceOnStartFlag);
            }
            else
            {
                // if the window is not snapped on the current monitor, then check the others
                auto savedIndexes = AppZoneHistory::instance().GetAppLastZoneIndexSet(window, m_uniqueId, GetLayoutId());
                if (savedIndexes == indexes)
                {
                    Snap(window, indexes, updatePositionOnceOnStartFlag);
                }
            }
        }
    }

    updatePositionOnceOnStartFlag = false;
}

void WorkArea::CalculateZoneSet()
{
    auto appliedLayout = AppliedLayouts::instance().GetDeviceLayout(m_uniqueId);
    if (!appliedLayout.has_value())
    {
        Logger::error(L"Layout wasn't applied. Can't init layout on work area {}x{}", m_workAreaRect.width(), m_workAreaRect.height());
        return;
    }

    // For custom layouts the spacing, sensitivity radius and zone count live in the custom
    // layout definition (custom-layouts.json), while the applied-layouts.json snapshot keeps a
    // copy taken at apply time. Editing those properties only rewrites custom-layouts.json, so
    // without this sync the snapshot stays stale and the edits don't take effect until the layout
    // is re-applied (see GH #44058). Re-derive the scalar properties from the current custom
    // layout using the same logic the apply path uses (CustomLayouts::GetLayout also derives the
    // canvas zone count from the zone list, keeping it consistent with Layout::Init validation).
    if (appliedLayout->type == FancyZonesDataTypes::ZoneSetLayoutType::Custom)
    {
        if (const auto refreshed = CustomLayouts::instance().GetLayout(appliedLayout->uuid))
        {
            appliedLayout = refreshed;
        }
    }

    m_layout = std::make_unique<Layout>(appliedLayout.value());
    m_layout->Init(m_workAreaRect, m_uniqueId.monitorId.monitor);
}

LRESULT WorkArea::WndProc(UINT message, WPARAM wparam, LPARAM lparam) noexcept
{
    switch (message)
    {
    case WM_NCDESTROY:
    {
        ::DefWindowProc(m_window, message, wparam, lparam);
        SetWindowLongPtr(m_window, GWLP_USERDATA, 0);
    }
    break;

    case WM_ERASEBKGND:
        return 1;

    default:
    {
        return DefWindowProc(m_window, message, wparam, lparam);
    }
    }
    return 0;
}

void WorkArea::SetWorkAreaWindowAsTopmost(HWND draggedWindow) noexcept
{
    if (!m_window)
    {
        return;
    }

    HWND windowInsertAfter = draggedWindow ? draggedWindow : HWND_TOPMOST;

    constexpr UINT flags = SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE;
    SetWindowPos(m_window, windowInsertAfter, 0, 0, 0, 0, flags);
}

#pragma endregion

LRESULT CALLBACK WorkArea::s_WndProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept
{
    auto thisRef = reinterpret_cast<WorkArea*>(GetWindowLongPtr(window, GWLP_USERDATA));
    if ((thisRef == nullptr) && (message == WM_CREATE))
    {
        auto createStruct = reinterpret_cast<LPCREATESTRUCT>(lparam);
        thisRef = static_cast<WorkArea*>(createStruct->lpCreateParams);
        SetWindowLongPtr(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(thisRef));
    }

    return (thisRef != nullptr) ? thisRef->WndProc(message, wparam, lparam) :
                                  DefWindowProc(window, message, wparam, lparam);
}
