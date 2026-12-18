#include "pch.h"

#include "FancyZonesWinHookEventIDs.h"

UINT WM_PRIV_MOVESIZESTART;
UINT WM_PRIV_MOVESIZEEND;
UINT WM_PRIV_LOCATIONCHANGE;
UINT WM_PRIV_NAMECHANGE;
UINT WM_PRIV_WINDOWCREATED;
UINT WM_PRIV_WINDOWDESTROYED;
UINT WM_PRIV_DOCK_NEW_WINDOW;
UINT WM_PRIV_INIT;
UINT WM_PRIV_VD_SWITCH;
UINT WM_PRIV_SNAP_HOTKEY;
UINT WM_PRIV_SETTINGS_CHANGED;
UINT WM_PRIV_MONITOR_ROTATION_PREVIEW_SHOW;
UINT WM_PRIV_MONITOR_ROTATION_PREVIEW_HIDE;
UINT WM_PRIV_MONITOR_ROTATION_PREVIEW_ROTATE;
UINT WM_PRIV_DOCK_VISIBILITY;
UINT WM_PRIV_DESKTOP_SCROLL;
UINT WM_PRIV_STAGE_STRIP_CLICK;
UINT WM_PRIV_STAGE_KEY;
UINT WM_PRIV_DOCK_SLOT;
UINT WM_PRIV_DOCK_EXPAND;
UINT WM_PRIV_CAPTION_BUTTONS_REFRESH;
UINT WM_PRIV_DOCK_LOAD;
UINT WM_PRIV_DESKTOP_DROP;
UINT WM_PRIV_DESKTOP_MODES;

std::once_flag init_flag;

void InitializeWinhookEventIds()
{
    std::call_once(init_flag, [&] {
        WM_PRIV_MOVESIZESTART = RegisterWindowMessage(L"{f48def23-df42-4c0f-a13d-3eb4a9e204d4}");
        WM_PRIV_MOVESIZEEND = RegisterWindowMessage(L"{805d643c-804d-4728-b533-907d760ebaf0}");
        WM_PRIV_LOCATIONCHANGE = RegisterWindowMessage(L"{d56c5ee7-58e5-481c-8c4f-8844cf4d0347}");
        WM_PRIV_NAMECHANGE = RegisterWindowMessage(L"{b7b30c61-bfa0-4d95-bcde-fc4f2cbf6d76}");
        WM_PRIV_WINDOWCREATED = RegisterWindowMessage(L"{bdb10669-75da-480a-9ec4-eeebf09a02d7}");
        WM_PRIV_WINDOWDESTROYED = RegisterWindowMessage(L"{567612f4-549d-4975-989f-84f6692749f0}");
        WM_PRIV_DOCK_NEW_WINDOW = RegisterWindowMessage(L"{3d1f7b86-5a2e-4f09-b6c1-8e47a2d05f3c}");
        WM_PRIV_INIT = RegisterWindowMessage(L"{469818a8-00fa-4069-b867-a1da484fcd9a}");
        WM_PRIV_VD_SWITCH = RegisterWindowMessage(L"{128c2cb0-6bdf-493e-abbe-f8705e04aa95}");
        WM_PRIV_SNAP_HOTKEY = RegisterWindowMessage(L"{72f4fd8e-23f1-43ab-bbbc-029363df9a84}");
        WM_PRIV_SETTINGS_CHANGED = RegisterWindowMessage(L"{89ca3Daa-bf2d-4e73-9f3f-c60716364e27}");
        WM_PRIV_MONITOR_ROTATION_PREVIEW_SHOW = RegisterWindowMessage(L"{98426d34-6138-4613-ad61-34ad0294ff15}");
        WM_PRIV_MONITOR_ROTATION_PREVIEW_HIDE = RegisterWindowMessage(L"{0598cbfd-908c-4c72-802a-03da9bdff7c8}");
        WM_PRIV_MONITOR_ROTATION_PREVIEW_ROTATE = RegisterWindowMessage(L"{ea0e8fc6-161a-49fd-bbe4-441fd956236a}");
        WM_PRIV_DOCK_VISIBILITY = RegisterWindowMessage(L"{3c1f6f0e-7a55-4b0e-9d5b-6f1f0a8d2b41}");
        WM_PRIV_DESKTOP_SCROLL = RegisterWindowMessage(L"{6f3a9d52-1b7e-4c08-9e41-2d8c5b0a7f16}");
        WM_PRIV_STAGE_KEY = RegisterWindowMessage(L"{4a9d1e37-6c25-4b83-9f0e-1d7a3c5b8e92}");
        WM_PRIV_STAGE_STRIP_CLICK = RegisterWindowMessage(L"{e5b3a7d0-2c64-4f19-b8a1-0d9f6c3e7a45}");
        WM_PRIV_DOCK_SLOT = RegisterWindowMessage(L"{b84e2a1c-0d0f-4c57-8a36-5e2f9c7d1e63}");
        WM_PRIV_CAPTION_BUTTONS_REFRESH = RegisterWindowMessage(L"{9c1f3a52-7d84-4b0e-a6c3-2f5e8d1b4a70}");
        WM_PRIV_DOCK_EXPAND = RegisterWindowMessage(L"{d2a7c4e1-5b39-4f6a-8e0d-7c1b9a3f5e28}");
        WM_PRIV_DESKTOP_DROP = RegisterWindowMessage(L"{a4f0c6d8-51b2-4e7a-9c13-2d8e6b9f4a70}");
        WM_PRIV_DESKTOP_MODES = RegisterWindowMessage(L"{6b1d9e52-7c3a-4f08-a9d4-13c5e8b27f61}");
        WM_PRIV_DOCK_LOAD = RegisterWindowMessage(L"{6e0d6c52-2f4b-4c1e-9a7d-3b8e5f1a9c24}");
    });
}
