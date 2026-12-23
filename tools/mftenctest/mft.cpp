/*
 * mft.cpp - rkenctestmft.dll, a hardware H.264 encoder that has no hardware
 *
 * It answers one question before a real encoder is written: do Media
 * Foundation and Chromium browsers (Edge) pick a hardware encoder transform
 * that has no certificate from Microsoft, and what do they ask of it? It
 * registers as an asynchronous hardware MFT, NV12 in, H.264 out, writes
 * every call to a log, never looks at the picture it is given and returns a
 * valid grey one (graystream.c). A grey recording is the proof that it was
 * used.
 *
 * It opens no device. For tests only: do not leave it registered, or
 * programs that record video will record grey.
 *
 * Written from Microsoft's documentation (Hardware MFTs, Asynchronous MFTs).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <initguid.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <strmif.h>
#include <codecapi.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <map>
#include <new>
#include <vector>

#include "graystream.h"
#include "mftenctest.h"

using Microsoft::WRL::ComPtr;

static HINSTANCE g_dll;
static LONG g_objects;

#ifdef __MINGW32__      /* not in these headers yet; only used for a compile check */
DEFINE_GUID(MF_VIDEO_MAX_MB_PER_SEC, 0xe3f2e203, 0xd445, 0x4b8c, 0x92, 0x11, 0xae, 0x39, 0x0d, 0x3b, 0xa0, 0x17);
__CRT_UUID_DECL(ICodecAPI, 0x901db4c7, 0x31ce, 0x41a2, 0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda)
#endif

/* ---------------------------------------------------------------- log */

/* One file per process, so that a sandboxed process that may only append
 * to its own file still can. The folder is made by mftenctest register. */
static void Log(const char *fmt, ...)
{
    static volatile LONG lines;
    char text[600];
    char line[700];
    wchar_t dir[MAX_PATH], exe[MAX_PATH], path[2 * MAX_PATH];
    const wchar_t *base;
    SYSTEMTIME t;
    HANDLE f;
    DWORD n;
    va_list ap;

    /* a recording that runs for hours must not fill the disk */
    if (InterlockedIncrement(&lines) > 20000)
        return;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    text[sizeof(text) - 1] = 0;
    GetLocalTime(&t);
    snprintf(line, sizeof(line), "%02u:%02u:%02u.%03u [%lu] %s\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
             GetCurrentThreadId(), text);
    OutputDebugStringA(line);
    n = GetEnvironmentVariableW(L"ProgramData", dir, MAX_PATH);
    if (!n || n >= MAX_PATH)
        wcscpy_s(dir, L"C:\\ProgramData");
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH))
        exe[0] = 0;
    exe[MAX_PATH - 1] = 0;
    base = wcsrchr(exe, L'\\');
    base = base ? base + 1 : exe;
    swprintf(path, 2 * MAX_PATH, L"%ls\\%ls\\%ls-%lu.log", dir, RKT_FOLDER, base, GetCurrentProcessId());
    f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    WriteFile(f, line, (DWORD)strlen(line), &n, nullptr);
    CloseHandle(f);
}

struct Name {
    const GUID *id;
    const char *text;
};

static const Name g_names[] = {
    { &CODECAPI_AVEncCommonRateControlMode, "RateControlMode" },
    { &CODECAPI_AVEncCommonMeanBitRate, "MeanBitRate" },
    { &CODECAPI_AVEncCommonMaxBitRate, "MaxBitRate" },
    { &CODECAPI_AVEncCommonBufferSize, "BufferSize" },
    { &CODECAPI_AVEncCommonQuality, "Quality" },
    { &CODECAPI_AVEncCommonQualityVsSpeed, "QualityVsSpeed" },
    { &CODECAPI_AVEncMPVGOPSize, "GOPSize" },
    { &CODECAPI_AVEncMPVDefaultBPictureCount, "BPictureCount" },
    { &CODECAPI_AVEncVideoEncodeQP, "EncodeQP" },
    { &CODECAPI_AVEncVideoForceKeyFrame, "ForceKeyFrame" },
    { &CODECAPI_AVLowLatencyMode, "LowLatencyMode" },
};

