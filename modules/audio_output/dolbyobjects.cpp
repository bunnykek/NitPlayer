// SPDX-License-Identifier: LGPL-2.1-or-later
/*****************************************************************************
 * dolbyobjects.cpp : Dolby Atmos objects output for Windows
 *****************************************************************************
 * Copyright © 2027 NitPlayer authors
 *****************************************************************************/

/* Plays the objects of a Dolby Digital Plus Atmos stream on any device where
 * the spatial sound format of Windows is Dolby Atmos: built-in speakers,
 * headphones or a home theater.
 *
 * Nothing of Dolby is used directly. The Dolby Digital Plus decoder of Windows
 * (a Media Foundation transform) gives up to 16 mono objects, each with
 * metadata (position, size...) that only the renderer understands. They go
 * as they are to the spatial audio API of Windows, which renders them for the
 * device. Every step fails if Windows lacks the decoder or if the spatial
 * sound is off, and the caller then decodes the audio normally.
 *
 *  - Play() decodes, from the thread of the output, into a queue.
 *  - RenderThread() gives one period (10 ms) of the queue to Windows each time
 *    it is asked for. */

#include <winapifamily.h>
#undef WINAPI_FAMILY
#define WINAPI_FAMILY WINAPI_FAMILY_DESKTOP_APP

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <deque>
#include <memory>
#include <new>
#include <vector>

#include <vlc_common.h>
#include <vlc_aout.h>
#include <vlc_plugin.h>
#include <vlc_threads.h>

#include <initguid.h>
#include <windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <avrt.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <spatialaudioclient.h>
#include <wrl/client.h>

#include "mmdevice.h"

using Microsoft::WRL::ComPtr;

/*****************************************************************************
 * Interfaces of spatialaudiometadata.h and mfspatialaudio.h, which mingw-w64
 * lacks. The unused methods only keep the layout.
 *****************************************************************************/
#define COM_METHOD virtual HRESULT STDMETHODCALLTYPE

struct ISpatialAudioMetadataItems : IUnknown
{
    COM_METHOD GetFrameCount(UINT16 *) = 0;
    COM_METHOD GetItemCount(UINT16 *) = 0;
    COM_METHOD GetMaxItemCount(UINT16 *) = 0;
    COM_METHOD GetMaxValueBufferLength(UINT32 *) = 0;
    COM_METHOD GetInfo(void *) = 0;
};

struct ISpatialAudioMetadataCopier : IUnknown
{
    COM_METHOD Open(ISpatialAudioMetadataItems *) = 0;
    COM_METHOD CopyMetadataForFrames(UINT16 frames, int mode,
                                     ISpatialAudioMetadataItems *dst,
                                     UINT16 *copied) = 0;
    COM_METHOD Close() = 0;
};

struct ISpatialAudioMetadataClient : IUnknown
{
    COM_METHOD ActivateSpatialAudioMetadataItems(UINT16 max_items, UINT16 frames,
                                                 IUnknown **buffer,
                                                 ISpatialAudioMetadataItems **) = 0;
    COM_METHOD GetSpatialAudioMetadataItemsBufferLength(UINT16, UINT32 *) = 0;
    COM_METHOD ActivateSpatialAudioMetadataWriter(int, void **) = 0;
    COM_METHOD ActivateSpatialAudioMetadataCopier(ISpatialAudioMetadataCopier **) = 0;
    COM_METHOD ActivateSpatialAudioMetadataReader(void **) = 0;
};

struct ISpatialAudioObjectForMetadataItems : ISpatialAudioObjectBase
{
    COM_METHOD GetSpatialAudioMetadataItems(ISpatialAudioMetadataItems **) = 0;
};

struct ISpatialAudioObjectRenderStreamForMetadata : ISpatialAudioObjectRenderStreamBase
{
    COM_METHOD ActivateSpatialAudioObjectForMetadataCommands(AudioObjectType, void **) = 0;
    COM_METHOD ActivateSpatialAudioObjectForMetadataItems(AudioObjectType,
                                    ISpatialAudioObjectForMetadataItems **) = 0;
};

struct MetadataStreamParams /* SpatialAudioObjectRenderStreamForMetadataActivationParams */
{
    const WAVEFORMATEX *ObjectFormat;
    AudioObjectType StaticObjectTypeMask;
    UINT32 MinDynamicObjectCount;
    UINT32 MaxDynamicObjectCount;
    AUDIO_STREAM_CATEGORY Category;
    HANDLE EventHandle;
    GUID MetadataFormatId;
    UINT16 MaxMetadataItemCount;
    const PROPVARIANT *MetadataActivationParams;
    ISpatialAudioObjectRenderStreamNotify *NotifyObject;
};

struct IMFSpatialAudioObjectBuffer : IMFMediaBuffer
{
    COM_METHOD SetID(UINT32) = 0;
    COM_METHOD GetID(UINT32 *) = 0;
    COM_METHOD SetType(AudioObjectType) = 0;
    COM_METHOD GetType(AudioObjectType *) = 0;
    COM_METHOD GetMetadataItems(ISpatialAudioMetadataItems **) = 0;
};

