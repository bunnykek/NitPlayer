// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * d3d11_dovi: Dolby Vision processing for the Direct3D11 output
 *****************************************************************************
 * Copyright © 2027 NitPlayer authors
 *****************************************************************************/

#ifndef VLC_D3D11_DOVI_H
#define VLC_D3D11_DOVI_H

#include "../../video_chroma/d3d11_fmt.h"
#include <vlc_common.h>
#include <vlc_picture.h>

#include "d3d11_monitor.h"

struct d3d11_dovi;

enum d3d11_dovi_choice
{
    dovi_Auto,    // the effect installed in Windows, else libplacebo
    dovi_Effect,  // same, but tell the user when the effect can't be used
    dovi_Placebo,
    dovi_Off,
};

/**
 * Set up Dolby Vision processing for a stream.
 *
 * \param in source format
 * \param hdr whether to output HDR
 * \return nullptr if the stream has no Dolby Vision or no engine can handle it
 */
#if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
d3d11_dovi *D3D11_DoviCreate(vlc_object_t *, d3d11_device_t *, const video_format_t *in,
                             const d3d11_monitor_state &, bool hdr, d3d11_dovi_choice);
void D3D11_DoviDestroy(d3d11_dovi *);

/** Whether the effect installed in Windows is in use, rather than libplacebo */
bool D3D11_DoviUsesEffect(const d3d11_dovi *);

/** Chroma of the pictures to pass to D3D11_DoviProcess() */
vlc_fourcc_t D3D11_DoviGetInputChroma(const d3d11_dovi *);

/**
 * Describe the pictures returned by D3D11_DoviGetOutput().
 *
 * Only the chroma, size and colorimetry of the format are changed.
 */
const d3d_format_t *D3D11_DoviGetFormat(const d3d11_dovi *, video_format_t *);

/** Process a picture. The device must be locked. */
HRESULT D3D11_DoviProcess(d3d11_dovi *, picture_t *);

picture_sys_d3d11_t *D3D11_DoviGetOutput(d3d11_dovi *);
#else
static inline d3d11_dovi *D3D11_DoviCreate(vlc_object_t *, d3d11_device_t *, const video_format_t *,
                                           const d3d11_monitor_state &, bool, d3d11_dovi_choice) { return nullptr; }
static inline void D3D11_DoviDestroy(d3d11_dovi *) {}
static inline bool D3D11_DoviUsesEffect(const d3d11_dovi *) { return false; }
static inline vlc_fourcc_t D3D11_DoviGetInputChroma(const d3d11_dovi *) { return 0; }
static inline const d3d_format_t *D3D11_DoviGetFormat(const d3d11_dovi *, video_format_t *) { return nullptr; }
static inline HRESULT D3D11_DoviProcess(d3d11_dovi *, picture_t *) { return E_NOTIMPL; }
static inline picture_sys_d3d11_t *D3D11_DoviGetOutput(d3d11_dovi *) { return nullptr; }
#endif

#endif // VLC_D3D11_DOVI_H