/* A setting of the list above, or its text form (static, for the log). */
static const char *NameOf(const GUID &id, bool *known)
{
    static thread_local char text[40];

    for (const Name &n : g_names)
        if (*n.id == id) {
            if (known)
                *known = true;
            return n.text;
        }
    if (known)
        *known = false;
    snprintf(text, sizeof(text), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", id.Data1, id.Data2, id.Data3,
             id.Data4[0], id.Data4[1], id.Data4[2], id.Data4[3], id.Data4[4], id.Data4[5], id.Data4[6], id.Data4[7]);
    return text;
}

/* ------------------------------------------------------------ encoder */

class Lock {
public:
    explicit Lock(CRITICAL_SECTION *c) : c_(c) { EnterCriticalSection(c_); }
    ~Lock() { LeaveCriticalSection(c_); }
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;

private:
    CRITICAL_SECTION *c_;
};

class Encoder final : public IMFTransform, public IMFMediaEventGenerator, public IMFShutdown, public ICodecAPI {
public:
    Encoder()
    {
        InitializeCriticalSection(&cs_);
        InterlockedIncrement(&g_objects);
    }

    HRESULT Init()
    {
        HRESULT hr = MFCreateEventQueue(&events_);

        if (SUCCEEDED(hr))
            hr = MFCreateAttributes(&attributes_, 8);
        if (SUCCEEDED(hr))
            hr = attributes_->SetUINT32(MF_TRANSFORM_ASYNC, TRUE);
        if (SUCCEEDED(hr))
            hr = attributes_->SetUINT32(MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE, TRUE);
        if (SUCCEEDED(hr))
            hr = attributes_->SetString(MFT_ENUM_HARDWARE_URL_Attribute, RKT_URL);
        if (SUCCEEDED(hr))
            hr = attributes_->SetString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, RKT_VENDOR);
        /* 3840x2160 at 30 pictures a second, in macroblocks */
        if (SUCCEEDED(hr))
            hr = attributes_->SetUINT32(MF_VIDEO_MAX_MB_PER_SEC, 240 * 135 * 30);
        return hr;
    }

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID iid, void **out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IMFTransform))
            *out = static_cast<IMFTransform *>(this);
        else if (iid == __uuidof(IMFMediaEventGenerator))
            *out = static_cast<IMFMediaEventGenerator *>(this);
        else if (iid == __uuidof(IMFShutdown))
            *out = static_cast<IMFShutdown *>(this);
        else if (iid == __uuidof(ICodecAPI))
            *out = static_cast<ICodecAPI *>(this);
        if (!*out) {
            Log("QueryInterface %s: not here", NameOf(iid, nullptr));
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
    STDMETHODIMP_(ULONG) Release() override
    {
        LONG n = InterlockedDecrement(&refs_);

        if (!n)
            delete this;
        return (ULONG)n;
    }

    /* IMFTransform: streams */
    STDMETHODIMP GetStreamLimits(DWORD *in_min, DWORD *in_max, DWORD *out_min, DWORD *out_max) override
    {
        if (!in_min || !in_max || !out_min || !out_max)
            return E_POINTER;
        *in_min = *in_max = *out_min = *out_max = 1;
        return S_OK;
    }
    STDMETHODIMP GetStreamCount(DWORD *in, DWORD *out) override
    {
        if (!in || !out)
            return E_POINTER;
        *in = *out = 1;
        return S_OK;
    }
    STDMETHODIMP GetStreamIDs(DWORD, DWORD *, DWORD, DWORD *) override { return E_NOTIMPL; }
    STDMETHODIMP GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO *info) override
    {
        Lock l(&cs_);

        if (!info)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        ZeroMemory(info, sizeof(*info));
        info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                        MFT_INPUT_STREAM_FIXED_SAMPLE_SIZE;
        info->cbSize = width_ * height_ * 3 / 2;
        return S_OK;
    }
    STDMETHODIMP GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO *info) override
    {
        Lock l(&cs_);

        if (!info)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        ZeroMemory(info, sizeof(*info));
        info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                        MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
        info->cbSize = gray_max_bytes(width_, height_);
        return S_OK;
    }
    STDMETHODIMP GetAttributes(IMFAttributes **out) override
    {
        if (!out)
            return E_POINTER;
        return attributes_.CopyTo(out);
    }
    STDMETHODIMP GetInputStreamAttributes(DWORD, IMFAttributes **) override { return E_NOTIMPL; }
    STDMETHODIMP GetOutputStreamAttributes(DWORD, IMFAttributes **) override { return E_NOTIMPL; }
    STDMETHODIMP DeleteInputStream(DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP AddInputStreams(DWORD, DWORD *) override { return E_NOTIMPL; }

    /* IMFTransform: types. Output first, as every encoder MFT wants it. */
    STDMETHODIMP GetInputAvailableType(DWORD id, DWORD index, IMFMediaType **type) override
    {
        Lock l(&cs_);

        if (!type)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        if (!output_)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (index)
            return MF_E_NO_MORE_TYPES;
        return MakeType(MFVideoFormat_NV12, type);
    }
    STDMETHODIMP GetOutputAvailableType(DWORD id, DWORD index, IMFMediaType **type) override
    {
        Lock l(&cs_);

        if (!type)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        if (index)
            return MF_E_NO_MORE_TYPES;
        return MakeType(MFVideoFormat_H264, type);
    }
    STDMETHODIMP SetOutputType(DWORD id, IMFMediaType *type, DWORD flags) override
    {
        Lock l(&cs_);
        UINT32 w = 0, h = 0, num = 0, den = 0, profile, level;
        HRESULT hr;

        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        if (!type) {
            output_.Reset();
            input_.Reset();
            return S_OK;
        }
        if (!Is(type, MFVideoFormat_H264)) {
            Log("SetOutputType: not H.264, refused");
            return MF_E_INVALIDMEDIATYPE;
        }
        if (FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h)) || w < 16 || h < 16 || w > 4096 || h > 4096 ||
            (w & 1) || (h & 1)) {
            Log("SetOutputType: size %ux%u refused", w, h);
            return MF_E_INVALIDMEDIATYPE;
        }
        (void)MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &num, &den);
        profile = MFGetAttributeUINT32(type, MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
        level = MFGetAttributeUINT32(type, MF_MT_MPEG2_LEVEL, 0);
        Log("SetOutputType: H.264 %ux%u, %u/%u pictures a second, profile %u, level %u, %u bit/s%s", w, h, num, den,
            profile, level, MFGetAttributeUINT32(type, MF_MT_AVG_BITRATE, 0),
            flags & MFT_SET_TYPE_TEST_ONLY ? " (test only)" : "");
        switch (profile) {
        case eAVEncH264VProfile_Base:
        case 256:                               /* constrained baseline */
            profile = 66;
            break;
        case eAVEncH264VProfile_High:
        case 257:                               /* constrained high */
            profile = 100;
            break;
        case eAVEncH264VProfile_Main:
            break;
        default:
            Log("SetOutputType: profile refused");
            return MF_E_INVALIDMEDIATYPE;
        }
        if (flags & MFT_SET_TYPE_TEST_ONLY)
            return S_OK;

        ComPtr<IMFMediaType> copy;
        hr = MFCreateMediaType(&copy);
        if (SUCCEEDED(hr))
            hr = type->CopyAllItems(copy.Get());
        if (FAILED(hr))
            return hr;
        width_ = w;
        height_ = h;
        num_ = num;
        den_ = den;
        profile_ = profile;
        level_ = level >= 10 && level <= 62 ? level : w * h > 1920 * 1088 ? 51 : 42;
        header_size_ = gray_headers(width_, height_, profile_, level_, header_, sizeof(header_));
        if (!header_size_)
            return E_UNEXPECTED;
        /* the MP4 writer takes the SPS and PPS from here */
        hr = copy->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header_, header_size_);
        if (FAILED(hr))
            return hr;
        output_ = copy;
        if (input_) {
            UINT32 iw = 0, ih = 0;
            (void)MFGetAttributeSize(input_.Get(), MF_MT_FRAME_SIZE, &iw, &ih);
            if (iw != w || ih != h)
                input_.Reset();
        }
        return S_OK;
    }
    STDMETHODIMP SetInputType(DWORD id, IMFMediaType *type, DWORD flags) override
    {
        Lock l(&cs_);
        UINT32 w = 0, h = 0;

        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        if (!type) {
            input_.Reset();
            return S_OK;
        }
        if (!output_)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        (void)MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h);
        if (!Is(type, MFVideoFormat_NV12) || w != width_ || h != height_) {
            Log("SetInputType: refused (NV12 %d, %ux%u, output %ux%u)", Is(type, MFVideoFormat_NV12), w, h, width_,
                height_);
            return MF_E_INVALIDMEDIATYPE;
        }
        Log("SetInputType: NV12 %ux%u%s", w, h, flags & MFT_SET_TYPE_TEST_ONLY ? " (test only)" : "");
        if (!(flags & MFT_SET_TYPE_TEST_ONLY))
            input_ = type;
        return S_OK;
    }
    STDMETHODIMP GetInputCurrentType(DWORD id, IMFMediaType **type) override { return Current(id, input_, type); }
    STDMETHODIMP GetOutputCurrentType(DWORD id, IMFMediaType **type) override { return Current(id, output_, type); }

    /* IMFTransform: data */
    STDMETHODIMP GetInputStatus(DWORD id, DWORD *flags) override
    {
        Lock l(&cs_);

        if (!flags)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        *flags = wanted_ ? MFT_INPUT_STATUS_ACCEPT_DATA : 0;
        return S_OK;
    }
    STDMETHODIMP GetOutputStatus(DWORD *flags) override
    {
        Lock l(&cs_);

        if (!flags)
            return E_POINTER;
        *flags = ready_.empty() ? 0 : MFT_OUTPUT_STATUS_SAMPLE_READY;
        return S_OK;
    }
    STDMETHODIMP SetOutputBounds(LONGLONG, LONGLONG) override { return E_NOTIMPL; }
    STDMETHODIMP ProcessEvent(DWORD, IMFMediaEvent *) override { return E_NOTIMPL; }

    STDMETHODIMP ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR param) override
    {
        Lock l(&cs_);

        Log("ProcessMessage 0x%lx", (unsigned long)message);
        if (message == MFT_MESSAGE_SET_D3D_MANAGER) {
            /* as the first real version will: pictures in system memory */
            Log("  D3D manager %s", param ? "refused, system memory only" : "cleared");
            return param ? E_NOTIMPL : S_OK;
        }
        if (Locked())
            return MF_E_TRANSFORM_ASYNC_LOCKED;
        switch (message) {
        case MFT_MESSAGE_COMMAND_FLUSH:
            ready_.clear();
            wanted_ = 0;
            streaming_ = draining_ = false;
            break;
        case MFT_MESSAGE_NOTIFY_START_OF_STREAM:
            if (!input_ || !output_)
                return MF_E_TRANSFORM_TYPE_NOT_SET;
            draining_ = false;
            if (!streaming_) {
                streaming_ = true;
                wanted_ = 0;
                Want();
                Want();
            }
            break;
        case MFT_MESSAGE_COMMAND_DRAIN:
            streaming_ = false;
            wanted_ = 0;
            draining_ = true;
            Drained();
            break;
        case MFT_MESSAGE_COMMAND_MARKER: {
            ComPtr<IMFMediaEvent> e;
            HRESULT hr = MFCreateMediaEvent(METransformMarker, GUID_NULL, S_OK, nullptr, &e);

            if (SUCCEEDED(hr))
                hr = e->SetUINT64(MF_EVENT_MFT_CONTEXT, param);
            if (SUCCEEDED(hr))
                hr = events_->QueueEvent(e.Get());
            return hr;
        }
        default:
            break;
        }
        return S_OK;
    }

    STDMETHODIMP ProcessInput(DWORD id, IMFSample *sample, DWORD) override
    {
        Lock l(&cs_);
        LONGLONG value;
        HRESULT hr;

        if (!sample)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        if (Locked())
            return MF_E_TRANSFORM_ASYNC_LOCKED;
        if (!input_ || !output_)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (!wanted_)
            return MF_E_NOTACCEPTING;
        wanted_--;
        if (pictures_ < 3)
            LogSample(sample);

        std::vector<unsigned char> data(header_size_ + gray_max_bytes(width_, height_));
        memcpy(data.data(), header_, header_size_);
        unsigned int n = gray_picture(width_, height_, pictures_, data.data() + header_size_,
                                      (unsigned int)data.size() - header_size_);
        if (!n)
            return E_UNEXPECTED;
        n += header_size_;

        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> out;
        BYTE *p = nullptr;

        hr = MFCreateMemoryBuffer(n, &buffer);
        if (SUCCEEDED(hr))
            hr = buffer->Lock(&p, nullptr, nullptr);
        if (SUCCEEDED(hr)) {
            memcpy(p, data.data(), n);
            hr = buffer->Unlock();
        }
        if (SUCCEEDED(hr))
            hr = buffer->SetCurrentLength(n);
        if (SUCCEEDED(hr))
            hr = MFCreateSample(&out);
        if (SUCCEEDED(hr))
            hr = out->AddBuffer(buffer.Get());
        if (SUCCEEDED(hr))
            hr = out->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        if (FAILED(hr))
            return hr;
        if (SUCCEEDED(sample->GetSampleTime(&value)))
            (void)out->SetSampleTime(value);
        if (SUCCEEDED(sample->GetSampleDuration(&value)))
            (void)out->SetSampleDuration(value);
        ready_.push_back(out);
        pictures_++;
        if (pictures_ == 1 || pictures_ % 300 == 0)
            Log("picture %u taken, %u bytes back", pictures_, n);
        return events_->QueueEventParamVar(METransformHaveOutput, GUID_NULL, S_OK, nullptr);
    }

    STDMETHODIMP ProcessOutput(DWORD, DWORD count, MFT_OUTPUT_DATA_BUFFER *buffers, DWORD *status) override
    {
        Lock l(&cs_);

        if (!buffers || !status || !count)
            return E_INVALIDARG;
        if (Locked())
            return MF_E_TRANSFORM_ASYNC_LOCKED;
        *status = 0;
        if (ready_.empty())
            return E_UNEXPECTED;        /* no METransformHaveOutput was sent for this call */
        if (buffers[0].pSample) {
            Log("ProcessOutput with a sample of its own, refused (we provide them)");
            return E_INVALIDARG;
        }
        buffers[0].pSample = ready_.front().Detach();
        buffers[0].dwStatus = 0;
        buffers[0].pEvents = nullptr;
        ready_.pop_front();
        if (streaming_)
            Want();
        Drained();
        return S_OK;
    }

    /* IMFMediaEventGenerator */
    STDMETHODIMP GetEvent(DWORD flags, IMFMediaEvent **event) override
    {
        /* may wait: not under the lock */
        return events_->GetEvent(flags, event);
    }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback *callback, IUnknown *state) override
    {
        return events_->BeginGetEvent(callback, state);
    }
    STDMETHODIMP EndGetEvent(IMFAsyncResult *result, IMFMediaEvent **event) override
    {
        return events_->EndGetEvent(result, event);
    }
    STDMETHODIMP QueueEvent(MediaEventType type, REFGUID ext, HRESULT hr, const PROPVARIANT *value) override
    {
        return events_->QueueEventParamVar(type, ext, hr, value);
    }

    /* IMFShutdown */
    STDMETHODIMP Shutdown() override
    {
        Lock l(&cs_);

        Log("Shutdown after %u pictures", pictures_);
        shutdown_ = true;
        ready_.clear();
        return events_->Shutdown();
    }
    STDMETHODIMP GetShutdownStatus(MFSHUTDOWN_STATUS *status) override
    {
        if (!status)
            return E_POINTER;
        if (!shutdown_)
            return MF_E_INVALIDREQUEST;
        *status = MFSHUTDOWN_COMPLETED;
        return S_OK;
    }

    /* ICodecAPI: settings are kept and logged, and change nothing */
    STDMETHODIMP IsSupported(const GUID *api) override
    {
        bool known;
        const char *name;

        if (!api)
            return E_POINTER;
        name = NameOf(*api, &known);
        Log("IsSupported %s: %s", name, known ? "yes" : "no");
        return known ? S_OK : E_NOTIMPL;
    }
    STDMETHODIMP IsModifiable(const GUID *api) override
    {
        bool known;

        if (!api)
            return E_POINTER;
        (void)NameOf(*api, &known);
        return known ? S_OK : S_FALSE;
    }
    STDMETHODIMP GetParameterRange(const GUID *, VARIANT *, VARIANT *, VARIANT *) override { return E_NOTIMPL; }
    STDMETHODIMP GetParameterValues(const GUID *, VARIANT **, ULONG *) override { return E_NOTIMPL; }
    STDMETHODIMP GetDefaultValue(const GUID *, VARIANT *) override { return E_NOTIMPL; }
    STDMETHODIMP GetValue(const GUID *api, VARIANT *value) override
    {
        Lock l(&cs_);

        if (!api || !value)
            return E_POINTER;
        for (const auto &s : settings_)
            if (s.first == *api) {
                *value = s.second;
                return S_OK;
            }
        return E_NOTIMPL;
    }
    STDMETHODIMP SetValue(const GUID *api, VARIANT *value) override
    {
        Lock l(&cs_);
        bool known;
        const char *name;

        if (!api || !value)
            return E_POINTER;
        name = NameOf(*api, &known);
        if (!known || (value->vt != VT_UI4 && value->vt != VT_UI8 && value->vt != VT_BOOL)) {
            Log("SetValue %s (type %u): refused", name, value->vt);
            return E_INVALIDARG;
        }
        Log("SetValue %s = %llu", name, value->vt == VT_UI8 ? value->ullVal :
            value->vt == VT_BOOL ? (value->boolVal ? 1ull : 0ull) : (ULONGLONG)value->ulVal);
        for (auto &s : settings_)
            if (s.first == *api) {
                s.second = *value;
                return S_OK;
            }
        settings_.push_back({ *api, *value });
        return S_OK;
    }
    STDMETHODIMP RegisterForEvent(const GUID *, LONG_PTR) override { return E_NOTIMPL; }
    STDMETHODIMP UnregisterForEvent(const GUID *) override { return E_NOTIMPL; }
    STDMETHODIMP SetAllDefaults() override { return E_NOTIMPL; }
    STDMETHODIMP SetValueWithNotify(const GUID *api, VARIANT *value, GUID **, ULONG *) override
    {
        return SetValue(api, value);
    }
    STDMETHODIMP SetAllDefaultsWithNotify(GUID **, ULONG *) override { return E_NOTIMPL; }
    STDMETHODIMP GetAllSettings(IStream *) override { return E_NOTIMPL; }
    STDMETHODIMP SetAllSettings(IStream *) override { return E_NOTIMPL; }
    STDMETHODIMP SetAllSettingsWithNotify(IStream *, GUID **, ULONG *) override { return E_NOTIMPL; }