struct IMFSpatialAudioSample : IMFSample
{
    COM_METHOD GetObjectCount(DWORD *) = 0;
    COM_METHOD AddSpatialAudioObject(IMFSpatialAudioObjectBuffer *) = 0;
    COM_METHOD GetSpatialAudioObjectByIndex(DWORD, IMFSpatialAudioObjectBuffer **) = 0;
};

namespace {

const GUID IID_MetadataClient =
    { 0x777d4a3b, 0xf6ff, 0x4a26, { 0x85, 0xdc, 0x68, 0xd7, 0xcd, 0xed, 0xa1, 0xd4 } };
const GUID IID_MetadataStream =
    { 0xbbc9c907, 0x48d5, 0x4a2e, { 0xa0, 0xc7, 0xf7, 0xf0, 0xd6, 0x7c, 0x1f, 0xb1 } };
const GUID IID_ObjectBuffer =
    { 0xd396ec8c, 0x605e, 0x4249, { 0x97, 0x8d, 0x72, 0xad, 0x1c, 0x31, 0x28, 0x72 } };
const GUID IID_SpatialSample =
    { 0xabf28a9b, 0x3393, 0x4290, { 0xba, 0x79, 0x5f, 0xfc, 0x46, 0xd9, 0x86, 0xb2 } };
/* The metadata format of Dolby: only available where Windows uses Dolby Atmos */
const GUID DolbyMetadataFormat =
    { 0x7a19a1f4, 0x1f20, 0x4255, { 0x8d, 0x3e, 0xda, 0x67, 0xc5, 0x8d, 0x1a, 0x9b } };
/* MFT_AUDIO_DECODER_SPATIAL_METADATA_CLIENT */
const GUID AttrMetadataClient =
    { 0x05987df4, 0x1270, 0x4999, { 0x92, 0x5f, 0x8e, 0x93, 0x9a, 0x7c, 0x0a, 0xf7 } };
/* CODECAPI_AVDecDDOperationalMode */
const GUID AttrOperationalMode =
    { 0xd6d6c6d1, 0x064e, 0x4fdd, { 0xa4, 0x0e, 0x3e, 0xcb, 0xfc, 0xb7, 0xeb, 0xd0 } };
constexpr UINT32 OperationalModeLine = 1;
/* MFAudioFormat_Float_SpatialObjects */
const GUID FormatFloatObjects =
    { 0xfa39cd94, 0xbc64, 0x4ab1, { 0x9b, 0x71, 0xdc, 0xd0, 0x9d, 0x5a, 0x7e, 0x7a } };
/* MFAudioFormat_Dolby_DDPlus */
const GUID FormatDDPlus =
    { 0xa7fb87af, 0x2d02, 0x42fb, { 0xa4, 0xd4, 0x05, 0xcd, 0x93, 0x84, 0x3b, 0xdd } };

constexpr unsigned RATE = 48000;            /* the only one with Atmos */
constexpr unsigned PERIOD = 480;            /* 10 ms, for the decoder and Windows */
constexpr unsigned MAX_OBJECTS = 16;        /* low frequencies + 15 dynamic */
constexpr UINT16 MAX_METADATA_ITEMS = 19;   /* needed by the decoder */
constexpr size_t QUEUE_TARGET = 20;         /* periods */

/* The decoder dates its output 1227 samples (25.6 ms) after the audio that it
 * really contains. It was measured against another decoder, and it is the same
 * from the start of a stream and after a flush. */
constexpr int64_t DECODER_DELAY = 1227;

/* Time between the call that gives a period to Windows and its playback.
 * Measured: on average, objects are then as late as the normal output. */
constexpr vlc_tick_t OUTPUT_LATENCY = VLC_TICK_FROM_MS(20);

/* Dolby renders objects much louder for headphones than for speakers: without
 * this, the limiter of Windows compresses the loud scenes at full volume. */
constexpr float HEADPHONES_VOLUME = 0.5f;

/*****************************************************************************
 * Output sample of the decoder
 *****************************************************************************/
class ObjectBuffer final : public IMFSpatialAudioObjectBuffer
{
public:
    float samples[PERIOD];
    DWORD length = 0;
    UINT32 id = 0;
    AudioObjectType type = AudioObjectType_None;
    ComPtr<ISpatialAudioMetadataItems> items;

