// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * d3d11_dovi: Dolby Vision processing by the effect installed in Windows
 *****************************************************************************
 * Copyright © 2027 NitPlayer authors
 *****************************************************************************/

/*
 * Windows lets packages register "video renderer effects": Media Foundation
 * transforms that a video renderer runs on decoded pictures. The Dolby Vision
 * Extensions package provides one. It takes P010 pictures, each with its Dolby
 * Vision metadata (RPU) attached, and returns RGB pictures mapped to the
 * display. Only documented Windows interfaces are used to find and drive it.
 *
 * Behaviour that the documentation does not mention:
 *  - The RPU must include its two byte NAL unit header. Without it the RPU is
 *    ignored and the output is black.
 *  - The RPU sample needs the same time as its picture, and it must be above
 *    zero. Other pictures come out black.
 *  - The input type must not describe the colorimetry. Profile 5 uses its own
 *    color space, and any description gives wrong colors.
 *  - The output device is a Windows.Graphics.Display.DisplayInformation, which
 *    needs a dispatcher queue on its thread. Other objects crash the effect.
 */

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include "d3d11_dovi.h"

#if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)

#include <vlc_ancillary.h>
#include <vlc_threads.h>

#include <initguid.h>
#include <d3d11_1.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <winstring.h>

#include <new>

#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

// Missing from the mingw-w64 headers
DEFINE_GUID(NIT_MFT_CATEGORY_VIDEO_RENDERER_EFFECT,
            0x145cd8b4, 0x92f4, 0x4b23, 0x8a, 0xe7, 0xe0, 0xdf, 0x06, 0xc2, 0xda, 0x95);
DEFINE_GUID(NIT_MFT_ENUM_VIDEO_RENDERER_EXTENSION_PROFILE,
            0x62c56928, 0x9a4e, 0x443b, 0xb9, 0xdc, 0xca, 0xc8, 0x30, 0xc2, 0x41, 0x00);
DEFINE_GUID(NIT_MF_MT_VIDEO_RENDERER_EXTENSION_PROFILE,
            0x8437d4b9, 0xd448, 0x4fcd, 0x9b, 0x6b, 0x83, 0x9b, 0xf9, 0x6c, 0x77, 0x98);
DEFINE_GUID(NIT_MFSampleExtension_ForwardedDecodeUnits,
            0x424c754c, 0x97c8, 0x48d6, 0x87, 0x77, 0xfc, 0x41, 0xf7, 0xb6, 0x08, 0x79);
DEFINE_GUID(NIT_MFSampleExtension_ForwardedDecodeUnitType,
            0x089e57c7, 0x47d3, 0x4a26, 0xbf, 0x9c, 0x4b, 0x64, 0xfa, 0xfb, 0x5d, 0x1e);
static constexpr UINT32 NIT_MF_DECODE_UNIT_NAL = 0;

DEFINE_GUID(NIT_IID_IMFVideoProcessorControl3,
            0x2424b3f2, 0xeb23, 0x40f1, 0x91, 0xaa, 0x74, 0xbd, 0xde, 0xea, 0x08, 0x83);
DEFINE_GUID(NIT_IID_IDisplayInformation,
            0xbed112ae, 0xadc3, 0x4dc9, 0xae, 0x65, 0x85, 0x1f, 0x4d, 0x7d, 0x47, 0x99);
DEFINE_GUID(NIT_IID_IDisplayInformationStaticsInterop,
            0x7449121c, 0x382b, 0x4705, 0x8d, 0xa7, 0xa7, 0x95, 0xba, 0x48, 0x20, 0x13);
DEFINE_GUID(NIT_IID_IAsyncInfo,
            0x00000036, 0x0000, 0x0000, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);