private:
    ~Encoder()
    {
        if (!shutdown_ && events_)
            (void)events_->Shutdown();
        Log("released after %u pictures", pictures_);
        DeleteCriticalSection(&cs_);
        InterlockedDecrement(&g_objects);
    }

    static bool Is(IMFMediaType *type, const GUID &subtype)
    {
        GUID major = GUID_NULL, sub = GUID_NULL;

        return SUCCEEDED(type->GetGUID(MF_MT_MAJOR_TYPE, &major)) && major == MFMediaType_Video &&
               SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &sub)) && sub == subtype;
    }

    /* A type offered to the client; the size and rate once they are known. */
    HRESULT MakeType(const GUID &subtype, IMFMediaType **type)
    {
        ComPtr<IMFMediaType> t;
        HRESULT hr = MFCreateMediaType(&t);

        if (SUCCEEDED(hr))
            hr = t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (SUCCEEDED(hr))
            hr = t->SetGUID(MF_MT_SUBTYPE, subtype);
        if (SUCCEEDED(hr))
            hr = t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (SUCCEEDED(hr) && output_) {
            hr = MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, width_, height_);
            if (SUCCEEDED(hr) && num_ && den_)
                hr = MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, num_, den_);
        }
        return SUCCEEDED(hr) ? t.CopyTo(type) : hr;
    }

    HRESULT Current(DWORD id, const ComPtr<IMFMediaType> &which, IMFMediaType **type)
    {
        Lock l(&cs_);
        ComPtr<IMFMediaType> t;
        HRESULT hr;

        if (!type)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        if (!which)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        hr = MFCreateMediaType(&t);
        if (SUCCEEDED(hr))
            hr = which->CopyAllItems(t.Get());
        return SUCCEEDED(hr) ? t.CopyTo(type) : hr;
    }

    bool Locked() { return !MFGetAttributeUINT32(attributes_.Get(), MF_TRANSFORM_ASYNC_UNLOCK, FALSE); }

    /* One more picture may be given. */
    void Want()
    {
        ComPtr<IMFMediaEvent> e;

        if (SUCCEEDED(MFCreateMediaEvent(METransformNeedInput, GUID_NULL, S_OK, nullptr, &e)) &&
            SUCCEEDED(e->SetUINT32(MF_EVENT_MFT_INPUT_STREAM_ID, 0)) && SUCCEEDED(events_->QueueEvent(e.Get())))
            wanted_++;
    }

    void Drained()
    {
        ComPtr<IMFMediaEvent> e;

        if (!draining_ || !ready_.empty())
            return;
        draining_ = false;
        if (SUCCEEDED(MFCreateMediaEvent(METransformDrainComplete, GUID_NULL, S_OK, nullptr, &e)) &&
            SUCCEEDED(e->SetUINT32(MF_EVENT_MFT_INPUT_STREAM_ID, 0)))
            (void)events_->QueueEvent(e.Get());
    }

    /* What the client passes: the real encoder has to take the same. */
    static void LogSample(IMFSample *sample)
    {
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMF2DBuffer> two;
        ComPtr<IMFDXGIBuffer> dxgi;
        DWORD count = 0, length = 0;

        (void)sample->GetBufferCount(&count);
        if (count && SUCCEEDED(sample->GetBufferByIndex(0, &buffer))) {
            (void)buffer->GetCurrentLength(&length);
            (void)buffer.As(&two);
            (void)buffer.As(&dxgi);
        }
        Log("ProcessInput: %lu buffers, %lu bytes, 2D %d, D3D texture %d", count, length, two != nullptr,
            dxgi != nullptr);
    }

    LONG refs_ = 1;
    CRITICAL_SECTION cs_;
    ComPtr<IMFMediaEventQueue> events_;
    ComPtr<IMFAttributes> attributes_;
    ComPtr<IMFMediaType> input_, output_;
    std::vector<std::pair<GUID, VARIANT>> settings_;    /* plain values only */
    std::deque<ComPtr<IMFSample>> ready_;
    unsigned char header_[128] = {};
    unsigned int header_size_ = 0;
    UINT32 width_ = 0, height_ = 0, num_ = 0, den_ = 0, profile_ = 0, level_ = 0;
    unsigned int wanted_ = 0, pictures_ = 0;
    bool streaming_ = false, draining_ = false;
    volatile bool shutdown_ = false;
};

