// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * d3d11_dovi: Dolby Vision processing for the Direct3D11 output
 *****************************************************************************
 * Copyright © 2027 NitPlayer authors
 *****************************************************************************/

/*
 * Sits between the decoder and the usual rendering: takes P010 pictures with
 * their Dolby Vision metadata and gives RGB pictures mapped to the display. An
 * engine does the actual work, see d3d11_dovi_engine.h.
 */

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include "d3d11_dovi.h"

#if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)

#include "d3d11_dovi_engine.h"

#include <initguid.h>
#include <d3d11_1.h>

#include <memory>
#include <new>

#ifdef __SSE2__
# include <emmintrin.h>
#endif

using Microsoft::WRL::ComPtr;

struct d3d11_dovi
{
    vlc_object_t                     *obj = nullptr;
    d3d11_device_t                   *d3d_dev = nullptr;
    vlc_fourcc_t                     input_chroma = 0;
    UINT                             width = 0, height = 0;
    bool                             hdr = false;
    bool                             warned = false;

    ComPtr<ID3D11Texture2D>          input_texture;
    ComPtr<ID3D11Texture2D>          output_texture;
    ComPtr<ID3D11ShaderResourceView> output_srv;
    picture_sys_d3d11_t              picsys{};

    // For pictures in main memory. More than one, so that writing a picture
    // does not wait for the GPU to be done with the previous one.
    ComPtr<ID3D11Texture2D>          upload[3];
    unsigned                         next_upload = 0;

    // Drawing state of the engines. They change it, and the display expects
    // its own state to stay as it was.
    ComPtr<ID3D11DeviceContext1>     context1;
    ComPtr<ID3DDeviceContextState>   state;

    std::unique_ptr<d3d11_dovi_engine> engine;
    bool                             uses_effect = false;
};

namespace {

/* Uses the drawing state of the engines for as long as it exists. */
class engine_state
{
public:
    explicit engine_state(d3d11_dovi *dv) : context(dv->context1.Get())
    {
        context->SwapDeviceContextState(dv->state.Get(), &player_state);
    }
    ~engine_state()
    {
        context->SwapDeviceContextState(player_state.Get(), nullptr);
    }
    engine_state(const engine_state &) = delete;
    engine_state &operator=(const engine_state &) = delete;

private:
    ID3D11DeviceContext1           *context;
    ComPtr<ID3DDeviceContextState> player_state;
};

class placebo_engine : public d3d11_dovi_engine
{
public:
    explicit placebo_engine(d3d11_dovi_placebo *pl_) : pl(pl_) {}
    ~placebo_engine() override { D3D11_DoviPlaceboDestroy(pl); }
    HRESULT Process(picture_t *picture) override
    {
        return D3D11_DoviPlaceboProcess(pl, picture) ? S_OK : E_FAIL;
    }

private:
    d3d11_dovi_placebo *pl;
};

} // namespace

static HRESULT CreateState(d3d11_dovi *dv)
{
    ComPtr<ID3D11Device1> device;
    HRESULT hr = dv->d3d_dev->d3ddevice->QueryInterface(IID_GRAPHICS_PPV_ARGS(&device));
    if (SUCCEEDED(hr))
        hr = dv->d3d_dev->d3dcontext->QueryInterface(IID_GRAPHICS_PPV_ARGS(&dv->context1));
    if (FAILED(hr))
        return hr;
    const D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
    const UINT flags = device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED ?
                       D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    return device->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION,
                                            __uuidof(ID3D11Device1), nullptr, &dv->state);
}

