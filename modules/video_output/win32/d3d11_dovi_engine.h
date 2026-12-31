// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * d3d11_dovi_engine: what the Dolby Vision engines have in common
 *****************************************************************************
 * Copyright © 2027 NitPlayer authors
 *****************************************************************************/

#ifndef VLC_D3D11_DOVI_ENGINE_H
#define VLC_D3D11_DOVI_ENGINE_H

#include "../../video_chroma/d3d11_fmt.h"
#include <vlc_common.h>
#include <vlc_picture.h>

/** What an engine works with. The textures outlive it. */
struct d3d11_dovi_setup
{
    vlc_object_t         *obj;
    ID3D11Device         *device;
    const video_format_t *in;      /**< source format */
    HMONITOR             monitor;

    UINT                 width, height;
    UINT                 rate_num, rate_den;
    ID3D11Texture2D      *input;   /**< P010 */
    ID3D11Texture2D      *output;  /**< R10G10B10A2, a render target */

    bool                 hdr;      /**< output BT.2020 PQ rather than sRGB */
    float                peak;     /**< of the monitor in nits, 0 if unknown */
    float                black;
};

#ifdef __cplusplus
extern "C" {
#endif

/* The libplacebo engine is in C, as the headers of the library need it. */
struct d3d11_dovi_placebo;
struct d3d11_dovi_placebo *D3D11_DoviPlaceboCreate(const struct d3d11_dovi_setup *);
void D3D11_DoviPlaceboDestroy(struct d3d11_dovi_placebo *);
bool D3D11_DoviPlaceboProcess(struct d3d11_dovi_placebo *, const picture_t *);

#ifdef __cplusplus
}

/**
 * Turns the input texture into the output texture, using the Dolby Vision
 * metadata of a picture. Called with the device locked and with a drawing state
 * that engines may change freely.
 */
class d3d11_dovi_engine
{
public:
    virtual ~d3d11_dovi_engine() = default;
    virtual HRESULT Process(picture_t *) = 0;
};

/** The effect installed in Windows, nullptr if it is missing or not suitable */
d3d11_dovi_engine *D3D11_DoviCreateEffect(const d3d11_dovi_setup &);

#endif

#endif // VLC_D3D11_DOVI_ENGINE_H