namespace {

// Call a method of an interface that the headers do not declare.
template <typename... Args>
HRESULT CallMethod(IUnknown *obj, size_t slot, Args... args)
{
    using method = HRESULT (STDMETHODCALLTYPE *)(IUnknown *, Args...);
    return (*reinterpret_cast<method **>(obj))[slot](obj, args...);
}
constexpr size_t SLOT_IMFVideoProcessorControl3_SetOutputDevice = 15;
constexpr size_t SLOT_IDisplayInformationStaticsInterop_GetForMonitor = 7;
constexpr size_t SLOT_IDispatcherQueueController_ShutdownQueueAsync = 7;
constexpr size_t SLOT_IAsyncInfo_get_Status = 7;

struct DispatcherQueueOptions
{
    DWORD dwSize;
    int   threadType;
    int   apartmentType;
};
constexpr int DQTYPE_THREAD_CURRENT = 2;
constexpr int DQTAT_COM_NONE = 0;

// Loaded at run time so that the module still opens on systems without them.
struct mf_api
{
    HMODULE mfplat = nullptr, combase = nullptr, messaging = nullptr;

    decltype(&::MFStartup)                 Startup = nullptr;
    decltype(&::MFShutdown)                Shutdown = nullptr;
    decltype(&::MFTEnumEx)                 TEnumEx = nullptr;
    decltype(&::MFCreateMediaType)         CreateMediaType = nullptr;
    decltype(&::MFCreateSample)            CreateSample = nullptr;
    decltype(&::MFCreateMemoryBuffer)      CreateMemoryBuffer = nullptr;
    decltype(&::MFCreateCollection)        CreateCollection = nullptr;
    HRESULT (WINAPI *CreateDXGISurfaceBuffer)(REFIID, IUnknown *, UINT, BOOL, IMFMediaBuffer **) = nullptr;
    HRESULT (WINAPI *CreateDXGIDeviceManager)(UINT *, IMFDXGIDeviceManager **) = nullptr;

    HRESULT (WINAPI *GetActivationFactory)(HSTRING, REFIID, void **) = nullptr;
    HRESULT (WINAPI *CreateString)(PCNZWCH, UINT32, HSTRING *) = nullptr;
    HRESULT (WINAPI *DeleteString)(HSTRING) = nullptr;
    HRESULT (WINAPI *CreateDispatcherQueueController)(DispatcherQueueOptions, IUnknown **) = nullptr;

    template <typename F>
    static bool Get(HMODULE dll, const char *name, F &fn)
    {
        fn = reinterpret_cast<F>(reinterpret_cast<void *>(GetProcAddress(dll, name)));
        return fn != nullptr;
    }

    bool Load()
    {
        mfplat    = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        combase   = LoadLibraryExW(L"combase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        messaging = LoadLibraryExW(L"CoreMessaging.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return mfplat && combase && messaging
            && Get(mfplat, "MFStartup", Startup)
            && Get(mfplat, "MFShutdown", Shutdown)
            && Get(mfplat, "MFTEnumEx", TEnumEx)
            && Get(mfplat, "MFCreateMediaType", CreateMediaType)
            && Get(mfplat, "MFCreateSample", CreateSample)
            && Get(mfplat, "MFCreateMemoryBuffer", CreateMemoryBuffer)
            && Get(mfplat, "MFCreateCollection", CreateCollection)
            && Get(mfplat, "MFCreateDXGISurfaceBuffer", CreateDXGISurfaceBuffer)
            && Get(mfplat, "MFCreateDXGIDeviceManager", CreateDXGIDeviceManager)
            && Get(combase, "RoGetActivationFactory", GetActivationFactory)
            && Get(combase, "WindowsCreateString", CreateString)
            && Get(combase, "WindowsDeleteString", DeleteString)
            && Get(messaging, "CreateDispatcherQueueController", CreateDispatcherQueueController);
    }

    ~mf_api()
    {
        if (messaging) FreeLibrary(messaging);
        if (combase)   FreeLibrary(combase);
        if (mfplat)    FreeLibrary(mfplat);
    }
};

} // namespace

struct d3d11_dovi
{
    vlc_object_t                     *obj = nullptr;
    d3d11_device_t                   *d3d_dev = nullptr;
    mf_api                           mf;
    const wchar_t                    *profile = nullptr;
    HMONITOR                         monitor = nullptr;

    // The effect lives on its own thread, which dispatches display changes
    // such as brightness to it.
    vlc_thread_t                     thread;
    vlc_sem_t                        ready;
    DWORD                            thread_id = 0;
    bool                             thread_running = false;