static HRESULT CreateTextures(d3d11_dovi *dv)
{
    ID3D11Device *device = dv->d3d_dev->d3ddevice;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = dv->width;
    desc.Height = dv->height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    desc.Format = DXGI_FORMAT_P010;
    HRESULT hr = device->CreateTexture2D(&desc, nullptr, &dv->input_texture);
    if (FAILED(hr))
        return hr;

    desc.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
    desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
    hr = device->CreateTexture2D(&desc, nullptr, &dv->output_texture);
    if (FAILED(hr))
        return hr;

    if (dv->input_chroma != VLC_CODEC_D3D11_OPAQUE_10B)
    {
        desc.Format = DXGI_FORMAT_P010;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        for (auto &texture : dv->upload)
        {
            hr = device->CreateTexture2D(&desc, nullptr, &texture);
            if (FAILED(hr))
                return hr;
        }
    }

    const d3d_format_t *format = D3D11_RenderFormat(DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_UNKNOWN, false);
    ID3D11Texture2D *textures[DXGI_MAX_SHADER_VIEW] = {};
    for (auto &texture : textures)
        texture = dv->output_texture.Get();
    if (format == nullptr ||
        D3D11_AllocateResourceView(vlc_object_logger(dv->obj), device, format,
                                   textures, 0, dv->output_srv.GetAddressOf()) != VLC_SUCCESS)
        return E_FAIL;
    dv->picsys.texture[0] = dv->output_texture.Get();
    dv->picsys.renderSrc[0] = dv->output_srv.Get();
    return S_OK;
}

static void CreateEngine(d3d11_dovi *dv, const d3d11_dovi_setup &setup, d3d11_dovi_choice choice)
{
    if (choice != dovi_Placebo)
    {
        dv->engine.reset(D3D11_DoviCreateEffect(setup));
        dv->uses_effect = dv->engine != nullptr;
    }
#ifdef HAVE_LIBPLACEBO_D3D11
    if (dv->engine == nullptr)
    {
        d3d11_dovi_placebo *pl = D3D11_DoviPlaceboCreate(&setup);
        if (pl != nullptr)
        {
            dv->engine.reset(new (std::nothrow) placebo_engine(pl));
            if (dv->engine == nullptr)
                D3D11_DoviPlaceboDestroy(pl);
        }
    }
#endif
}

d3d11_dovi *D3D11_DoviCreate(vlc_object_t *obj, d3d11_device_t *d3d_dev, const video_format_t *in,
                             const d3d11_monitor_state &monitor, bool hdr, d3d11_dovi_choice choice)
{
    if (choice == dovi_Off ||
        in->dovi.version_major == 0 || !in->dovi.rpu_present || !in->dovi.bl_present)
        return nullptr;

    vlc_fourcc_t chroma;
    switch (in->i_chroma)
    {
        case VLC_CODEC_D3D11_OPAQUE_10B:
        case VLC_CODEC_P010:
        case VLC_CODEC_I420_10L:
            chroma = in->i_chroma;
            break;
        case VLC_CODEC_NVDEC_OPAQUE_10B:
            chroma = VLC_CODEC_P010;
            break;
        default:
            msg_Dbg(obj, "Dolby Vision is not supported with %4.4s pictures",
                    reinterpret_cast<const char *>(&in->i_chroma));
            return nullptr;
    }

    std::unique_ptr<d3d11_dovi> dv(new (std::nothrow) d3d11_dovi());
    if (unlikely(dv == nullptr))
        return nullptr;
    dv->obj = obj;
    dv->d3d_dev = d3d_dev;
    dv->input_chroma = chroma;
    // Leave out the padding of the decoder. With an offset the user may have
    // cropped the video and can undo that later, so keep everything then.
    const bool padded = in->i_x_offset == 0 && in->i_y_offset == 0;
    dv->width = ((padded ? in->i_visible_width : in->i_width) + 1) & ~1;
    dv->height = ((padded ? in->i_visible_height : in->i_height) + 1) & ~1;
    dv->hdr = hdr;

    HRESULT hr = CreateTextures(dv.get());
    if (SUCCEEDED(hr))
        hr = CreateState(dv.get());
    if (FAILED(hr))
    {
        msg_Err(obj, "failed to set up Dolby Vision (hr=0x%lX)", hr);
        return nullptr;
    }

    d3d11_dovi_setup setup{};
    setup.obj = obj;
    setup.device = d3d_dev->d3ddevice;
    setup.in = in;
    setup.monitor = monitor.handle;
    setup.width = dv->width;
    setup.height = dv->height;
    setup.rate_num = in->i_frame_rate ? in->i_frame_rate : 24;
    setup.rate_den = in->i_frame_rate && in->i_frame_rate_base ? in->i_frame_rate_base : 1;
    setup.input = dv->input_texture.Get();
    setup.output = dv->output_texture.Get();
    setup.hdr = hdr;
    setup.peak = monitor.peak;
    setup.black = monitor.black;

    d3d11_device_lock(d3d_dev);
    {
        engine_state swapped(dv.get());
        CreateEngine(dv.get(), setup, choice);
    }
    d3d11_device_unlock(d3d_dev);

    if (dv->engine == nullptr)
    {
        msg_Warn(obj, "nothing can process this Dolby Vision video");
        return nullptr;
    }
    msg_Info(obj, "Dolby Vision profile %u: using %s, %s output", in->dovi.profile,
             dv->uses_effect ? "the effect installed in Windows" : "libplacebo",
             hdr ? "HDR" : "SDR");
    return dv.release();
}