/* ------------------------------------------------------- COM and setup */

class Factory final : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID iid, void **out) override
    {
        if (!out)
            return E_POINTER;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IClassFactory)) {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        *out = static_cast<IClassFactory *>(this);
        return S_OK;
    }
    /* a static object */
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID iid, void **out) override
    {
        Encoder *e;
        HRESULT hr;

        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (outer)
            return CLASS_E_NOAGGREGATION;
        e = new (std::nothrow) Encoder;
        if (!e)
            return E_OUTOFMEMORY;
        hr = e->Init();
        if (SUCCEEDED(hr))
            hr = e->QueryInterface(iid, out);
        Log("CreateInstance: 0x%08lx", (unsigned long)hr);
        e->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock) override
    {
        if (lock)
            InterlockedIncrement(&g_objects);
        else
            InterlockedDecrement(&g_objects);
        return S_OK;
    }
};

static Factory g_factory;

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (clsid != CLSID_RkTestEncoder)
        return CLASS_E_CLASSNOTAVAILABLE;
    Log("DllGetClassObject: %ls", GetCommandLineW());
    return g_factory.QueryInterface(iid, out);
}

STDAPI DllCanUnloadNow()
{
    return g_objects ? S_FALSE : S_OK;
}

#define CLASS_KEY L"Software\\Classes\\CLSID\\" RKT_CLSID_TEXT