    ComPtr<IMFDXGIDeviceManager>     manager;
    ComPtr<IMFTransform>             effect;
    // Drawing state of the effect, kept apart from the one of the player
    ComPtr<ID3D11DeviceContext1>     context1;
    ComPtr<ID3DDeviceContextState>   state;
    ComPtr<IMFSample>                input;
    ComPtr<ID3D11Texture2D>          input_texture;
    ComPtr<ID3D11Texture2D>          output_texture;
    ComPtr<ID3D11ShaderResourceView> output_srv;
    picture_sys_d3d11_t              picsys{};

    UINT                             width = 0, height = 0;
    UINT                             rate_num = 0, rate_den = 0;
    bool                             hdr = false;
    LONGLONG                         next_time = 1; // must stay above zero
    ComPtr<IMFSample>                rpu;       // of the last picture that had one
    ComPtr<IMFCollection>            rpu_units; // contains it
    bool                             warned = false;
};

/* Find the installed effect that handles a profile. */
static HRESULT FindEffect(d3d11_dovi *dv, ComPtr<IMFActivate> &found)
{
    IMFActivate **list = nullptr;
    UINT32 count = 0;
    HRESULT hr = dv->mf.TEnumEx(NIT_MFT_CATEGORY_VIDEO_RENDERER_EFFECT, MFT_ENUM_FLAG_ALL,
                                nullptr, nullptr, &list, &count);
    if (FAILED(hr))
        return hr;

    for (UINT32 i = 0; i < count; i++)
    {
        PROPVARIANT var;
        PropVariantInit(&var);
        if (!found && SUCCEEDED(list[i]->GetItem(NIT_MFT_ENUM_VIDEO_RENDERER_EXTENSION_PROFILE, &var))
            && var.vt == (VT_VECTOR | VT_LPWSTR))
        {
            for (ULONG j = 0; j < var.calpwstr.cElems && !found; j++)
                if (wcscmp(var.calpwstr.pElems[j], dv->profile) == 0)
                    found = list[i];
        }
        PropVariantClear(&var);
        list[i]->Release();
    }
    CoTaskMemFree(list);
    return found ? S_OK : MF_E_NOT_FOUND;
}

/* Tell the effect which display to map to. It assumes a generic one if this
 * fails, which is not fatal. */
static HRESULT SetOutputDisplay(d3d11_dovi *dv, ComPtr<IUnknown> &display)
{
    ComPtr<IUnknown> control, factory;
    HRESULT hr = dv->effect->QueryInterface(NIT_IID_IMFVideoProcessorControl3,
                                            reinterpret_cast<void **>(control.GetAddressOf()));
    if (FAILED(hr))
        return hr;

    static const wchar_t name[] = L"Windows.Graphics.Display.DisplayInformation";
    HSTRING hname;
    hr = dv->mf.CreateString(name, ARRAY_SIZE(name) - 1, &hname);
    if (FAILED(hr))
        return hr;
    hr = dv->mf.GetActivationFactory(hname, NIT_IID_IDisplayInformationStaticsInterop,
                                     reinterpret_cast<void **>(factory.GetAddressOf()));
    dv->mf.DeleteString(hname);
    if (FAILED(hr))
        return hr;

    hr = CallMethod<HMONITOR, const IID *, void **>(factory.Get(),
                        SLOT_IDisplayInformationStaticsInterop_GetForMonitor, dv->monitor,
                        &NIT_IID_IDisplayInformation,
                        reinterpret_cast<void **>(display.GetAddressOf()));
    if (FAILED(hr))
        return hr;
    return CallMethod<IUnknown *>(control.Get(),
                                  SLOT_IMFVideoProcessorControl3_SetOutputDevice, display.Get());
}

static HRESULT SetTypes(d3d11_dovi *dv)
{
    ComPtr<IMFMediaType> in;
    HRESULT hr = dv->mf.CreateMediaType(&in);
    if (FAILED(hr))
        return hr;
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_P010);
    in->SetUINT64(MF_MT_FRAME_SIZE, (UINT64)dv->width << 32 | dv->height);
    in->SetUINT64(MF_MT_FRAME_RATE, (UINT64)dv->rate_num << 32 | dv->rate_den);
    in->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, (UINT64)1 << 32 | 1);
    in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    in->SetString(NIT_MF_MT_VIDEO_RENDERER_EXTENSION_PROFILE, dv->profile);
    // No colorimetry here, see the top of the file.
    hr = dv->effect->SetInputType(0, in.Get(), 0);
    if (FAILED(hr))
        return hr;

    // BT.2020 PQ for an HDR desktop, sRGB otherwise
    const UINT32 transfer = dv->hdr ? 15 /* MFVideoTransFunc_2084 */ : 7 /* MFVideoTransFunc_sRGB */;
    for (DWORD i = 0; ; i++)
    {
        ComPtr<IMFMediaType> out;
        hr = dv->effect->GetOutputAvailableType(0, i, &out);
        if (FAILED(hr))
            return hr;
        GUID subtype;
        UINT32 value = 0;
        if (FAILED(out->GetGUID(MF_MT_SUBTYPE, &subtype)) || subtype.Data1 != 31 /* D3DFMT_A2B10G10R10 */ ||
            FAILED(out->GetUINT32(MF_MT_TRANSFER_FUNCTION, &value)) || value != transfer)
            continue;
        out->SetUINT64(MF_MT_FRAME_SIZE, (UINT64)dv->width << 32 | dv->height);
        out->SetUINT64(MF_MT_FRAME_RATE, (UINT64)dv->rate_num << 32 | dv->rate_den);
        return dv->effect->SetOutputType(0, out.Get(), 0);
    }
}

