// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * d3d11_dovi: Dolby Vision processing by the effect installed in Windows
 *****************************************************************************
 * Copyright © 2027 NitPlayer authors
 *****************************************************************************/

#ifndef VLC_D3D11_DOVI_H
#define VLC_D3D11_DOVI_H

#include "../../video_chroma/d3d11_fmt.h"
#include <vlc_common.h>
#include <vlc_picture.h>
#include <vlc_window.h>

struct d3d11_dovi;

/**
 * Set up Dolby Vision processing for a stream.
 *
 * \param in source format, which must carry a Dolby Vision configuration
 * \param window window the video is shown in
 * \param allow_hdr whether to output HDR when the desktop is in HDR mode
 * \return NULL if the stream or the system is not supported
 */
#if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
d3d11_dovi *D3D11_DoviCreate(vlc_object_t *, d3d11_device_t *, const video_format_t *in,
                             const vlc_window_t *window, bool allow_hdr);
void D3D11_DoviDestroy(d3d11_dovi *);

/**
 * Describe the pictures returned by D3D11_DoviGetOutput().
 *
 * Only the chroma, size and colorimetry of the format are changed.
 */
const d3d_format_t *D3D11_DoviGetFormat(const d3d11_dovi *, video_format_t *);

/** Process a picture. The device must be locked. */
HRESULT D3D11_DoviProcess(vlc_object_t *, d3d11_dovi *, picture_t *);

picture_sys_d3d11_t *D3D11_DoviGetOutput(d3d11_dovi *);
#else
static inline d3d11_dovi *D3D11_DoviCreate(vlc_object_t *, d3d11_device_t *, const video_format_t *,
                                           const vlc_window_t *, bool) { return nullptr; }
static inline void D3D11_DoviDestroy(d3d11_dovi *) {}
static inline const d3d_format_t *D3D11_DoviGetFormat(const d3d11_dovi *, video_format_t *) { return nullptr; }
static inline HRESULT D3D11_DoviProcess(vlc_object_t *, d3d11_dovi *, picture_t *) { return E_NOTIMPL; }
static inline picture_sys_d3d11_t *D3D11_DoviGetOutput(d3d11_dovi *) { return nullptr; }
#endif

#endif // VLC_D3D11_DOVI_H