static HRESULT SetText(const wchar_t *key, const wchar_t *name, const wchar_t *text)
{
    return HRESULT_FROM_WIN32((DWORD)RegSetKeyValueW(HKEY_LOCAL_MACHINE, key, name, REG_SZ, text,
                                                     (DWORD)((wcslen(text) + 1) * sizeof(wchar_t))));
}

STDAPI DllUnregisterServer()
{
    HRESULT hr = MFTUnregister(CLSID_RkTestEncoder);
    LSTATUS s = RegDeleteTreeW(HKEY_LOCAL_MACHINE, CLASS_KEY);

    if (s != ERROR_SUCCESS && s != ERROR_FILE_NOT_FOUND)
        return HRESULT_FROM_WIN32((DWORD)s);
    return hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? S_OK : hr;
}

STDAPI DllRegisterServer()
{
    MFT_REGISTER_TYPE_INFO in = { MFMediaType_Video, MFVideoFormat_NV12 };
    MFT_REGISTER_TYPE_INFO out = { MFMediaType_Video, MFVideoFormat_H264 };
    ComPtr<IMFAttributes> a;
    wchar_t path[MAX_PATH], name[] = RKT_NAME;
    DWORD n = GetModuleFileNameW(g_dll, path, MAX_PATH);
    HRESULT hr;

    if (!n || n >= MAX_PATH)
        return E_FAIL;
    hr = SetText(CLASS_KEY, nullptr, RKT_NAME);
    if (SUCCEEDED(hr))
        hr = SetText(CLASS_KEY L"\\InprocServer32", nullptr, path);
    if (SUCCEEDED(hr))
        hr = SetText(CLASS_KEY L"\\InprocServer32", L"ThreadingModel", L"Both");
    if (SUCCEEDED(hr))
        hr = MFCreateAttributes(&a, 2);
    if (SUCCEEDED(hr))
        hr = a->SetString(MFT_ENUM_HARDWARE_URL_Attribute, RKT_URL);
    if (SUCCEEDED(hr))
        hr = a->SetString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, RKT_VENDOR);
    if (SUCCEEDED(hr))
        hr = MFTRegister(CLSID_RkTestEncoder, MFT_CATEGORY_VIDEO_ENCODER, name, MFT_ENUM_FLAG_HARDWARE, 1, &in, 1,
                         &out, a.Get());
    if (FAILED(hr))
        (void)DllUnregisterServer();
    return hr;
}

BOOL WINAPI DllMain(HINSTANCE dll, DWORD reason, void *)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_dll = dll;
        DisableThreadLibraryCalls(dll);
    }
    return TRUE;
}
