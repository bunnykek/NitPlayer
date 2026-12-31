// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * d3d11_monitor: state of the monitor that shows the video
 *****************************************************************************
 * Copyright © 2027 NitPlayer authors
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include "d3d11_monitor.h"
#include "../../video_chroma/d3d11_fmt.h"

#if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)

using Microsoft::WRL::ComPtr;

struct window_search
{
    HWND     best;
    LONGLONG area;
};

static BOOL CALLBACK FindLargestWindow(HWND hwnd, LPARAM lparam)
{
    auto *search = reinterpret_cast<window_search *>(lparam);
    DWORD pid = 0;
    RECT rect;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(hwnd) && GetWindowRect(hwnd, &rect))
    {
        const LONGLONG area = (LONGLONG)(rect.right - rect.left) * (rect.bottom - rect.top);
        if (area > search->area)
            *search = { hwnd, area };
    }
    return TRUE;
}

static HMONITOR GetMonitor(const vlc_window_t *window)
{
    HWND hwnd = nullptr;
    if (window->type == VLC_WINDOW_TYPE_HWND)
        hwnd = static_cast<HWND>(window->handle.hwnd);
    else
    {
        // A composition visual does not tell which window it is in, but that is
        // nearly always the largest one of the player.
        window_search search = {};
        EnumWindows(FindLargestWindow, reinterpret_cast<LPARAM>(&search));
        hwnd = search.best;
    }
    return MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
}

bool d3d11_monitor_watch::Update(const vlc_window_t *window)
{
    d3d11_monitor_state current;
    current.handle = GetMonitor(window);

    // A factory describes the displays as they were when it was created.
    if (factory && factory->IsCurrent() && current.handle == state.handle)
        return false;
    factory.Reset();
    if (FAILED(CreateDXGIFactory1(IID_GRAPHICS_PPV_ARGS(factory.GetAddressOf()))))
        return false;

    ComPtr<IDXGIAdapter> adapter;
    for (UINT a = 0; SUCCEEDED(factory->EnumAdapters(a, adapter.ReleaseAndGetAddressOf())); a++)
    {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; SUCCEEDED(adapter->EnumOutputs(o, output.ReleaseAndGetAddressOf())); o++)
        {
            ComPtr<IDXGIOutput6> output6;
            DXGI_OUTPUT_DESC1 desc;
            if (FAILED(output.As(&output6)) || FAILED(output6->GetDesc1(&desc)) ||
                desc.Monitor != current.handle)
                continue;
            current.hdr   = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            current.peak  = desc.MaxLuminance;
            current.black = desc.MinLuminance;
        }
    }

    const bool changed = current != state;
    state = current;
    return changed;
}

#endif // WINAPI_PARTITION_DESKTOP
