/*
 * encoder.cpp - rkvencmft.dll, the RK3588's H.264 and HEVC encoders for
 * Media Foundation
 *
 * Asynchronous hardware MFTs, one class for both: NV12, I420 or YV12 pictures
 * in system memory in, H.264 or HEVC out. ProcessInput copies the picture into a buffer of the driver,
 * which is NV12, and returns; a thread per encoder picks the QP (ratecontrol.c), has
 * rkvenc.sys encode the picture and hands the result out. Two or three
 * pictures are in flight, in their order; there are no B pictures.
 *
 * If the driver is missing or refuses this program, the encoder cannot be
 * created and the program goes on to another one.
 *
 * Written from Microsoft's documentation (Hardware MFTs, Asynchronous MFTs,
 * H.264 Video Encoder, H.265 / HEVC Video Encoder).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <process.h>
#include <initguid.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <strmif.h>
#include <codecapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <new>
#if defined(_M_ARM64) || defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "device.h"
#include "ratecontrol.h"
#include "rkvencmft.h"

using Microsoft::WRL::ComPtr;

static HINSTANCE g_dll;
static LONG g_objects;

#ifdef __MINGW32__      /* not in these headers yet; only used for a compile check */
DEFINE_GUID(MF_VIDEO_MAX_MB_PER_SEC, 0xe3f2e203, 0xd445, 0x4b8c, 0x92, 0x11, 0xae, 0x39, 0x0d, 0x3b, 0xa0, 0x17);
__CRT_UUID_DECL(ICodecAPI, 0x901db4c7, 0x31ce, 0x41a2, 0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda)
#endif

/* ---------------------------------------------------------------- log */

/* Only when the folder exists (rkvencmft-tool log on). One file per
 * process: a sandboxed one may not write to another's. */
static wchar_t g_log[2 * MAX_PATH];

static void LogStart()
{
    wchar_t dir[MAX_PATH], exe[MAX_PATH];
    const wchar_t *base;
    DWORD n = GetEnvironmentVariableW(L"ProgramData", dir, MAX_PATH), a;

    if (!n || n >= MAX_PATH)
        wcscpy_s(dir, L"C:\\ProgramData");
    swprintf(g_log, 2 * MAX_PATH, L"%ls\\%ls", dir, RKM_FOLDER);
    a = GetFileAttributesW(g_log);
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) {
        g_log[0] = 0;
        return;
    }
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH))
        exe[0] = 0;
    exe[MAX_PATH - 1] = 0;
    base = wcsrchr(exe, L'\\');
    base = base ? base + 1 : exe;
    swprintf(g_log, 2 * MAX_PATH, L"%ls\\%ls\\%ls-%lu.log", dir, RKM_FOLDER, base, GetCurrentProcessId());
}