void D3D11_DoviDestroy(d3d11_dovi *dv)
{
    d3d11_device_lock(dv->d3d_dev);
    {
        engine_state swapped(dv);
        dv->engine.reset();
    }
    d3d11_device_unlock(dv->d3d_dev);
    delete dv;
}

bool D3D11_DoviUsesEffect(const d3d11_dovi *dv)
{
    return dv->uses_effect;
}

vlc_fourcc_t D3D11_DoviGetInputChroma(const d3d11_dovi *dv)
{
    return dv->input_chroma;
}

const d3d_format_t *D3D11_DoviGetFormat(const d3d11_dovi *dv, video_format_t *fmt)
{
    const d3d_format_t *format = D3D11_RenderFormat(DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_UNKNOWN, false);
    fmt->i_chroma    = format->fourcc;
    fmt->i_width     = dv->width;
    fmt->i_height    = dv->height;
    fmt->color_range = COLOR_RANGE_FULL;
    if (dv->hdr)
    {
        fmt->primaries = COLOR_PRIMARIES_BT2020;
        fmt->transfer  = TRANSFER_FUNC_SMPTE_ST2084;
        fmt->space     = COLOR_SPACE_BT2020;
    }
    else
    {
        fmt->primaries = COLOR_PRIMARIES_BT709;
        fmt->transfer  = TRANSFER_FUNC_SRGB;
        fmt->space     = COLOR_SPACE_BT709;
    }
    return format;
}

static void CopyPlane(uint8_t *dst, size_t dst_pitch, const plane_t &src, size_t width, size_t lines)
{
    width = __MIN(width, (size_t)src.i_pitch);
    lines = __MIN(lines, (size_t)src.i_lines);
    for (size_t y = 0; y < lines; y++)
        memcpy(dst + y * dst_pitch, src.p_pixels + y * src.i_pitch, width);
}

/* Copy I420 with ten bits at the bottom of sixteen to P010, which has them at
 * the top and interleaves the chroma. */
static void CopyPlanar(uint8_t *dst_y, uint8_t *dst_uv, size_t dst_pitch,
                       const picture_t *picture, size_t width, size_t height)
{
    const plane_t &py = picture->p[Y_PLANE], &pu = picture->p[U_PLANE], &pv = picture->p[V_PLANE];

    width = __MIN(width, (size_t)py.i_pitch / 2);
    height = __MIN(height, (size_t)py.i_lines);
    for (size_t y = 0; y < height; y++)
    {
        auto *dst = reinterpret_cast<uint16_t *>(dst_y + y * dst_pitch);
        auto *src = reinterpret_cast<const uint16_t *>(py.p_pixels + y * py.i_pitch);
        size_t x = 0;
#ifdef __SSE2__
        for (; x + 8 <= width; x += 8)
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + x),
                _mm_slli_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(src + x)), 6));
