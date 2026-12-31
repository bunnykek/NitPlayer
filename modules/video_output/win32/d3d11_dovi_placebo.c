// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * d3d11_dovi_placebo: Dolby Vision processing by libplacebo
 *****************************************************************************
 * Copyright © 2027 NitPlayer authors
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include "d3d11_dovi_engine.h"
#include "../libplacebo/utils.h"

#include <libplacebo/d3d11.h>
#include <libplacebo/renderer.h>

struct d3d11_dovi_placebo
{
    vlc_object_t            *obj;
    pl_log                  log;
    pl_d3d11                d3d11;
    pl_renderer             renderer;

    pl_tex                  luma, chroma, output;
    struct pl_frame         source, target;
    struct pl_dovi_metadata metadata;
    struct pl_render_params params;
};

struct d3d11_dovi_placebo *D3D11_DoviPlaceboCreate(const struct d3d11_dovi_setup *setup)
{
    struct d3d11_dovi_placebo *pl = calloc(1, sizeof(*pl));
    if (unlikely(pl == NULL))
        return NULL;
    pl->obj = setup->obj;
    pl->log = vlc_placebo_CreateLog(setup->obj);

    struct pl_d3d11_params params = pl_d3d11_default_params;
    params.device = setup->device;
    pl->d3d11 = pl_d3d11_create(pl->log, &params);
    if (pl->d3d11 == NULL)
        goto error;

    pl_gpu gpu = pl->d3d11->gpu;
    pl->renderer = pl_renderer_create(pl->log, gpu);
    pl->luma = pl_d3d11_wrap(gpu, pl_d3d11_wrap_params(
        .tex = (ID3D11Resource *) setup->input,
        .fmt = DXGI_FORMAT_R16_UNORM,
        .w   = setup->width,
        .h   = setup->height,
    ));
    pl->chroma = pl_d3d11_wrap(gpu, pl_d3d11_wrap_params(
        .tex = (ID3D11Resource *) setup->input,
        .fmt = DXGI_FORMAT_R16G16_UNORM,
        .w   = setup->width / 2,
        .h   = setup->height / 2,
    ));
    pl->output = pl_d3d11_wrap(gpu, pl_d3d11_wrap_params(
        .tex = (ID3D11Resource *) setup->output,
    ));
    if (!pl->renderer || !pl->luma || !pl->chroma || !pl->output)
        goto error;

    video_format_t fmt = *setup->in;
    fmt.i_chroma = VLC_CODEC_P010;
    pl->source = (struct pl_frame) {
        .num_planes = 2,
        .planes = {
            { .texture = pl->luma,   .components = 1, .component_mapping = { 0 } },
            { .texture = pl->chroma, .components = 2, .component_mapping = { 1, 2 } },
        },
        .repr  = vlc_placebo_ColorRepr(&fmt),
        .color = vlc_placebo_ColorSpace(&fmt),
    };
    // ten bits at the top of sixteen
    pl->source.repr.bits = (struct pl_bit_encoding) {
        .sample_depth = 16, .color_depth = 10, .bit_shift = 6,
    };
    enum pl_chroma_location location = vlc_placebo_ChromaLoc(&fmt);
    pl_frame_set_chroma_location(&pl->source, location != PL_CHROMA_UNKNOWN ? location
                                                                            : PL_CHROMA_LEFT);

    pl->target = (struct pl_frame) {
        .num_planes = 1,
        .planes = {
            { .texture = pl->output, .components = 4, .component_mapping = { 0, 1, 2, 3 } },
        },
        .repr = {
            .sys    = PL_COLOR_SYSTEM_RGB,
            .levels = PL_COLOR_LEVELS_FULL,
            .bits   = { .sample_depth = 10, .color_depth = 10 },
        },
    };
    if (setup->hdr)
    {
        pl->target.color.primaries    = PL_COLOR_PRIM_BT_2020;
        pl->target.color.transfer     = PL_COLOR_TRC_PQ;
        pl->target.color.hdr.max_luma = setup->peak > 0.f ? setup->peak : 1000.f;
        pl->target.color.hdr.min_luma = setup->black;
    }
    else
        pl->target.color = pl_color_space_srgb;

    pl->params = pl_render_default_params;
    // The metadata tells how bright each scene is. Measuring it as well would
    // make every picture wait for the GPU.
    pl->params.peak_detect_params = NULL;
    // Only the chroma gets scaled here. This takes one pass instead of several,
    // which matters for 4K video with many pictures per second.
    pl->params.upscaler = &pl_filter_bicubic;
    // Above 4K at 60 pictures per second even that is too much for common GPUs.
    const double rate = (double) setup->rate_num / setup->rate_den;
    if (rate * setup->width * setup->height > 3840. * 2160. * 61.)
        pl->params.upscaler = &pl_filter_bilinear;
    return pl;

error:
    msg_Err(setup->obj, "failed to set up libplacebo for Dolby Vision");
    D3D11_DoviPlaceboDestroy(pl);
    return NULL;
}

void D3D11_DoviPlaceboDestroy(struct d3d11_dovi_placebo *pl)
{
    if (pl->d3d11 != NULL)
    {
        pl_renderer_destroy(&pl->renderer);
        pl_tex_destroy(pl->d3d11->gpu, &pl->output);
        pl_tex_destroy(pl->d3d11->gpu, &pl->chroma);
        pl_tex_destroy(pl->d3d11->gpu, &pl->luma);
        pl_d3d11_destroy(&pl->d3d11);
    }
    pl_log_destroy(&pl->log);
    free(pl);
}

bool D3D11_DoviPlaceboProcess(struct d3d11_dovi_placebo *pl, const picture_t *picture)
{
    // Keeps what the previous picture had if there is no metadata in this one.
    vlc_placebo_frame_DoviMetadata(&pl->source, picture, &pl->metadata);
    return pl_render_image(pl->renderer, &pl->source, &pl->target, &pl->params);
}