static void Log(const char *fmt, ...)
{
    static volatile LONG lines;
    char text[600], line[700];
    SYSTEMTIME t;
    HANDLE f;
    DWORD n;
    va_list ap;

    if (!g_log[0] || InterlockedIncrement(&lines) > 20000)
        return;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    text[sizeof(text) - 1] = 0;
    GetLocalTime(&t);
    snprintf(line, sizeof(line), "%02u:%02u:%02u.%03u [%lu] %s\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
             GetCurrentThreadId(), text);
    f = CreateFileW(g_log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    WriteFile(f, line, (DWORD)strlen(line), &n, nullptr);
    CloseHandle(f);
}

/* ----------------------------------------------------------- settings */

enum Setting {
    kRateControl, kMeanBitRate, kMaxBitRate, kBufferSize, kQuality, kSpeed, kGop, kBPictures, kQp, kMinQp, kMaxQp,
    kForceKey, kLowLatency, kSettings
};

struct SettingInfo {
    const GUID *id;
    const char *name;
    VARTYPE type;
    ULONGLONG low, high, start;
};

static const SettingInfo g_settings[kSettings] = {
    { &CODECAPI_AVEncCommonRateControlMode, "RateControlMode", VT_UI4, eAVEncCommonRateControlMode_CBR,
      eAVEncCommonRateControlMode_LowDelayVBR, eAVEncCommonRateControlMode_UnconstrainedVBR },
    { &CODECAPI_AVEncCommonMeanBitRate, "MeanBitRate", VT_UI4, 1, 0xFFFFFFFF, 0 },
    { &CODECAPI_AVEncCommonMaxBitRate, "MaxBitRate", VT_UI4, 1, 0xFFFFFFFF, 0 },
    { &CODECAPI_AVEncCommonBufferSize, "BufferSize", VT_UI4, 1, 0xFFFFFFFF, 0 },     /* bytes */
    { &CODECAPI_AVEncCommonQuality, "Quality", VT_UI4, 1, 100, 70 },
    { &CODECAPI_AVEncCommonQualityVsSpeed, "QualityVsSpeed", VT_UI4, 0, 100, 34 },   /* taken, changes nothing */
    { &CODECAPI_AVEncMPVGOPSize, "GOPSize", VT_UI4, 0, 0xFFFFFFFF, 0 },              /* 0: two seconds */
    { &CODECAPI_AVEncMPVDefaultBPictureCount, "BPictureCount", VT_UI4, 0, 0, 0 },
    { &CODECAPI_AVEncVideoEncodeQP, "EncodeQP", VT_UI8, 0, 51, 24 },
    { &CODECAPI_AVEncVideoMinQP, "MinQP", VT_UI4, 0, 51, 0 },
    { &CODECAPI_AVEncVideoMaxQP, "MaxQP", VT_UI4, 0, 51, 51 },
    { &CODECAPI_AVEncVideoForceKeyFrame, "ForceKeyFrame", VT_UI4, 0, 1, 0 },
    { &CODECAPI_AVLowLatencyMode, "LowLatencyMode", VT_BOOL, 0, 1, 0 },
};

static int FindSetting(const GUID *id)
{
    for (int i = 0; i < kSettings; i++)
        if (*g_settings[i].id == *id)
            return i;
    return -1;
}

static void ToVariant(int setting, ULONGLONG value, VARIANT *v)
{
    VariantInit(v);
    v->vt = g_settings[setting].type;
    if (v->vt == VT_BOOL)
        v->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    else if (v->vt == VT_UI8)
        v->ullVal = value;
    else
        v->ulVal = (ULONG)value;
}

static bool FromVariant(const VARIANT *v, ULONGLONG *value)
{
    switch (v->vt) {
    case VT_BOOL:
        *value = v->boolVal ? 1 : 0;
        return true;
    case VT_UI4:
        *value = v->ulVal;
        return true;
    case VT_I4:
        *value = (ULONGLONG)(LONGLONG)v->lVal;
        return v->lVal >= 0;
    case VT_UI8:
        *value = v->ullVal;
        return true;
    default:
        return false;
    }
}

struct Codec {
    const CLSID *clsid;
    const wchar_t *key;                 /* under Software\\Classes */
    const wchar_t *name, *url, *option; /* option: for DllInstall */
    const GUID *subtype;
    const char *text;
    bool hevc;
};

static const Codec g_codecs[] = {
    { &CLSID_RkVideoEncoder, L"Software\\Classes\\CLSID\\" RKM_CLSID_TEXT, RKM_NAME, RKM_URL, L"h264",
      &MFVideoFormat_H264, "H.264", false },
    { &CLSID_RkHevcEncoder, L"Software\\Classes\\CLSID\\" RKM_HEVC_CLSID_TEXT, RKM_HEVC_NAME, RKM_HEVC_URL, L"hevc",
      &MFVideoFormat_HEVC, "HEVC", true },
};

/* What the encoders take, in the order they offer them. The planar ones are
 * for programs that do not convert, such as ffmpeg. */
struct InputFormat {
    const GUID *id;
    const char *name;
    bool planar, v_first;
};

static const InputFormat g_inputs[] = {
    { &MFVideoFormat_NV12, "NV12", false, false },
    { &MFVideoFormat_IYUV, "IYUV", true, false },
    { &MFVideoFormat_I420, "I420", true, false },
    { &MFVideoFormat_YV12, "YV12", true, true },
};
static const DWORD kInputs = sizeof(g_inputs) / sizeof(g_inputs[0]);

/* One line of U and one of V to a line of UV. to is write combined. */
static void Interleave(const BYTE *u, const BYTE *v, unsigned char *to, UINT32 n)
{
    UINT32 x = 0;

#if defined(_M_ARM64) || defined(__aarch64__)
    for (; x + 16 <= n; x += 16) {
        uint8x16x2_t uv;

        uv.val[0] = vld1q_u8(u + x);
        uv.val[1] = vld1q_u8(v + x);
        vst2q_u8(to + 2 * (size_t)x, uv);
    }
#endif
    for (; x < n; x++) {
        to[2 * (size_t)x] = u[x];
        to[2 * (size_t)x + 1] = v[x];
    }
}

/* H.265 tables A.8 and A.9, main tier: 10 * level */
static UINT32 HevcLevel(UINT32 width, UINT32 height, double fps, UINT32 bitrate)
{
    static const struct {
        UINT32 level;
        double samples_a_second;
        UINT32 samples, kbit;
    } table[] = {
        { 10, 552960, 36864, 128 },             { 20, 3686400, 122880, 1500 },
        { 21, 7372800, 245760, 3000 },          { 30, 16588800, 552960, 6000 },
        { 31, 33177600, 983040, 10000 },        { 40, 66846720, 2228224, 12000 },
        { 41, 133693440, 2228224, 20000 },      { 50, 267386880, 8912896, 25000 },
        { 51, 534773760, 8912896, 40000 },      { 52, 1069547520, 8912896, 60000 },
        { 60, 1069547520, 35651584, 60000 },    { 61, 2139095040, 35651584, 120000 },
    };
    const UINT32 samples = ((width + 7) & ~7u) * ((height + 7) & ~7u);

    for (const auto &t : table)
        if (samples <= t.samples && samples * fps <= t.samples_a_second && bitrate / 1000.0 <= t.kbit)
            return t.level;
    return 62;
}

/* H.264 table A-1: the lowest level for the size, the rate and the bits */
static UINT32 Level(UINT32 width, UINT32 height, double fps, UINT32 bitrate, UINT32 profile)
{
    static const struct {
        UINT32 level, mbs_a_second, mbs, kbit;
    } table[] = {
        { 10, 1485, 99, 64 },         { 11, 3000, 396, 192 },       { 12, 6000, 396, 384 },
        { 13, 11880, 396, 768 },      { 20, 11880, 396, 2000 },     { 21, 19800, 792, 4000 },
        { 22, 20250, 1620, 4000 },    { 30, 40500, 1620, 10000 },   { 31, 108000, 3600, 14000 },
        { 32, 216000, 5120, 20000 },  { 40, 245760, 8192, 20000 },  { 41, 245760, 8192, 50000 },
        { 42, 522240, 8704, 50000 },  { 50, 589824, 22080, 135000 }, { 51, 983040, 36864, 240000 },
        { 52, 2073600, 36864, 240000 }, { 60, 4177920, 139264, 240000 }, { 61, 8355840, 139264, 480000 },
    };
    UINT32 mbs = ((width + 15) / 16) * ((height + 15) / 16);
    double kbit = bitrate / 1000.0 / (profile == 100 ? 1.25 : 1.0);

    for (const auto &t : table)
        if (mbs <= t.mbs && mbs * fps <= t.mbs_a_second && kbit <= t.kbit)
            return t.level;
    return 62;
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

/* Pictures between ProcessInput and ProcessOutput, at most */
static const int kSlots = 3;

struct Job {
    int slot = 0;
    UINT32 width = 0, height = 0, stride = 0, profile = 0, level = 0;
    LONGLONG time = 0, duration = 0;
    bool has_time = false, has_duration = false, idr = false;
    RkRateConfig rate = {};
    UINT32 rate_serial = 0, generation = 0;
};

class Encoder final : public IMFTransform, public IMFMediaEventGenerator, public IMFShutdown, public ICodecAPI {
public:
    explicit Encoder(const Codec &codec) : codec_(codec)
    {
        InitializeCriticalSection(&cs_);
        InitializeConditionVariable(&wake_);
        for (int i = 0; i < kSettings; i++)
            value_[i] = g_settings[i].start;
        InterlockedIncrement(&g_objects);
    }

    HRESULT Init()
    {
        /* first, so that a program without access moves on to another encoder */
        HRESULT hr = device_.Open();

        if (FAILED(hr)) {
            Log("the driver cannot be opened: 0x%08lx", (unsigned long)hr);
            return hr;
        }
        hr = MFCreateEventQueue(&events_);
        if (SUCCEEDED(hr))
            hr = MFCreateAttributes(&attributes_, 8);
        if (SUCCEEDED(hr))
            hr = attributes_->SetUINT32(MF_TRANSFORM_ASYNC, TRUE);
        if (SUCCEEDED(hr))
            hr = attributes_->SetUINT32(MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE, TRUE);
        if (SUCCEEDED(hr))
            hr = attributes_->SetString(MFT_ENUM_HARDWARE_URL_Attribute, codec_.url);
        if (SUCCEEDED(hr))
            hr = attributes_->SetString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, RKM_VENDOR);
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
        else
            return E_NOINTERFACE;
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
        info->cbSize = width_ * height_ * 3 / 2;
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
        if (index >= kInputs)
            return MF_E_NO_MORE_TYPES;
        return MakeType(*g_inputs[index].id, type);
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
        return MakeType(*codec_.subtype, type);
    }
    STDMETHODIMP SetOutputType(DWORD id, IMFMediaType *type, DWORD flags) override
    {
        Lock l(&cs_);
        UINT32 w = 0, h = 0, num = 0, den = 0, profile, level, need, bitrate;
        ComPtr<IMFMediaType> copy;
        RKVENC_HEADERS_IN in = {};
        RKVENC_HEADERS_OUT headers;
        double fps;
        HRESULT hr;

        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        if (shutdown_)
            return MF_E_SHUTDOWN;
        if (!type) {
            output_.Reset();
            input_.Reset();
            return S_OK;
        }
        if (!Is(type, *codec_.subtype))
            return MF_E_INVALIDMEDIATYPE;
        if (FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h)) || w < 64 || h < 64 || w > 4096 || h > 4096 ||
            (w & 1) || (h & 1)) {
            Log("SetOutputType: size %ux%u refused", w, h);
            return MF_E_INVALIDMEDIATYPE;
        }
        if (MFGetAttributeUINT32(type, MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive) >
                MFVideoInterlace_Progressive &&
            MFGetAttributeUINT32(type, MF_MT_INTERLACE_MODE, 0) != MFVideoInterlace_MixedInterlaceOrProgressive) {
            Log("SetOutputType: interlaced, refused");
            return MF_E_INVALIDMEDIATYPE;
        }
        if (FAILED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &num, &den)) || !num || !den) {
            num = 30;
            den = 1;
        }
        fps = std::min(std::max((double)num / den, 1.0), 1000.0);
        profile = MFGetAttributeUINT32(type, MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
        level = MFGetAttributeUINT32(type, MF_MT_MPEG2_LEVEL, 0);
        bitrate = MFGetAttributeUINT32(type, MF_MT_AVG_BITRATE, 0);
        Log("SetOutputType: %s %ux%u, %u/%u pictures a second, profile %u, level %u, %u bit/s%s", codec_.text, w, h,
            num, den, profile, level, bitrate, flags & MFT_SET_TYPE_TEST_ONLY ? " (test only)" : "");
        if (codec_.hevc) {
            /* eAVEncH265VProfile_Main_420_8, or no wish. Levels are 30 * level there. */
            if (MFGetAttributeUINT32(type, MF_MT_MPEG2_PROFILE, 0) > 1)
                return MF_E_INVALIDMEDIATYPE;
            profile = RKVENC_PROFILE_HEVC_MAIN;
            level /= 3;
        } else switch (profile) {
        case 0:                                 /* no wish */
        case 256:                               /* constrained baseline */
        case eAVEncH264VProfile_Base:
            profile = eAVEncH264VProfile_Base;
            break;
        case eAVEncH264VProfile_Main:
            break;
        case 257:                               /* constrained high: we use no B pictures or fields */
        case eAVEncH264VProfile_High:
            profile = eAVEncH264VProfile_High;
            break;
        default:
            return MF_E_INVALIDMEDIATYPE;
        }
        if (flags & MFT_SET_TYPE_TEST_ONLY)
            return S_OK;

        /* the level that was asked for, unless the stream does not fit it */
        need = codec_.hevc ? HevcLevel(w, h, fps, MeanFor(w, h, fps, bitrate)) :
                             Level(w, h, fps, MeanFor(w, h, fps, bitrate), profile);
        if (level < need || level > 62)
            level = need;
        in.width = w;
        in.height = h;
        in.profile_idc = profile;
        in.level_idc = level;
        hr = device_.Headers(in, &headers);
        if (SUCCEEDED(hr) && (!headers.header_bytes || headers.header_bytes > sizeof(headers.headers)))
            hr = MF_E_INVALIDMEDIATYPE;
        if (SUCCEEDED(hr))
            hr = MFCreateMediaType(&copy);
        if (SUCCEEDED(hr))
            hr = type->CopyAllItems(copy.Get());
        /* the MP4 writer takes the parameter sets from here */
        if (SUCCEEDED(hr))
            hr = copy->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, headers.headers, headers.header_bytes);
        if (SUCCEEDED(hr))
            hr = copy->SetUINT32(MF_MT_MPEG2_PROFILE, profile);
        if (SUCCEEDED(hr))
            hr = copy->SetUINT32(MF_MT_MPEG2_LEVEL, codec_.hevc ? 3 * level : level);
        if (FAILED(hr)) {
            Log("SetOutputType: 0x%08lx", (unsigned long)hr);
            return hr;
        }
        if (w != width_ || h != height_ || profile != profile_ || level != level_)
            key_ = true;
        width_ = w;
        height_ = h;
        num_ = num;
        den_ = den;
        fps_ = fps;
        profile_ = profile;
        level_ = level;
        type_bitrate_ = bitrate;
        rate_serial_++;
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
        DWORD f = 0;

        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        if (!type) {
            input_.Reset();
            return S_OK;
        }
        if (!output_)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (shutdown_)
            return MF_E_SHUTDOWN;
        (void)MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h);
        while (f < kInputs && !Is(type, *g_inputs[f].id))
            f++;
        if (f == kInputs || w != width_ || h != height_) {
            Log("SetInputType: refused (%s %ux%u, output %ux%u)", f == kInputs ? "another format" : g_inputs[f].name, w,
                h, width_, height_);
            return MF_E_INVALIDMEDIATYPE;
        }
        Log("SetInputType: %s %ux%u%s", g_inputs[f].name, w, h, flags & MFT_SET_TYPE_TEST_ONLY ? " (test only)" : "");
        if (!(flags & MFT_SET_TYPE_TEST_ONLY)) {
            input_ = type;
            format_ = &g_inputs[f];
            source_stride_ = (INT32)MFGetAttributeUINT32(type, MF_MT_DEFAULT_STRIDE, w);
        }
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
        if (shutdown_)
            return MF_E_SHUTDOWN;
        if (message == MFT_MESSAGE_SET_D3D_MANAGER)
            return param ? E_NOTIMPL : S_OK;    /* pictures in system memory only */
        if (Locked())
            return MF_E_TRANSFORM_ASYNC_LOCKED;
        switch (message) {
        case MFT_MESSAGE_COMMAND_FLUSH:
            generation_++;                      /* the picture being encoded is dropped as well */
            for (const auto &j : jobs_)
                busy_[j.slot] = false;
            jobs_.clear();
            ready_.clear();
            wanted_ = 0;
            streaming_ = draining_ = false;
            key_ = true;
            break;
        case MFT_MESSAGE_NOTIFY_START_OF_STREAM:
            if (!input_ || !output_)
                return MF_E_TRANSFORM_TYPE_NOT_SET;
            draining_ = false;
            if (!streaming_) {
                streaming_ = true;
                wanted_ = 0;
                Ask();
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
        Job j;
        HRESULT hr;

        if (!sample)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        if (shutdown_)
            return MF_E_SHUTDOWN;
        if (Locked())
            return MF_E_TRANSFORM_ASYNC_LOCKED;
        if (!input_ || !output_)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (FAILED(failed_))
            return failed_;
        if (!wanted_)
            return MF_E_NOTACCEPTING;
        for (j.slot = 0; j.slot < kSlots && busy_[j.slot]; j.slot++)
            ;
        if (j.slot == kSlots)
            return MF_E_NOTACCEPTING;           /* after a flush, while the dropped picture is still encoded */
        if (!thread_) {
            thread_ = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, Thread, this, 0, nullptr));
            if (!thread_)
                return E_OUTOFMEMORY;
        }

        j.width = width_;
        j.height = height_;
        j.stride = (width_ + 15) & ~15u;
        j.profile = profile_;
        j.level = level_;
        RkBuffer *b = &source_[j.slot];
        const unsigned int size = j.stride * j.height * 3 / 2;
        if (b->size < size) {
            device_.Free(b);
            hr = device_.Alloc(size, b);
            if (FAILED(hr)) {
                Log("no buffer of %u bytes: 0x%08lx", size, (unsigned long)hr);
                return hr;
            }
        }
        hr = CopyPicture(sample, b->data, j);
        if (FAILED(hr)) {
            Log("the picture cannot be read: 0x%08lx", (unsigned long)hr);
            return hr;
        }
        j.has_time = SUCCEEDED(sample->GetSampleTime(&j.time));
        j.has_duration = SUCCEEDED(sample->GetSampleDuration(&j.duration));
        {
            ULONGLONG gop = value_[kGop] ? value_[kGop] : (ULONGLONG)(2 * fps_ + 0.5);

            j.idr = key_ || value_[kForceKey] || since_key_ >= gop ||
                    MFGetAttributeUINT32(sample, MFSampleExtension_Discontinuity, FALSE);
            value_[kForceKey] = 0;
            key_ = false;
            since_key_ = j.idr ? 1 : since_key_ + 1;
            j.rate = Rate(gop == 1);
        }
        j.rate_serial = rate_serial_;
        j.generation = generation_;
        wanted_--;
        busy_[j.slot] = true;
        jobs_.push_back(j);
        WakeConditionVariable(&wake_);
        return S_OK;
    }

    STDMETHODIMP ProcessOutput(DWORD, DWORD count, MFT_OUTPUT_DATA_BUFFER *buffers, DWORD *status) override
    {
        Lock l(&cs_);

        if (!buffers || !status || !count)
            return E_INVALIDARG;
        if (shutdown_)
            return MF_E_SHUTDOWN;
        if (Locked())
            return MF_E_TRANSFORM_ASYNC_LOCKED;
        *status = 0;
        if (ready_.empty())
            return E_UNEXPECTED;        /* no METransformHaveOutput was sent for this call */
        if (buffers[0].pSample)
            return E_INVALIDARG;        /* we provide them */
        buffers[0].pSample = ready_.front().Detach();
        buffers[0].dwStatus = 0;
        buffers[0].pEvents = nullptr;
        ready_.pop_front();
        Ask();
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
        HANDLE thread;

        {
            Lock l(&cs_);

            if (shutdown_)
                return S_OK;
            shutdown_ = true;
            jobs_.clear();
            ready_.clear();
            thread = thread_;
            thread_ = nullptr;
            WakeAllConditionVariable(&wake_);
        }
        if (thread) {                   /* at most one picture is still encoded */
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
        }
        device_.Close();
        Log("shut down after %u pictures, %u of them IDR, %u encoded twice, %.2f ms each in the encoder", done_, keys_,
            again_, done_ ? busy_us_ / 1000.0 / done_ : 0.0);
        return events_ ? events_->Shutdown() : S_OK;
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

    /* ICodecAPI */
    STDMETHODIMP IsSupported(const GUID *api) override
    {
        if (!api)
            return E_POINTER;
        return FindSetting(api) < 0 ? E_NOTIMPL : S_OK;
    }
    STDMETHODIMP IsModifiable(const GUID *api) override
    {
        if (!api)
            return E_POINTER;
        return FindSetting(api) < 0 ? E_NOTIMPL : S_OK;         /* from the next picture on */
    }
    STDMETHODIMP GetParameterRange(const GUID *api, VARIANT *low, VARIANT *high, VARIANT *step) override
    {
        int i;

        if (!api || !low || !high || !step)
            return E_POINTER;
        i = FindSetting(api);
        if (i < 0)
            return E_NOTIMPL;
        ToVariant(i, g_settings[i].low, low);
        ToVariant(i, g_settings[i].high, high);
        ToVariant(i, 1, step);
        return S_OK;
    }
    STDMETHODIMP GetParameterValues(const GUID *api, VARIANT **values, ULONG *count) override
    {
        ULONG n;
        int i;

        if (!api || !values || !count)
            return E_POINTER;
        *values = nullptr;
        *count = 0;
        i = FindSetting(api);
        if (i != kRateControl && i != kLowLatency && i != kBPictures && i != kForceKey)
            return E_NOTIMPL;           /* a range */
        n = (ULONG)(g_settings[i].high - g_settings[i].low + 1);
        *values = static_cast<VARIANT *>(CoTaskMemAlloc(n * sizeof(VARIANT)));
        if (!*values)
            return E_OUTOFMEMORY;
        for (ULONG k = 0; k < n; k++)
            ToVariant(i, g_settings[i].low + k, &(*values)[k]);
        *count = n;
        return S_OK;
    }
    STDMETHODIMP GetDefaultValue(const GUID *api, VARIANT *value) override
    {
        int i;

        if (!api || !value)
            return E_POINTER;
        i = FindSetting(api);
        if (i < 0)
            return E_NOTIMPL;
        ToVariant(i, g_settings[i].start, value);
        return S_OK;
    }
    STDMETHODIMP GetValue(const GUID *api, VARIANT *value) override
    {
        Lock l(&cs_);
        int i;

        if (!api || !value)
            return E_POINTER;
        i = FindSetting(api);
        if (i < 0)
            return E_NOTIMPL;
        ToVariant(i, i == kMeanBitRate && output_ ? MeanFor(width_, height_, fps_, type_bitrate_) : value_[i], value);
        return S_OK;
    }
    STDMETHODIMP SetValue(const GUID *api, VARIANT *value) override
    {
        Lock l(&cs_);
        ULONGLONG v = 0;
        int i;

        if (!api || !value)
            return E_POINTER;
        i = FindSetting(api);
        if (i < 0)
            return E_NOTIMPL;
        if (!FromVariant(value, &v)) {
            Log("SetValue %s: type %u refused", g_settings[i].name, value->vt);
            return E_INVALIDARG;
        }
        if (i == kQp)
            v &= 0xFFFF;                /* above it: the QP by picture type, which nobody has to set */
        if (v < g_settings[i].low || v > g_settings[i].high) {
            Log("SetValue %s = %llu refused", g_settings[i].name, v);
            return E_INVALIDARG;
        }
        if (value_[i] != v || !set_[i])
            Log("SetValue %s = %llu", g_settings[i].name, v);
        value_[i] = v;
        set_[i] = true;
        if (i != kForceKey && i != kGop)
            rate_serial_++;
        return S_OK;
    }
    STDMETHODIMP RegisterForEvent(const GUID *, LONG_PTR) override { return E_NOTIMPL; }
    STDMETHODIMP UnregisterForEvent(const GUID *) override { return E_NOTIMPL; }
    STDMETHODIMP SetAllDefaults() override
    {
        Lock l(&cs_);

        for (int i = 0; i < kSettings; i++) {
            value_[i] = g_settings[i].start;
            set_[i] = false;
        }
        rate_serial_++;
        return S_OK;
    }
    STDMETHODIMP SetValueWithNotify(const GUID *api, VARIANT *value, GUID **changed, ULONG *count) override
    {
        if (changed)
            *changed = nullptr;
        if (count)
            *count = 0;
        return SetValue(api, value);
    }
    STDMETHODIMP SetAllDefaultsWithNotify(GUID **changed, ULONG *count) override
    {
        if (changed)
            *changed = nullptr;
        if (count)
            *count = 0;
        return SetAllDefaults();
    }
    STDMETHODIMP GetAllSettings(IStream *) override { return E_NOTIMPL; }
    STDMETHODIMP SetAllSettings(IStream *) override { return E_NOTIMPL; }
    STDMETHODIMP SetAllSettingsWithNotify(IStream *, GUID **, ULONG *) override { return E_NOTIMPL; }

private:
    ~Encoder()
    {
        (void)Shutdown();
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

    /* ICodecAPI's rate, else the media type's, else a tenth of a bit per pixel */
    UINT32 MeanFor(UINT32 w, UINT32 h, double fps, UINT32 from_type) const
    {
        if (set_[kMeanBitRate])
            return (UINT32)value_[kMeanBitRate];
        return from_type ? from_type : (UINT32)std::min(w * h * fps * 0.1, 200e6);
    }

    RkRateConfig Rate(bool all_idr) const
    {
        const ULONG mode = (ULONG)value_[kRateControl];
        RkRateConfig c = {};

        c.mode = mode == eAVEncCommonRateControlMode_Quality ? RK_RATE_QP :
                 mode == eAVEncCommonRateControlMode_CBR || mode == eAVEncCommonRateControlMode_LowDelayVBR ?
                 RK_RATE_CBR : RK_RATE_VBR;
        /* quality 70 is QP 24, as in Microsoft's encoder; 100 is 13, 1 is 49 */
        c.qp = set_[kQp] ? (int)value_[kQp] : (int)(24.5 + (70 - (int)value_[kQuality]) * 0.36);
        c.width = width_;
        c.height = height_;
        c.fps = fps_;
        c.bitrate = MeanFor(width_, height_, fps_, type_bitrate_);
        if (mode == eAVEncCommonRateControlMode_PeakConstrainedVBR && set_[kMaxBitRate])
            c.peak = (unsigned int)value_[kMaxBitRate];
        if (set_[kBufferSize])
            c.buffer = (unsigned int)std::min<ULONGLONG>(value_[kBufferSize] * 8, 0xFFFFFFFF);
        c.low_latency = value_[kLowLatency] || mode == eAVEncCommonRateControlMode_LowDelayVBR;
        c.all_idr = all_idr;
        if (set_[kMinQp] || set_[kMaxQp]) {
            c.qp_min = set_[kMinQp] ? (int)value_[kMinQp] : 12;
            c.qp_max = std::max((int)value_[kMaxQp], 1);        /* 0, 0 means the default */
        }
        return c;
    }

    bool Locked() { return !MFGetAttributeUINT32(attributes_.Get(), MF_TRANSFORM_ASYNC_UNLOCK, FALSE); }

    /* As many pictures as there is room for */
    void Ask()
    {
        while (streaming_ && SUCCEEDED(failed_) &&
               wanted_ + jobs_.size() + (encoding_ ? 1 : 0) + ready_.size() < kSlots) {
            ComPtr<IMFMediaEvent> e;

            if (FAILED(MFCreateMediaEvent(METransformNeedInput, GUID_NULL, S_OK, nullptr, &e)) ||
                FAILED(e->SetUINT32(MF_EVENT_MFT_INPUT_STREAM_ID, 0)) || FAILED(events_->QueueEvent(e.Get())))
                return;
            wanted_++;
        }
    }

    void Drained()
    {
        ComPtr<IMFMediaEvent> e;

        if (!draining_ || !jobs_.empty() || encoding_ || !ready_.empty())
            return;
        draining_ = false;
        if (SUCCEEDED(MFCreateMediaEvent(METransformDrainComplete, GUID_NULL, S_OK, nullptr, &e)) &&
            SUCCEEDED(e->SetUINT32(MF_EVENT_MFT_INPUT_STREAM_ID, 0)))
            (void)events_->QueueEvent(e.Get());
    }

    /* A planar picture: the chroma planes have half the pitch and half the
     * lines of the luma, one after the other. */
    static HRESULT CopyPlanes(const InputFormat &f, const BYTE *from, LONG pitch, ULONGLONG lines, const Job &j,
                              ULONGLONG length, unsigned char *to)
    {
        const BYTE *chroma = from + (ULONGLONG)pitch * lines;
        const LONG half = pitch / 2;
        const ULONGLONG second = (ULONGLONG)half * (lines / 2);
        const BYTE *u = f.v_first ? chroma + second : chroma, *v = f.v_first ? chroma : chroma + second;
        const ULONGLONG chroma_bytes = f.planar ? second + (ULONGLONG)half * (j.height / 2 - 1) + j.width / 2 :
                                                  (ULONGLONG)pitch * (j.height / 2 - 1) + j.width;

        if (f.planar && ((pitch & 1) || (lines & 1)))
            return MF_E_INVALIDMEDIATYPE;
        if (pitch < (LONG)j.width || lines < j.height || (ULONGLONG)pitch * lines + chroma_bytes > length)
            return MF_E_BUFFERTOOSMALL;
        for (UINT32 y = 0; y < j.height; y++)
            memcpy(to + (size_t)y * j.stride, from + (size_t)y * pitch, j.width);
        to += (size_t)j.stride * j.height;
        for (UINT32 y = 0; y < j.height / 2; y++)
            if (f.planar)
                Interleave(u + (size_t)y * half, v + (size_t)y * half, to + (size_t)y * j.stride, j.width / 2);
            else
                memcpy(to + (size_t)y * j.stride, chroma + (size_t)y * pitch, j.width);
        return S_OK;
    }

    HRESULT CopyPicture(IMFSample *sample, unsigned char *to, const Job &j)
    {
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMF2DBuffer2> two;
        BYTE *p = nullptr, *start = nullptr;
        DWORD count = 0, length = 0;
        LONG pitch = 0;
        HRESULT hr = sample->GetBufferCount(&count);

        if (SUCCEEDED(hr))
            hr = count == 1 ? sample->GetBufferByIndex(0, &buffer) : sample->ConvertToContiguousBuffer(&buffer);
        if (FAILED(hr))
            return hr;
        if (SUCCEEDED(buffer.As(&two)) &&
            SUCCEEDED(two->Lock2DSize(MF2DBuffer_LockFlags_Read, &p, &pitch, &start, &length))) {
            /* a surface may have more lines than the picture; chroma is after all of them */
            ULONGLONG lines = pitch > 0 ? (ULONGLONG)length * 2 / 3 / pitch : 0;

            if (lines < j.height || lines > j.height + 64)
                lines = j.height;
            hr = pitch > 0 ? CopyPlanes(*format_, p, pitch, lines, j, length - (ULONGLONG)(p - start), to) :
                             MF_E_INVALIDMEDIATYPE;
            (void)two->Unlock2D();
            return hr;
        }
        hr = buffer->Lock(&p, nullptr, &length);
        if (FAILED(hr))
            return hr;
        {
            const ULONGLONG aligned = (j.height + 15) & ~15u;
            ULONGLONG lines = j.height;

            pitch = source_stride_;
            if (pitch < (LONG)j.width || (ULONGLONG)pitch * j.height * 3 / 2 > length)
                pitch = (LONG)j.width;
            if ((ULONGLONG)pitch * aligned * 3 / 2 == length)
                lines = aligned;
            hr = CopyPlanes(*format_, p, pitch, lines, j, length, to);
        }
        (void)buffer->Unlock();
        return hr;
    }

    /* ------------------------------------------------- encoder thread */

    static unsigned __stdcall Thread(void *me)
    {
        static_cast<Encoder *>(me)->Work();
        return 0;
    }

    void Work()
    {
        Lock l(&cs_);

        while (!shutdown_) {
            ComPtr<IMFSample> out;
            Job j;
            HRESULT hr;

            if (jobs_.empty()) {
                SleepConditionVariableCS(&wake_, &cs_, INFINITE);
                continue;
            }
            j = jobs_.front();
            jobs_.pop_front();
            encoding_ = true;
            LeaveCriticalSection(&cs_);
            hr = EncodeOne(j, &out);
            EnterCriticalSection(&cs_);
            encoding_ = false;
            busy_[j.slot] = false;
            if (shutdown_)
                break;
            if (j.generation == generation_) {
                if (SUCCEEDED(hr)) {
                    ready_.push_back(out);
                    hr = events_->QueueEventParamVar(METransformHaveOutput, GUID_NULL, S_OK, nullptr);
                }
                if (FAILED(hr)) {
                    Log("encoding failed: 0x%08lx", (unsigned long)hr);
                    failed_ = hr;
                    (void)events_->QueueEventParamVar(MEError, GUID_NULL, hr, nullptr);
                }
            }
            Ask();
            Drained();
        }
    }

    HRESULT EncodeOne(const Job &j, IMFSample **sample)
    {
        const unsigned int room = j.width * j.height * 3 / 2 + 0x10000;
        RKVENC_ENCODE_IN in = {};
        RKVENC_ENCODE_OUT out;
        RkRatePicture pic;
        bool idr = j.idr, redo = false, second_try = false;
        HRESULT hr;

        if (bitstream_.size < room) {
            device_.Free(&bitstream_);
            hr = device_.Alloc(room, &bitstream_);
            if (FAILED(hr))
                return hr;
        }
        if (!rate_valid_ || rate_used_ != j.rate_serial) {
            rk_rate_config(&rate_, &j.rate, !rate_valid_);
            rate_valid_ = true;
            rate_used_ = j.rate_serial;
        }
        in.source = source_[j.slot].handle;
        in.bitstream = bitstream_.handle;
        in.width = j.width;
        in.height = j.height;
        in.stride = j.stride;
        in.profile_idc = j.profile;
        in.level_idc = j.level;
        rk_rate_start(&rate_, idr, &pic);
        for (;;) {
            in.flags = redo ? RKVENC_FLAG_REDO : idr ? RKVENC_FLAG_IDR : 0;
            in.qp = pic.qp;
            in.qp_range = pic.qp_range;
            in.qp_min = pic.qp_min;
            in.qp_max = pic.qp_max;
            in.target_bits = pic.target_bits;
            hr = device_.Encode(in, &out);
            if (FAILED(hr))
                return hr;
            if (out.result != RKVENC_OK) {
                Log("picture %u: result %u, detail 0x%x, irq 0x%x, reset %u", done_, out.result, out.detail, out.irq,
                    out.reset);
                /* the driver has reset the encoder: once more, without the lost reference */
                if (out.result == RKVENC_BAD_PARAMETERS || out.result == RKVENC_NOT_READY || second_try)
                    return MF_E_HW_MFT_FAILED_START_STREAMING;
                second_try = idr = true;
                redo = false;
                rk_rate_start(&rate_, idr, &pic);
                continue;
            }
            busy_us_ += out.elapsed_us;
            if (!rk_rate_done(&rate_, 8 * (out.header_bytes + out.slice_bytes), (double)out.qp_sum / out.qp_blocks, &pic))
                break;
            redo = true;
            again_++;
        }
        done_++;
        keys_ += out.idr ? 1 : 0;
        if (done_ == 1 || done_ % 300 == 0)
            Log("picture %u: %s, %u bytes, QP %u, %u us", done_, out.idr ? "IDR" : "P", out.slice_bytes, in.qp,
                out.elapsed_us);
        return MakeSample(j, out, (double)out.qp_sum / out.qp_blocks, sample);
    }

    HRESULT MakeSample(const Job &j, const RKVENC_ENCODE_OUT &out, double qp, IMFSample **sample)
    {
        const DWORD n = out.header_bytes + out.slice_bytes;
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> s;
        BYTE *p = nullptr;
        HRESULT hr = MFCreateMemoryBuffer(n, &buffer);

        if (SUCCEEDED(hr))
            hr = buffer->Lock(&p, nullptr, nullptr);
        if (SUCCEEDED(hr)) {
            memcpy(p, out.headers, out.header_bytes);
            memcpy(p + out.header_bytes, bitstream_.data, out.slice_bytes);
            hr = buffer->Unlock();
        }
        if (SUCCEEDED(hr))
            hr = buffer->SetCurrentLength(n);
        if (SUCCEEDED(hr))
            hr = MFCreateSample(&s);
        if (SUCCEEDED(hr))
            hr = s->AddBuffer(buffer.Get());
        if (SUCCEEDED(hr))
            hr = s->SetUINT32(MFSampleExtension_CleanPoint, out.idr ? TRUE : FALSE);
        if (SUCCEEDED(hr))
            hr = s->SetUINT32(MFSampleExtension_VideoEncodePictureType,
                              out.idr ? eAVEncH264PictureType_IDR : eAVEncH264PictureType_P);
        if (SUCCEEDED(hr))
            hr = s->SetUINT64(MFSampleExtension_VideoEncodeQP, (UINT64)(qp + 0.5));
        if (SUCCEEDED(hr) && j.has_time) {
            hr = s->SetSampleTime(j.time);
            if (SUCCEEDED(hr))
                hr = s->SetUINT64(MFSampleExtension_DecodeTimestamp, (UINT64)j.time);
        }
        if (SUCCEEDED(hr) && j.has_duration)
            hr = s->SetSampleDuration(j.duration);
        return SUCCEEDED(hr) ? s.CopyTo(sample) : hr;
    }

    const Codec &codec_;
    LONG refs_ = 1;
    RkDevice device_;
    ComPtr<IMFMediaEventQueue> events_;
    ComPtr<IMFAttributes> attributes_;

    /* cs_ */
    CRITICAL_SECTION cs_;
    CONDITION_VARIABLE wake_;
    HANDLE thread_ = nullptr;
    ComPtr<IMFMediaType> input_, output_;
    ULONGLONG value_[kSettings] = {};
    bool set_[kSettings] = {};
    UINT32 width_ = 0, height_ = 0, num_ = 0, den_ = 0, profile_ = 0, level_ = 0, type_bitrate_ = 0;
    const InputFormat *format_ = &g_inputs[0];
    INT32 source_stride_ = 0;
    double fps_ = 30;
    UINT32 rate_serial_ = 0, generation_ = 0;
    ULONGLONG since_key_ = 0;
    bool key_ = true;                           /* the next picture starts over */
    bool streaming_ = false, draining_ = false, encoding_ = false, shutdown_ = false;
    HRESULT failed_ = S_OK;
    size_t wanted_ = 0;
    std::deque<Job> jobs_;
    std::deque<ComPtr<IMFSample>> ready_;
    RkBuffer source_[kSlots];
    bool busy_[kSlots] = {};

    /* the encoder thread */
    RkBuffer bitstream_;
    RkRate rate_ = {};
    bool rate_valid_ = false;
    UINT32 rate_used_ = 0;
    unsigned int done_ = 0, keys_ = 0, again_ = 0;
    unsigned long long busy_us_ = 0;
};

/* ------------------------------------------------------- COM and setup */

class Factory final : public IClassFactory {
public:
    explicit Factory(const Codec &codec) : codec_(codec) {}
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
        e = new (std::nothrow) Encoder(codec_);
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

private:
    const Codec &codec_;
};

static Factory g_factories[] = { Factory(g_codecs[0]), Factory(g_codecs[1]) };

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    for (size_t i = 0; i < sizeof(g_codecs) / sizeof(g_codecs[0]); i++)
        if (clsid == *g_codecs[i].clsid) {
            Log("DllGetClassObject: %s, %ls", g_codecs[i].text, GetCommandLineW());
            return g_factories[i].QueryInterface(iid, out);
        }
    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllCanUnloadNow()
{
    return g_objects ? S_FALSE : S_OK;
}

static HRESULT SetText(const wchar_t *key, const wchar_t *name, const wchar_t *text)
{
    return HRESULT_FROM_WIN32((DWORD)RegSetKeyValueW(HKEY_LOCAL_MACHINE, key, name, REG_SZ, text,
                                                     (DWORD)((wcslen(text) + 1) * sizeof(wchar_t))));
}

static HRESULT Unregister(const Codec &c)
{
    HRESULT hr = MFTUnregister(*c.clsid);
    LSTATUS s = RegDeleteTreeW(HKEY_LOCAL_MACHINE, c.key);

    if (s != ERROR_SUCCESS && s != ERROR_FILE_NOT_FOUND)
        return HRESULT_FROM_WIN32((DWORD)s);
    return hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? S_OK : hr;
}

static HRESULT Register(const Codec &c)
{
    MFT_REGISTER_TYPE_INFO in[kInputs];
    MFT_REGISTER_TYPE_INFO out = { MFMediaType_Video, *c.subtype };
    ComPtr<IMFAttributes> a;
    wchar_t path[MAX_PATH], name[64], server[200];
    DWORD n = GetModuleFileNameW(g_dll, path, MAX_PATH);
    HRESULT hr;

    if (!n || n >= MAX_PATH)
        return E_FAIL;
    for (DWORD i = 0; i < kInputs; i++) {
        in[i].guidMajorType = MFMediaType_Video;
        in[i].guidSubtype = *g_inputs[i].id;
    }
    swprintf(name, sizeof(name) / sizeof(name[0]), L"%ls", c.name);
    swprintf(server, sizeof(server) / sizeof(server[0]), L"%ls\\InprocServer32", c.key);
    hr = SetText(c.key, nullptr, c.name);
    if (SUCCEEDED(hr))
        hr = SetText(server, nullptr, path);
    if (SUCCEEDED(hr))
        hr = SetText(server, L"ThreadingModel", L"Both");
    if (SUCCEEDED(hr))
        hr = MFCreateAttributes(&a, 2);
    if (SUCCEEDED(hr))
        hr = a->SetString(MFT_ENUM_HARDWARE_URL_Attribute, c.url);
    if (SUCCEEDED(hr))
        hr = a->SetString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, RKM_VENDOR);
    if (SUCCEEDED(hr))
        hr = MFTRegister(*c.clsid, MFT_CATEGORY_VIDEO_ENCODER, name, MFT_ENUM_FLAG_HARDWARE, kInputs, in,
                         1, &out, a.Get());
    if (FAILED(hr))
        (void)Unregister(c);
    return hr;
}

/* which: h264, hevc, or empty for both */
STDAPI DllInstall(BOOL install, PCWSTR which)
{
    HRESULT result = E_INVALIDARG;

    for (const auto &c : g_codecs) {
        HRESULT hr;

        if (which && *which && wcscmp(which, c.option))
            continue;
        hr = install ? Register(c) : Unregister(c);
        if (result == E_INVALIDARG || FAILED(hr))
            result = hr;
    }
    return result;
}

STDAPI DllUnregisterServer()
{
    return DllInstall(FALSE, nullptr);
}

STDAPI DllRegisterServer()
{
    HRESULT hr = DllInstall(TRUE, nullptr);

    if (FAILED(hr))
        (void)DllInstall(FALSE, nullptr);
    return hr;
}

BOOL WINAPI DllMain(HINSTANCE dll, DWORD reason, void *)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_dll = dll;
        LogStart();
        DisableThreadLibraryCalls(dll);
    }
    return TRUE;
}
