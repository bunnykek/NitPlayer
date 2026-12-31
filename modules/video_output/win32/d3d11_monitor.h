// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * d3d11_monitor: state of the monitor that shows the video
 *****************************************************************************
 * Copyright © 2027 NitPlayer authors
 *****************************************************************************/

#ifndef VLC_D3D11_MONITOR_H
#define VLC_D3D11_MONITOR_H

#include <windows.h>
#include <dxgi1_6.h>

#include <vlc_common.h>
#include <vlc_window.h>

#include <wrl/client.h>

struct d3d11_monitor_state
{
    HMONITOR handle = nullptr;
    bool     hdr = false;    // the desktop is in HDR mode
    float    peak = 0.f;     // brightest level in nits, 0 if unknown
    float    black = 0.f;    // darkest level in nits

    bool operator==(const d3d11_monitor_state &o) const
    {
        return handle == o.handle && hdr == o.hdr && peak == o.peak && black == o.black;
    }
    bool operator!=(const d3d11_monitor_state &o) const { return !(*this == o); }
};

#if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
/** Follows the monitor of a window and its HDR mode. */
class d3d11_monitor_watch
{
public:
    /**
     * Read the current state. This is cheap when nothing changed.
     * \return true if the state differs from the previous one
     */
    bool Update(const vlc_window_t *);
    const d3d11_monitor_state &Get() const { return state; }

private:
    d3d11_monitor_state                   state;
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
};
#else
class d3d11_monitor_watch
{
public:
    bool Update(const vlc_window_t *) { return false; }
    const d3d11_monitor_state &Get() const { return state; }

private:
    d3d11_monitor_state state;
};
#endif

#endif // VLC_D3D11_MONITOR_H
