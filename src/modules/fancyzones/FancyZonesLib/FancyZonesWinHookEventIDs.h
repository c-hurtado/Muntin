#pragma once

extern UINT WM_PRIV_MOVESIZESTART;
extern UINT WM_PRIV_MOVESIZEEND;
extern UINT WM_PRIV_LOCATIONCHANGE;
extern UINT WM_PRIV_NAMECHANGE;
extern UINT WM_PRIV_WINDOWCREATED;
extern UINT WM_PRIV_WINDOWDESTROYED;
extern UINT WM_PRIV_DOCK_NEW_WINDOW; // Scheduled when a window is created, and only then: it doesn't come when one is shown again
extern UINT WM_PRIV_INIT; // Scheduled when FancyZones is initialized
extern UINT WM_PRIV_VD_SWITCH; // Scheduled when virtual desktop switch occurs
extern UINT WM_PRIV_SNAP_HOTKEY; // Scheduled when we receive a snap hotkey key down press
extern UINT WM_PRIV_SETTINGS_CHANGED; // Scheduled when a watched settings file is updated
extern UINT WM_PRIV_MONITOR_ROTATION_PREVIEW_SHOW; // Scheduled when the monitor rotation preview should be shown
extern UINT WM_PRIV_MONITOR_ROTATION_PREVIEW_HIDE; // Scheduled when the monitor rotation preview should be hidden
extern UINT WM_PRIV_MONITOR_ROTATION_PREVIEW_ROTATE; // Scheduled when monitor rotation preview should rotate windows
extern UINT WM_PRIV_DOCK_VISIBILITY; // Scheduled when a window is minimized, restored or hidden. lparam is non-zero when the window is being minimized
extern UINT WM_PRIV_CAPTION_BUTTONS_REFRESH; // The foreground window changed: the caption buttons follow it
extern UINT WM_PRIV_DESKTOP_DROP; // A window was dragged in the overview (wparam: monitor, lparam: window)
extern UINT WM_PRIV_DESKTOP_MODES; // Mode chips of the overview were clicked (wparam: monitor, lparam: changed and stage page masks)
extern UINT WM_PRIV_DOCK_LOAD; // Scheduled when a named dock layout is to be loaded
extern UINT WM_PRIV_DESKTOP_SCROLL; // A monitor reached another page. wparam is the HMONITOR, null when all of them are back on page 0; lparam is the page
extern UINT WM_PRIV_DOCK_EXPAND; // Middle click somewhere: lparam is the point. A title bar there expands its window.
extern UINT WM_PRIV_STAGE_STRIP_CLICK; // A tile of the Stage strip was clicked: wparam is the HWND of its window
extern UINT WM_PRIV_STAGE_KEY; // A Stage mode chord was swallowed: wparam is the StageKeys::Action, lparam the target window
extern UINT WM_PRIV_DOCK_SLOT; // Scheduled when we receive a key down press to save (wparam is non-zero) or recall a dock layout

void InitializeWinhookEventIds();