    STDMETHODIMP QueryInterface(REFIID riid, void **out) override
    {
        if (riid == IID_IUnknown || riid == IID_IMFMediaBuffer || riid == IID_ObjectBuffer)
        {
            *out = static_cast<IMFSpatialAudioObjectBuffer *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    STDMETHODIMP_(ULONG) Release() override
    {
        ULONG count = --refs;
        if (count == 0)
            delete this;
        return count;
    }

    STDMETHODIMP Lock(BYTE **data, DWORD *max, DWORD *current) override
    {
        *data = reinterpret_cast<BYTE *>(samples);
        if (max)
            *max = sizeof (samples);
        if (current)
            *current = length;
        return S_OK;
    }
    STDMETHODIMP Unlock() override { return S_OK; }
    STDMETHODIMP GetCurrentLength(DWORD *current) override { *current = length; return S_OK; }
    STDMETHODIMP SetCurrentLength(DWORD current) override
    {
        if (current > sizeof (samples))
            return E_INVALIDARG;
        length = current;
        return S_OK;
    }
    STDMETHODIMP GetMaxLength(DWORD *max) override { *max = sizeof (samples); return S_OK; }

    STDMETHODIMP SetID(UINT32 value) override { id = value; return S_OK; }
    STDMETHODIMP GetID(UINT32 *value) override { *value = id; return S_OK; }
    STDMETHODIMP SetType(AudioObjectType value) override { type = value; return S_OK; }
    STDMETHODIMP GetType(AudioObjectType *value) override { *value = type; return S_OK; }
    STDMETHODIMP GetMetadataItems(ISpatialAudioMetadataItems **out) override
    {
        return items.CopyTo(out);
    }

private:
    std::atomic<ULONG> refs { 1 };
};

/* An usual sample, except for its buffers */
class SpatialSample final : public IMFSpatialAudioSample
{
public:
    std::vector<ComPtr<ObjectBuffer>> objects;

    HRESULT Init(ISpatialAudioMetadataClient *client)
    {
        HRESULT hr = MFCreateSample(&sample);
        for (unsigned i = 0; i < MAX_OBJECTS && SUCCEEDED(hr); i++)
        {
            ComPtr<ObjectBuffer> object;
            object.Attach(new ObjectBuffer);
            hr = client->ActivateSpatialAudioMetadataItems(MAX_METADATA_ITEMS, PERIOD,
                                                           nullptr, &object->items);
            objects.push_back(object);
        }
        return hr;
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **out) override
    {
        if (riid == IID_IUnknown || riid == IID_IMFAttributes || riid == IID_IMFSample
         || riid == IID_SpatialSample)
        {
            *out = static_cast<IMFSpatialAudioSample *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    STDMETHODIMP_(ULONG) Release() override
    {
        ULONG count = --refs;
        if (count == 0)
            delete this;
        return count;
    }

    /* IMFSpatialAudioSample */
    STDMETHODIMP GetObjectCount(DWORD *count) override
    {
        *count = objects.size();
        return S_OK;
    }
    STDMETHODIMP AddSpatialAudioObject(IMFSpatialAudioObjectBuffer *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetSpatialAudioObjectByIndex(DWORD index,
                                              IMFSpatialAudioObjectBuffer **out) override
    {
        if (index >= objects.size())
            return E_INVALIDARG;
        *out = objects[index].Get();
        (*out)->AddRef();
        return S_OK;
    }

    /* IMFSample */
    STDMETHODIMP GetBufferCount(DWORD *count) override { return GetObjectCount(count); }
    STDMETHODIMP GetBufferByIndex(DWORD index, IMFMediaBuffer **out) override
    {
        if (index >= objects.size())
            return E_INVALIDARG;
        *out = objects[index].Get();
        (*out)->AddRef();
        return S_OK;
    }
    STDMETHODIMP GetTotalLength(DWORD *total) override
    {
        *total = 0;
        for (auto &object : objects)
            *total += object->length;
        return S_OK;
    }
    STDMETHODIMP AddBuffer(IMFMediaBuffer *) override { return E_NOTIMPL; }
    STDMETHODIMP ConvertToContiguousBuffer(IMFMediaBuffer **) override { return E_NOTIMPL; }
    STDMETHODIMP RemoveBufferByIndex(DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP RemoveAllBuffers() override { return E_NOTIMPL; }
    STDMETHODIMP CopyToBuffer(IMFMediaBuffer *) override { return E_NOTIMPL; }

#define FORWARD(name, params, args) \
    STDMETHODIMP name params override { return sample->name args; }
    FORWARD(GetSampleFlags, (DWORD *v), (v))
    FORWARD(SetSampleFlags, (DWORD v), (v))
    FORWARD(GetSampleTime, (LONGLONG *v), (v))
    FORWARD(SetSampleTime, (LONGLONG v), (v))
    FORWARD(GetSampleDuration, (LONGLONG *v), (v))
    FORWARD(SetSampleDuration, (LONGLONG v), (v))

    /* IMFAttributes */
    FORWARD(GetItem, (REFGUID k, PROPVARIANT *v), (k, v))
    FORWARD(GetItemType, (REFGUID k, MF_ATTRIBUTE_TYPE *v), (k, v))
    FORWARD(CompareItem, (REFGUID k, REFPROPVARIANT v, WINBOOL *r), (k, v, r))
    FORWARD(Compare, (IMFAttributes *o, MF_ATTRIBUTES_MATCH_TYPE t, WINBOOL *r), (o, t, r))
    FORWARD(GetUINT32, (REFGUID k, UINT32 *v), (k, v))
    FORWARD(GetUINT64, (REFGUID k, UINT64 *v), (k, v))
    FORWARD(GetDouble, (REFGUID k, double *v), (k, v))
    FORWARD(GetGUID, (REFGUID k, GUID *v), (k, v))
    FORWARD(GetStringLength, (REFGUID k, UINT32 *v), (k, v))
    FORWARD(GetString, (REFGUID k, LPWSTR v, UINT32 n, UINT32 *l), (k, v, n, l))
    FORWARD(GetAllocatedString, (REFGUID k, LPWSTR *v, UINT32 *l), (k, v, l))
    FORWARD(GetBlobSize, (REFGUID k, UINT32 *v), (k, v))
    FORWARD(GetBlob, (REFGUID k, UINT8 *v, UINT32 n, UINT32 *l), (k, v, n, l))
    FORWARD(GetAllocatedBlob, (REFGUID k, UINT8 **v, UINT32 *l), (k, v, l))
    FORWARD(GetUnknown, (REFGUID k, REFIID i, void **v), (k, i, v))
    FORWARD(SetItem, (REFGUID k, REFPROPVARIANT v), (k, v))
    FORWARD(DeleteItem, (REFGUID k), (k))
    FORWARD(DeleteAllItems, (), ())
    FORWARD(SetUINT32, (REFGUID k, UINT32 v), (k, v))
    FORWARD(SetUINT64, (REFGUID k, UINT64 v), (k, v))
    FORWARD(SetDouble, (REFGUID k, double v), (k, v))
    FORWARD(SetGUID, (REFGUID k, REFGUID v), (k, v))
    FORWARD(SetString, (REFGUID k, LPCWSTR v), (k, v))
    FORWARD(SetBlob, (REFGUID k, const UINT8 *v, UINT32 n), (k, v, n))
    FORWARD(SetUnknown, (REFGUID k, IUnknown *v), (k, v))
    FORWARD(LockStore, (), ())
    FORWARD(UnlockStore, (), ())
    FORWARD(GetCount, (UINT32 *v), (v))
    FORWARD(GetItemByIndex, (UINT32 i, GUID *k, PROPVARIANT *v), (i, k, v))
    FORWARD(CopyAllItems, (IMFAttributes *v), (v))
#undef FORWARD

private:
    std::atomic<ULONG> refs { 1 };
    ComPtr<IMFSample> sample;
};

/*****************************************************************************
 * Stream
 *****************************************************************************/
struct MediaFoundation
{
    HRESULT status = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    ~MediaFoundation() { if (SUCCEEDED(status)) MFShutdown(); }
};

struct Period
{
    ComPtr<SpatialSample> sample; /* silence if not set */
    int64_t position = 0;         /* of the audio, in samples since first_pts */
};

struct TimingPoint
{
    vlc_tick_t date; /* when the period was asked for */
    int64_t position;
};

enum class State { Init, Started, Error };

struct Stream
{
    /* First, so that it is destroyed last */
    MediaFoundation mf;

    /* Only for the callbacks, which the caller serializes */
    ComPtr<ISpatialAudioMetadataClient> metadata;
    ComPtr<IMFTransform> decoder;
    State state = State::Init;
    vlc_tick_t first_pts = VLC_TICK_INVALID;
    int64_t decoded = 0; /* samples given to the decoder */
    int64_t silence = 0; /* samples of silence between them */
    unsigned timing_points = 0;

    /* Shared with the render thread */
    vlc_mutex_t lock;
    bool running = false;
    bool quit = false;
    HRESULT error = S_OK;
    ComPtr<ISpatialAudioObjectRenderStreamForMetadata> render;
    std::deque<Period> queue;
    std::deque<TimingPoint> timing;
    unsigned underruns = 0;

    /* Only for the render thread, or with the lock while not running */
    ComPtr<ISpatialAudioMetadataCopier> copier;
    ComPtr<ISimpleAudioVolume> volume; /* set by the output */
    ComPtr<IAudioStreamVolume> stream_volume; /* applied to this stream */
    UINT32 channels = 0;
    float headroom = 1.f;
    ComPtr<ISpatialAudioObjectForMetadataItems> objects[MAX_OBJECTS];
    AudioObjectType types[MAX_OBJECTS] = {};
    Period last;
    bool starved = false; /* the queue was empty while playing */
    float last_gain = 0.f;
    float master = -1.f;
    unsigned volume_countdown = 0;

    HANDLE event = nullptr;
    HANDLE ready = nullptr; /* not owned */
    vlc_thread_t thread;
    bool has_thread = false;

    Stream() { vlc_mutex_init(&lock); }
    ~Stream()
    {
        if (has_thread)
        {
            vlc_mutex_lock(&lock);
            quit = true;
            vlc_mutex_unlock(&lock);
            SetEvent(event);
            vlc_join(thread, nullptr);
        }
        if (render && state == State::Started)
            render->Stop();
        for (auto &object : objects)
            object.Reset();
        render.Reset();
        if (event != nullptr)
            CloseHandle(event);
    }
};

struct MutexLocker
{
    vlc_mutex_t *mutex;
    explicit MutexLocker(vlc_mutex_t *m) : mutex(m) { vlc_mutex_lock(m); }
    ~MutexLocker() { vlc_mutex_unlock(mutex); }
};

Stream *GetStream(aout_stream_t *s)
{
    return static_cast<Stream *>(s->sys);
}

/*****************************************************************************
 * Rendering
 *****************************************************************************/
HRESULT RenderObjects(Stream &st, const Period &period, float gain, UINT32 frames)
{
    const float step = (gain - st.last_gain) / PERIOD;

    for (size_t i = 0; i < period.sample->objects.size(); i++)
    {
        ObjectBuffer *src = period.sample->objects[i].Get();
        auto &object = st.objects[i];
        const unsigned count = src->length / sizeof (float);

        /* An object that gets no audio in a period ends for good */
        if (object && (count == 0 || src->type != st.types[i]))
            object.Reset();
        if (count == 0)
            continue;

        BYTE *data;
        UINT32 size;
        HRESULT hr = object ? object->GetBuffer(&data, &size) : E_FAIL;
        if (FAILED(hr))
        {
            object.Reset();
            hr = st.render->ActivateSpatialAudioObjectForMetadataItems(src->type, &object);
            if (SUCCEEDED(hr))
                hr = object->GetBuffer(&data, &size);
            if (FAILED(hr))
                return hr;
            st.types[i] = src->type;
        }

        float *dst = reinterpret_cast<float *>(data);
        const unsigned total = size / sizeof (float);
        float volume = st.last_gain;
        for (unsigned n = 0; n < total; n++, volume += step)
            dst[n] = n < count ? src->samples[n] * volume : 0.f;

        ComPtr<ISpatialAudioMetadataItems> items;
        UINT16 copied;
        hr = object->GetSpatialAudioMetadataItems(&items);
        if (SUCCEEDED(hr))
            hr = st.copier->Open(src->items.Get());
        if (SUCCEEDED(hr))
        {
            hr = st.copier->CopyMetadataForFrames(frames, 0 /* overwrite */, items.Get(),
                                                  &copied);
            st.copier->Close();
        }
        if (FAILED(hr))
            return hr;
    }
    st.last_gain = gain;
    return S_OK;
}

/* The session of this stream is not the one that the output controls. The
 * samples can't be scaled instead: Dolby levels the loudness of the objects, and
 * would undo it in part. */
void UpdateVolume(Stream &st)
{
    float level = 1.f;
    BOOL mute = FALSE;

    if (!st.stream_volume)
        return;
    if (st.volume && (FAILED(st.volume->GetMasterVolume(&level))
                   || FAILED(st.volume->GetMute(&mute))))
        return;
    level = mute ? 0.f : level * st.headroom;
    if (level == st.master)
        return;

    const std::vector<float> levels(st.channels, level);
    if (SUCCEEDED(st.stream_volume->SetAllVolumes(st.channels, levels.data())))
        st.master = level;
}

HRESULT RenderPeriod(Stream &st)
{
    const vlc_tick_t now = vlc_tick_now();
    UINT32 available, frames;

    HRESULT hr = st.render->BeginUpdatingAudioObjects(&available, &frames);
    if (FAILED(hr))
        return hr;
    if (frames != PERIOD)
    {
        st.render->EndUpdatingAudioObjects();
        return E_UNEXPECTED;
    }

    if (st.volume_countdown-- == 0)
    {
        UpdateVolume(st);
        st.volume_countdown = 2;
    }

    float gain = 0.f;
    if (!st.queue.empty())
    {
        Period period = std::move(st.queue.front());
        st.queue.pop_front();
        if (st.starved) /* and not at the end of the stream */
            st.underruns++;
        st.starved = false;

        st.timing.push_back({ now, period.position });
        if (st.timing.size() > 16)
            st.timing.pop_front();

        if (period.sample)
        {
            gain = 1.f;
            if (!st.last.sample)
                st.last_gain = gain;
            st.last = std::move(period);
        }
    }
    else if (st.last.sample && !st.timing.empty())
    {
        st.starved = true;
        st.timing.clear();
    }

    /* Fade out the previous period, and keep its objects, if there is nothing
     * to play */
    if (st.last.sample)
        hr = RenderObjects(st, st.last, gain, frames);

    HRESULT end = st.render->EndUpdatingAudioObjects();
    return FAILED(hr) ? hr : end;
}

void *RenderThread(void *data)
{
    Stream &st = *static_cast<Stream *>(data);

    vlc_thread_set_name("vlc-objects");
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD index = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);

    for (;;)
    {
        WaitForSingleObject(st.event, INFINITE);

        MutexLocker locker(&st.lock);
        if (st.quit)
            break;
        if (!st.running || FAILED(st.error))
            continue;

        HRESULT hr = RenderPeriod(st);
        if (FAILED(hr))
            st.error = hr; /* Play() will return it */
        if (FAILED(hr) || st.queue.size() < QUEUE_TARGET)
            SetEvent(st.ready);
    }

    if (task != nullptr)
        AvRevertMmThreadCharacteristics(task);
    CoUninitialize();
    return nullptr;
}

/*****************************************************************************
 * Timing
 *****************************************************************************/
void TimingReport(aout_stream_t *s)
{
    Stream &st = *GetStream(s);
    vlc_tick_t next = VLC_TICK_FROM_MS(10);

    vlc_mutex_lock(&st.lock);
    /* The thread can only wake up late: the earliest date is the right one. */
    vlc_tick_t origin = INT64_MAX;
    int64_t position = 0;
    for (const TimingPoint &point : st.timing)
    {
        origin = std::min(origin, point.date - vlc_tick_from_samples(point.position, RATE));
        position = point.position;
    }
    const size_t count = st.timing.size();
    vlc_mutex_unlock(&st.lock);

    if (count >= 2 && st.first_pts != VLC_TICK_INVALID)
    {
        const vlc_tick_t length = vlc_tick_from_samples(position, RATE);
        aout_stream_TimingReport(s, origin + length + OUTPUT_LATENCY,
                                 st.first_pts + length);
        next = VLC_TICK_FROM_MS(1000);
    }
    aout_stream_TriggerTimer(s, TimingReport, vlc_tick_now() + next);
}

HRESULT StartNow(aout_stream_t *s)
{
    Stream &st = *GetStream(s);

    vlc_mutex_lock(&st.lock);
    st.timing.clear();
    HRESULT hr = st.render->Start();
    st.running = SUCCEEDED(hr);
    vlc_mutex_unlock(&st.lock);

    if (FAILED(hr))
    {
        msg_Err(s, "cannot start the object stream (error 0x%lX)", hr);
        st.state = State::Error;
        return hr;
    }
    st.state = State::Started;
    TimingReport(s);
    return S_OK;
}

void StartDeferredCallback(aout_stream_t *s)
{
    StartNow(s);
}

HRESULT StartDeferred(aout_stream_t *s, vlc_tick_t date)
{
    Stream &st = *GetStream(s);
    const vlc_tick_t written = vlc_tick_from_samples(st.decoded + st.silence, RATE);
    const vlc_tick_t start_date = date - written - OUTPUT_LATENCY;
    const vlc_tick_t delay = start_date - vlc_tick_now();

    if (delay > 0)
    {
        aout_stream_TriggerTimer(s, StartDeferredCallback, start_date);
        msg_Dbg(s, "deferring start (%" PRId64 " us)", delay);
        return S_OK;
    }
    aout_stream_DisarmTimer(s);
    return StartNow(s);
}

/*****************************************************************************
 * Decoding
 *****************************************************************************/

HRESULT SetDecoderOutput(IMFTransform *decoder)
{
    for (DWORD i = 0;; i++)
    {
        ComPtr<IMFMediaType> type;
        GUID subtype;
        HRESULT hr = decoder->GetOutputAvailableType(0, i, &type);
        if (FAILED(hr))
            return hr;
        if (SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == FormatFloatObjects)
            return decoder->SetOutputType(0, type.Get(), 0);
    }
}

HRESULT Decode(aout_stream_t *s, const block_t *block)
{
    Stream &st = *GetStream(s);

    ComPtr<IMFSample> input;
    ComPtr<IMFMediaBuffer> buffer;
    BYTE *data;
    HRESULT hr = MFCreateSample(&input);
    if (SUCCEEDED(hr))
        hr = MFCreateMemoryBuffer(block->i_buffer, &buffer);
    if (SUCCEEDED(hr))
        hr = buffer->Lock(&data, nullptr, nullptr);
    if (FAILED(hr))
        return hr;
    memcpy(data, block->p_buffer, block->i_buffer);
    buffer->Unlock();
    buffer->SetCurrentLength(block->i_buffer);
    input->AddBuffer(buffer.Get());
    input->SetSampleTime(st.decoded * 10000000 / RATE);
    input->SetSampleDuration(INT64_C(10000000) * block->i_nb_samples / RATE);

    hr = st.decoder->ProcessInput(0, input.Get(), 0);
    st.decoded += block->i_nb_samples;
    if (FAILED(hr))
    {
        /* A broken frame is not a reason to stop */
        msg_Warn(s, "cannot decode a frame (error 0x%lX)", hr);
        return S_OK;
    }

    for (;;)
    {
        Period period;
        period.sample.Attach(new SpatialSample);
        hr = period.sample->Init(st.metadata.Get());
        if (FAILED(hr))
            return hr;

        MFT_OUTPUT_DATA_BUFFER output = {};
        DWORD status;
        output.pSample = period.sample.Get();
        hr = st.decoder->ProcessOutput(0, 1, &output, &status);
        if (output.pEvents != nullptr)
            output.pEvents->Release();
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
            return S_OK;
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
        {
            hr = SetDecoderOutput(st.decoder.Get());
            if (FAILED(hr))
                return hr;
            continue;
        }
        if (FAILED(hr))
        {
            msg_Warn(s, "cannot get decoded objects (error 0x%lX)", hr);
            return S_OK;
        }

        LONGLONG time;
        if (FAILED(period.sample->GetSampleTime(&time)))
            return E_UNEXPECTED;
        period.position = (time * RATE + 5000000) / 10000000 - DECODER_DELAY + st.silence;

        MutexLocker locker(&st.lock);
        st.queue.push_back(std::move(period));
    }
}

HRESULT Play(aout_stream_t *s, block_t *block, vlc_tick_t date)
{
    Stream &st = *GetStream(s);
    HRESULT hr;
    bool full;

    vlc_mutex_lock(&st.lock);
    hr = st.error;
    full = st.queue.size() >= QUEUE_TARGET;
    vlc_mutex_unlock(&st.lock);

    if (FAILED(hr))
        msg_Warn(s, "the object stream stopped (error 0x%lX)", hr);
    else if (st.state == State::Error)
        hr = E_FAIL;
    /* The blocks that are given again have no date */
    else if (st.state == State::Init && date != VLC_TICK_INVALID)
        hr = StartDeferred(s, date);

    if (SUCCEEDED(hr))
    {
        if (full)
            return S_FALSE; /* keep the block until "ready" is set */

        if (st.first_pts == VLC_TICK_INVALID)
            st.first_pts = block->i_pts;

        try
        {
            if (block->i_buffer >= 2 && block->p_buffer[0] == 0x0b && block->p_buffer[1] == 0x77)
                hr = Decode(s, block);
            else /* silence, from the core */
            {
                MutexLocker locker(&st.lock);
                for (unsigned n = 0; n < block->i_nb_samples / PERIOD; n++)
                {
                    Period period;
                    period.position = st.decoded + st.silence + n * PERIOD;
                    st.queue.push_back(std::move(period));
                }
                st.silence += block->i_nb_samples;
            }
        }
        catch (const std::bad_alloc &)
        {
            hr = E_OUTOFMEMORY;
        }
    }
    block_Release(block);
    return hr;
}

HRESULT Pause(aout_stream_t *s, bool paused)
{
    Stream &st = *GetStream(s);

    if (!paused)
        return StartNow(s);

    aout_stream_DisarmTimer(s);
    if (st.state == State::Started)
    {
        MutexLocker locker(&st.lock);
        st.running = false;
        HRESULT hr = st.render->Stop();
        if (FAILED(hr))
            msg_Warn(s, "cannot stop the object stream (error 0x%lX)", hr);
    }
    return S_OK;
}

HRESULT Flush(aout_stream_t *s)
{
    Stream &st = *GetStream(s);
    HRESULT hr = S_OK;

    aout_stream_DisarmTimer(s);

    vlc_mutex_lock(&st.lock);
    if (st.state == State::Started)
    {
        st.state = State::Init;
        st.running = false;
        st.render->Stop();
        for (auto &object : st.objects)
            object.Reset();
        hr = st.render->Reset();
    }
    st.queue.clear();
    st.timing.clear();
    st.last = Period();
    st.starved = false;
    vlc_mutex_unlock(&st.lock);

    st.decoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    st.first_pts = VLC_TICK_INVALID;
    st.decoded = st.silence = 0;
    if (FAILED(hr))
        msg_Warn(s, "cannot reset the object stream (error 0x%lX)", hr);
    return hr;
}

void Stop(aout_stream_t *s)
{
    Stream *st = GetStream(s);

    aout_stream_DisarmTimer(s);
    if (st->underruns > 0)
        msg_Warn(s, "%u interruptions of the objects", st->underruns);
    delete st;
}

/*****************************************************************************
 * Creation
 *****************************************************************************/
HRESULT CreateDecoder(aout_stream_t *s, Stream &st, unsigned channels)
{
    const MFT_REGISTER_TYPE_INFO info = { MFMediaType_Audio, FormatDDPlus };
    IMFActivate **list = nullptr;
    UINT32 count = 0;
    HRESULT hr = MFTEnumEx(MFT_CATEGORY_AUDIO_DECODER, MFT_ENUM_FLAG_ALL, &info, nullptr,
                           &list, &count);
    if (FAILED(hr))
        return hr;

    hr = MF_E_TOPO_CODEC_NOT_FOUND;
    /* The list also has a converter for passthrough, without this output */
    for (UINT32 i = 0; i < count; i++)
    {
        ComPtr<IMFTransform> decoder;
        ComPtr<IMFAttributes> attributes;
        ComPtr<IMFMediaType> type;

        if (!st.decoder
         && SUCCEEDED(list[i]->ActivateObject(IID_IMFTransform, (void **)decoder.GetAddressOf()))
         && SUCCEEDED(decoder->GetAttributes(&attributes))
         && SUCCEEDED(attributes->SetUnknown(AttrMetadataClient, st.metadata.Get()))
         && SUCCEEDED(MFCreateMediaType(&type)))
        {
            /* The default mode is made for televisions: 11 dB louder, and
             * compressed for that. This one gives the same level to every stream,
             * with enough headroom for Dolby's own leveling of the objects. */
            attributes->SetUINT32(AttrOperationalMode, OperationalModeLine);

            type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            type->SetGUID(MF_MT_SUBTYPE, FormatDDPlus);
            type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, RATE);
            type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
            type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 96000);
            type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 1);
            if (SUCCEEDED(decoder->SetInputType(0, type.Get(), 0))
             && SUCCEEDED(SetDecoderOutput(decoder.Get())))
            {
                st.decoder = decoder;
                hr = S_OK;
            }
        }
        list[i]->Release();
    }
    CoTaskMemFree(list);

    if (FAILED(hr))
    {
        msg_Dbg(s, "Windows has no decoder for Dolby Atmos objects");
        return hr;
    }
    st.decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    st.decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return S_OK;
}

bool IsHeadphones(aout_stream_t *s)
{
    /* PKEY_AudioEndpoint_FormFactor */
    const PROPERTYKEY key = { { 0x1da5d803, 0xd492, 0x4edd,
        { 0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e } }, 0 };
    IMMDevice *device = static_cast<IMMDevice *>(aout_stream_owner(s)->device);
    ComPtr<IPropertyStore> properties;
    PROPVARIANT value;
    PropVariantInit(&value);

    if (FAILED(device->OpenPropertyStore(STGM_READ, &properties))
     || FAILED(properties->GetValue(key, &value)))
        return false;
    const bool ret = value.vt == VT_UI4
                  && (value.ulVal == Headphones || value.ulVal == Headset);
    PropVariantClear(&value);
    return ret;
}

HRESULT CreateRenderer(aout_stream_t *s, Stream &st)
{
    ComPtr<ISpatialAudioClient> client;
    HRESULT hr = aout_stream_Activate(s, IID_ISpatialAudioClient, nullptr,
                                      (void **)client.GetAddressOf());
    if (FAILED(hr))
        return hr;

    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 1;
    format.nSamplesPerSec = RATE;
    format.wBitsPerSample = 32;
    format.nBlockAlign = sizeof (float);
    format.nAvgBytesPerSec = RATE * sizeof (float);

    UINT32 frames = 0, dynamic = 0;
    hr = client->GetMaxFrameCount(&format, &frames);
    if (SUCCEEDED(hr))
        hr = client->GetMaxDynamicObjectCount(&dynamic);
    if (FAILED(hr))
        return hr;
    msg_Dbg(s, "%u dynamic objects, periods of %u frames", dynamic, frames);
    if (frames != PERIOD || dynamic < MAX_OBJECTS - 1)
        return E_NOTIMPL;

    MetadataStreamParams params = {};
    params.ObjectFormat = &format;
    params.StaticObjectTypeMask = AudioObjectType_LowFrequency;
    params.MaxDynamicObjectCount = MAX_OBJECTS - 1;
    params.Category = AudioCategory_Movie;
    params.EventHandle = st.event;
    params.MetadataFormatId = DolbyMetadataFormat;
    params.MaxMetadataItemCount = MAX_METADATA_ITEMS;

    PROPVARIANT activation;
    PropVariantInit(&activation);
    activation.vt = VT_BLOB;
    activation.blob.cbSize = sizeof (params);
    activation.blob.pBlobData = reinterpret_cast<BYTE *>(&params);
    return client->ActivateSpatialAudioStream(&activation, IID_MetadataStream,
                                              (void **)st.render.GetAddressOf());
}

HRESULT Start(aout_stream_t *s, audio_sample_format_t *fmt, const GUID *sid)
{
    if (fmt->i_format != VLC_CODEC_EAC3 || !(fmt->i_chan_mode & AOUT_CHANMODE_JOC)
     || fmt->i_rate != RATE)
        return E_INVALIDARG;

    std::unique_ptr<Stream> st(new (std::nothrow) Stream);
    if (!st)
        return E_OUTOFMEMORY;
    if (FAILED(st->mf.status))
        return st->mf.status;

    GUID metadata_format = DolbyMetadataFormat;
    PROPVARIANT params;
    PropVariantInit(&params);
    params.vt = VT_CLSID;
    params.puuid = &metadata_format;
    HRESULT hr = aout_stream_Activate(s, IID_MetadataClient, &params,
                                      (void **)st->metadata.GetAddressOf());
    if (FAILED(hr))
    {
        msg_Dbg(s, "Dolby Atmos is not the spatial sound of this device (error 0x%lX)", hr);
        return hr;
    }

    hr = CreateDecoder(s, *st, fmt->i_channels != 0 ? fmt->i_channels : 6);
    if (FAILED(hr))
        return hr;

    st->ready = aout_stream_GetBufferReadyEvent(s);
    st->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (st->event == nullptr)
        return E_OUTOFMEMORY;

    hr = st->metadata->ActivateSpatialAudioMetadataCopier(&st->copier);
    if (SUCCEEDED(hr))
        hr = CreateRenderer(s, *st);
    if (FAILED(hr))
    {
        msg_Warn(s, "cannot create the object stream (error 0x%lX)", hr);
        return hr;
    }

    /* This stream can only be in the default session of the process, where its
     * volume is not set by the output if that uses another session. */
    if (FAILED(st->render->GetService(IID_IAudioStreamVolume,
                                      (void **)st->stream_volume.GetAddressOf()))
     || FAILED(st->stream_volume->GetChannelCount(&st->channels)))
        st->stream_volume.Reset();
    if (sid != nullptr)
    {
        ComPtr<IAudioSessionManager> manager;
        if (SUCCEEDED(aout_stream_Activate(s, IID_IAudioSessionManager, nullptr,
                                           (void **)manager.GetAddressOf())))
            manager->GetSimpleAudioVolume(sid, FALSE, &st->volume);
        if (!st->volume || !st->stream_volume)
        {
            msg_Warn(s, "cannot set the volume of the objects");
            return E_NOTIMPL;
        }
    }
    if (IsHeadphones(s))
        st->headroom = HEADPHONES_VOLUME;
    UpdateVolume(*st);

    if (vlc_clone(&st->thread, RenderThread, st.get()) != 0)
        return E_OUTOFMEMORY;
    st->has_thread = true;

    /* The format stays the same: the packets come here as they are. */
    fmt->i_bytes_per_frame = 1;
    fmt->i_frame_length = 1;

    s->sys = st.release();
    s->play = Play;
    s->pause = Pause;
    s->flush = Flush;
    s->stop = Stop;
    msg_Dbg(s, "playing Dolby Atmos objects");
    return S_OK;
}

} // namespace

vlc_module_begin()
    set_shortname(N_("Dolby Atmos"))
    set_description(N_("Dolby Atmos objects output"))
    set_capability("aout object stream", 50)
    set_subcategory(SUBCAT_AUDIO_AOUT)
    set_callback(Start)
vlc_module_end()