static HRESULT StartEffect(d3d11_dovi *dv, IMFActivate *activate)
{
    HRESULT hr = activate->ActivateObject(IID_PPV_ARGS(&dv->effect));
    if (FAILED(hr))
        return hr;
    return dv->effect->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                      reinterpret_cast<ULONG_PTR>(dv->manager.Get()));
}

static void *EffectThread(void *data)
{
    vlc_thread_set_name("vlc-dovi");
    d3d11_dovi *dv = static_cast<d3d11_dovi *>(data);

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com = SUCCEEDED(hr);
    ComPtr<IMFActivate> activate;
    ComPtr<IUnknown> queue, display;

    if (com)
        hr = FindEffect(dv, activate);
    if (SUCCEEDED(hr))
        hr = StartEffect(dv, activate.Get());
    if (SUCCEEDED(hr))
    {
        const DispatcherQueueOptions options = { sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
        HRESULT hr2 = dv->mf.CreateDispatcherQueueController(options, &queue);
        if (SUCCEEDED(hr2))
            hr2 = SetOutputDisplay(dv, display);
        if (FAILED(hr2))
            msg_Warn(dv->obj, "Dolby Vision can't adapt to this display (hr=0x%lX)", hr2);

        hr = SetTypes(dv);
    }
    if (SUCCEEDED(hr))
        hr = dv->effect->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    if (SUCCEEDED(hr))
        hr = dv->effect->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // creates the message queue
    dv->thread_id = GetCurrentThreadId();

    if (FAILED(hr))
    {
        msg_Dbg(dv->obj, "no usable Dolby Vision effect for %ls (hr=0x%lX)", dv->profile, hr);
        dv->effect.Reset();
    }
    vlc_sem_post(&dv->ready);

    if (SUCCEEDED(hr))
        while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

    if (dv->effect)
    {
        dv->effect->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        dv->effect->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
        dv->effect.Reset();
        activate->ShutdownObject();
    }
    display.Reset();

    // The queue must finish shutting down before its thread ends.
    ComPtr<IUnknown> action, async;
    if (queue && SUCCEEDED(CallMethod<IUnknown **>(queue.Get(),
                               SLOT_IDispatcherQueueController_ShutdownQueueAsync, action.GetAddressOf()))
        && action && SUCCEEDED(action->QueryInterface(NIT_IID_IAsyncInfo,
                                                      reinterpret_cast<void **>(async.GetAddressOf()))))
    {
        int status = 0; // AsyncStatus::Started
        for (int i = 0; i < 100 && status == 0; i++)
        {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                DispatchMessageW(&msg);
            if (FAILED(CallMethod<int *>(async.Get(), SLOT_IAsyncInfo_get_Status, &status)))
                break;
        }
    }
    async.Reset();
    action.Reset();
    queue.Reset();
    activate.Reset();
    if (com)
        CoUninitialize();
    return nullptr;
}

static HMONITOR GetMonitor(const vlc_window_t *window)
{
    HWND hwnd = nullptr;
    if (window->type == VLC_WINDOW_TYPE_HWND)
        hwnd = static_cast<HWND>(window->handle.hwnd);
    else
    {
        // A composition visual does not tell its window. The user most likely
        // just started the video from it.
        DWORD pid = 0;
        HWND front = GetForegroundWindow();
        if (front && GetWindowThreadProcessId(front, &pid) && pid == GetCurrentProcessId())
            hwnd = front;
    }
    return MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
}

/* Whether the desktop of a monitor is in HDR mode */
static bool IsHdrMonitor(HMONITOR monitor)
{
    ComPtr<IDXGIFactory1> factory;
    // Start from a new factory, an old one may hold outdated display modes.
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
            if (SUCCEEDED(output.As(&output6)) && SUCCEEDED(output6->GetDesc1(&desc)) &&
                desc.Monitor == monitor)
                return desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
        }
    }
    return false;
}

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