#endif
        for (; x < width; x++)
            dst[x] = src[x] << 6;
    }

    width = __MIN(width / 2, (size_t)__MIN(pu.i_pitch, pv.i_pitch) / 2);
    height = __MIN(height / 2, (size_t)__MIN(pu.i_lines, pv.i_lines));
    for (size_t y = 0; y < height; y++)
    {
        auto *dst = reinterpret_cast<uint16_t *>(dst_uv + y * dst_pitch);
        auto *u = reinterpret_cast<const uint16_t *>(pu.p_pixels + y * pu.i_pitch);
        auto *v = reinterpret_cast<const uint16_t *>(pv.p_pixels + y * pv.i_pitch);
        size_t x = 0;
#ifdef __SSE2__
        for (; x + 8 <= width; x += 8)
        {
            const __m128i us = _mm_slli_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(u + x)), 6);
            const __m128i vs = _mm_slli_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(v + x)), 6);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + 2 * x), _mm_unpacklo_epi16(us, vs));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + 2 * x + 8), _mm_unpackhi_epi16(us, vs));
        }
#endif
        for (; x < width; x++)
        {
            dst[2 * x] = u[x] << 6;
            dst[2 * x + 1] = v[x] << 6;
        }
    }
}

/* Fill the input texture with a picture. */
static HRESULT CopyInput(d3d11_dovi *dv, picture_t *picture)
{
    ID3D11DeviceContext *context = dv->d3d_dev->d3dcontext;

    if (dv->input_chroma == VLC_CODEC_D3D11_OPAQUE_10B)
    {
        // Decoder surfaces are padded and may not be readable by shaders.
        picture_sys_d3d11_t *src = ActiveD3D11PictureSys(picture);
        D3D11_TEXTURE2D_DESC desc;
        src->texture[KNOWN_DXGI_INDEX]->GetDesc(&desc);
        const D3D11_BOX box = { 0, 0, 0, __MIN(dv->width, desc.Width), __MIN(dv->height, desc.Height), 1 };
        context->CopySubresourceRegion(dv->input_texture.Get(), 0, 0, 0, 0,
                                       src->resource[KNOWN_DXGI_INDEX], src->slice_index, &box);
        return S_OK;
    }

    ID3D11Texture2D *upload = dv->upload[dv->next_upload].Get();
    dv->next_upload = (dv->next_upload + 1) % ARRAY_SIZE(dv->upload);

    D3D11_MAPPED_SUBRESOURCE mapped;
    HRESULT hr = context->Map(upload, 0, D3D11_MAP_WRITE, 0, &mapped);
    if (FAILED(hr))
        return hr;
    auto *dst = static_cast<uint8_t *>(mapped.pData);
    uint8_t *dst_uv = dst + (size_t)mapped.RowPitch * dv->height;
    if (dv->input_chroma == VLC_CODEC_P010)
    {
        CopyPlane(dst, mapped.RowPitch, picture->p[0], dv->width * 2, dv->height);
        CopyPlane(dst_uv, mapped.RowPitch, picture->p[1], dv->width * 2, dv->height / 2);
    }
    else
        CopyPlanar(dst, dst_uv, mapped.RowPitch, picture, dv->width, dv->height);
    context->Unmap(upload, 0);
    context->CopyResource(dv->input_texture.Get(), upload);
    return S_OK;
}

HRESULT D3D11_DoviProcess(d3d11_dovi *dv, picture_t *picture)
{
    HRESULT hr = CopyInput(dv, picture);
    if (SUCCEEDED(hr))
    {
        engine_state swapped(dv);
        hr = dv->engine->Process(picture);
    }
    if (FAILED(hr) && !dv->warned)
    {
        msg_Err(dv->obj, "Dolby Vision processing failed (hr=0x%lX)", hr);
        dv->warned = true;
    }
    return hr;
}

picture_sys_d3d11_t *D3D11_DoviGetOutput(d3d11_dovi *dv)
{
    return &dv->picsys;
}

#endif // WINAPI_PARTITION_DESKTOP