static HRESULT CreateTextures(vlc_object_t *obj, d3d11_dovi *dv)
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
    hr = device->CreateTexture2D(&desc, nullptr, &dv->output_texture);
    if (FAILED(hr))
        return hr;

    const d3d_format_t *format = D3D11_RenderFormat(DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_UNKNOWN, false);
    ID3D11Texture2D *textures[DXGI_MAX_SHADER_VIEW] = {};
    for (auto &texture : textures)
        texture = dv->output_texture.Get();
    if (format == nullptr ||
        D3D11_AllocateResourceView(vlc_object_logger(obj), device, format,
                                   textures, 0, dv->output_srv.GetAddressOf()) != VLC_SUCCESS)
        return E_FAIL;
    dv->picsys.texture[0] = dv->output_texture.Get();
    dv->picsys.renderSrc[0] = dv->output_srv.Get();
    return S_OK;
}

d3d11_dovi *D3D11_DoviCreate(vlc_object_t *obj, d3d11_device_t *d3d_dev, const video_format_t *in,
                             const vlc_window_t *window, bool allow_hdr)
{
    if (in->dovi.version_major == 0 || !in->dovi.rpu_present || !in->dovi.bl_present)
        return nullptr;

    const wchar_t *profile;
    switch (in->dovi.profile)
    {
        case 5: profile = L"dvhe.05"; break;
        case 8: profile = L"dvhe.08"; break;
        default:
            msg_Dbg(obj, "Dolby Vision profile %u is not handled by Windows", in->dovi.profile);
            return nullptr;
    }
    if (in->i_chroma != VLC_CODEC_D3D11_OPAQUE_10B)
    {
        msg_Dbg(obj, "Dolby Vision needs 10-bit hardware decoding, got %4.4s",
                reinterpret_cast<const char *>(&in->i_chroma));
        return nullptr;
    }

    d3d11_dovi *dv = new (std::nothrow) d3d11_dovi();
    if (unlikely(dv == nullptr))
        return nullptr;
    dv->obj = obj;
    dv->d3d_dev = d3d_dev;
    dv->profile = profile;
    dv->monitor = GetMonitor(window);
    // Leave out the padding of the decoder. With an offset the user may have
    // cropped the video and can undo that later, so keep everything then.
    const bool padded = in->i_x_offset == 0 && in->i_y_offset == 0;
    dv->width = ((padded ? in->i_visible_width : in->i_width) + 1) & ~1;
    dv->height = ((padded ? in->i_visible_height : in->i_height) + 1) & ~1;
    dv->rate_num = in->i_frame_rate ? in->i_frame_rate : 24;
    dv->rate_den = in->i_frame_rate && in->i_frame_rate_base ? in->i_frame_rate_base : 1;
    dv->hdr = allow_hdr && IsHdrMonitor(dv->monitor);

    if (!dv->mf.Load() || FAILED(dv->mf.Startup(MF_VERSION, MFSTARTUP_LITE)))
    {
        delete dv;
        return nullptr;
    }

    // The effect also uses the device from its own threads.
    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(d3d_dev->d3ddevice->QueryInterface(IID_GRAPHICS_PPV_ARGS(&multithread))))
        multithread->SetMultithreadProtected(TRUE);

    UINT token;
    HRESULT hr = dv->mf.CreateDXGIDeviceManager(&token, &dv->manager);
    if (SUCCEEDED(hr))
        hr = dv->manager->ResetDevice(d3d_dev->d3ddevice, token);
    if (SUCCEEDED(hr))
        hr = CreateTextures(obj, dv);
    if (SUCCEEDED(hr))
        hr = CreateState(dv);

    ComPtr<IMFMediaBuffer> buffer;
    if (SUCCEEDED(hr))
        hr = dv->mf.CreateDXGISurfaceBuffer(IID_ID3D11Texture2D, dv->input_texture.Get(), 0, FALSE, &buffer);
    if (SUCCEEDED(hr))
    {
        ComPtr<IMF2DBuffer> buffer2d;
        DWORD length = 0;
        if (SUCCEEDED(buffer.As(&buffer2d)) && SUCCEEDED(buffer2d->GetContiguousLength(&length)))
            buffer->SetCurrentLength(length);
        hr = dv->mf.CreateSample(&dv->input);
    }
    if (SUCCEEDED(hr))
        hr = dv->input->AddBuffer(buffer.Get());

    if (SUCCEEDED(hr))
    {
        vlc_sem_init(&dv->ready, 0);
        if (vlc_clone(&dv->thread, EffectThread, dv) == 0)
        {
            dv->thread_running = true;
            vlc_sem_wait(&dv->ready);
        }
    }

    if (dv->effect == nullptr)
    {
        if (FAILED(hr))
            msg_Err(obj, "failed to set up Dolby Vision (hr=0x%lX)", hr);
        D3D11_DoviDestroy(dv);
        return nullptr;
    }
    msg_Info(obj, "Using the Dolby Vision effect installed in Windows, profile %u, %s output",
             in->dovi.profile, dv->hdr ? "HDR" : "SDR");
    return dv;
}

void D3D11_DoviDestroy(d3d11_dovi *dv)
{
    if (dv->thread_running)
    {
        PostThreadMessageW(dv->thread_id, WM_QUIT, 0, 0);
        vlc_join(dv->thread, nullptr);
    }
    dv->rpu_units.Reset();
    dv->rpu.Reset();
    dv->input.Reset();
    dv->manager.Reset();
    dv->mf.Shutdown();
    delete dv;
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

/* Wrap an RPU as the decoders of Windows do. */
static HRESULT WrapRpu(d3d11_dovi *dv, const vlc_dovi_rpu_t *rpu)
{
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = dv->mf.CreateMemoryBuffer(rpu->size + 2, &buffer);
    if (FAILED(hr))
        return hr;
    BYTE *dst;
    hr = buffer->Lock(&dst, nullptr, nullptr);
    if (FAILED(hr))
        return hr;

    DWORD length = 0;
    dst[length++] = 62 << 1; // HEVC NAL unit header: type 62, layer 0
    dst[length++] = 1;       // temporal ID 0
    unsigned zeros = 0;
    for (size_t i = 0; i < rpu->size; i++)
    {
        const uint8_t byte = rpu->data[i];
        if (zeros >= 2 && byte == 3)
        {
            zeros = 0; // emulation prevention
            continue;
        }
        zeros = byte ? 0 : zeros + 1;
        dst[length++] = byte;
    }
    buffer->Unlock();
    buffer->SetCurrentLength(length);

    ComPtr<IMFSample> unit;
    hr = dv->mf.CreateSample(&unit);
    if (SUCCEEDED(hr))
        hr = unit->AddBuffer(buffer.Get());
    if (SUCCEEDED(hr))
        hr = unit->SetUINT32(NIT_MFSampleExtension_ForwardedDecodeUnitType, NIT_MF_DECODE_UNIT_NAL);
    ComPtr<IMFCollection> units;
    if (SUCCEEDED(hr))
        hr = dv->mf.CreateCollection(&units);
    if (SUCCEEDED(hr))
        hr = units->AddElement(unit.Get());
    if (SUCCEEDED(hr))
    {
        dv->rpu = unit;
        dv->rpu_units = units;
    }
    return hr;
}

static HRESULT Process(d3d11_dovi *dv, picture_t *picture)
{
    HRESULT hr;
    struct vlc_ancillary *ancillary = picture_GetAncillary(picture, VLC_ANCILLARY_ID_DOVI_RPU);
    if (ancillary != nullptr)
    {
        auto rpu = static_cast<const vlc_dovi_rpu_t *>(vlc_ancillary_GetData(ancillary));
        hr = WrapRpu(dv, rpu);
        if (FAILED(hr))
            return hr;
    }
    if (dv->rpu_units == nullptr)
        return MF_E_NOT_FOUND; // the effect would output black

    // Decoder surfaces are padded and may not be readable by shaders.
    picture_sys_d3d11_t *src = ActiveD3D11PictureSys(picture);
    D3D11_TEXTURE2D_DESC desc;
    src->texture[KNOWN_DXGI_INDEX]->GetDesc(&desc);
    const D3D11_BOX box = { 0, 0, 0, __MIN(dv->width, desc.Width), __MIN(dv->height, desc.Height), 1 };
    ID3D11DeviceContext *context = dv->d3d_dev->d3dcontext;
    context->CopySubresourceRegion(dv->input_texture.Get(), 0, 0, 0, 0,
                                   src->resource[KNOWN_DXGI_INDEX], src->slice_index, &box);

    // The effect pairs RPUs with pictures by time. The clock of the player can
    // jump or be negative, so use one that only counts pictures.
    const LONGLONG duration = 10000000LL * dv->rate_den / dv->rate_num;
    dv->input->SetSampleTime(dv->next_time);
    dv->input->SetSampleDuration(duration);
    dv->rpu->SetSampleTime(dv->next_time);
    dv->next_time += __MAX(duration, 1);
    dv->input->SetUnknown(NIT_MFSampleExtension_ForwardedDecodeUnits, dv->rpu_units.Get());

    MFT_OUTPUT_DATA_BUFFER out{};
    DWORD status = 0;
    ComPtr<ID3DDeviceContextState> player_state;
    dv->context1->SwapDeviceContextState(dv->state.Get(), &player_state);
    hr = dv->effect->ProcessInput(0, dv->input.Get(), 0);
    if (SUCCEEDED(hr))
        hr = dv->effect->ProcessOutput(0, 1, &out, &status);
    dv->context1->SwapDeviceContextState(player_state.Get(), nullptr);
    ComPtr<IMFSample> sample;
    sample.Attach(out.pSample);
    if (out.pEvents)
        out.pEvents->Release();
    if (FAILED(hr))
        return hr;
    if (sample == nullptr)
        return E_UNEXPECTED;

    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFDXGIBuffer> dxgi;
    ComPtr<ID3D11Texture2D> texture;
    UINT index = 0;
    hr = sample->GetBufferByIndex(0, &buffer);
    if (SUCCEEDED(hr))
        hr = buffer.As(&dxgi);
    if (SUCCEEDED(hr))
        hr = dxgi->GetResource(IID_GRAPHICS_PPV_ARGS(texture.GetAddressOf()));
    if (SUCCEEDED(hr))
        hr = dxgi->GetSubresourceIndex(&index);
    if (SUCCEEDED(hr))
        context->CopySubresourceRegion(dv->output_texture.Get(), 0, 0, 0, 0, texture.Get(), index, nullptr);
    return hr;
}

HRESULT D3D11_DoviProcess(vlc_object_t *obj, d3d11_dovi *dv, picture_t *picture)
{
    HRESULT hr = Process(dv, picture);
    if (FAILED(hr) && !dv->warned)
    {
        msg_Err(obj, "Dolby Vision processing failed (hr=0x%lX)", hr);
        dv->warned = true;
    }
    return hr;
}

picture_sys_d3d11_t *D3D11_DoviGetOutput(d3d11_dovi *dv)
{
    return &dv->picsys;
}

#endif // WINAPI_PARTITION_DESKTOP
