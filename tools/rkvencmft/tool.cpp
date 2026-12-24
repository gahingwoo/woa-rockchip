/*
 * tool.cpp - rkvencmft-tool.exe: installs the encoder MFT and tries it
 *
 *   rkvencmft-tool register          copy rkvencmft.dll to Program Files and register both encoders
 *   rkvencmft-tool unregister [hevc] undo that; hevc: only take the HEVC encoder out again
 *   rkvencmft-tool list              the H.264 and HEVC encoders Media Foundation returns, in its order
 *   rkvencmft-tool test              the rules of both encoders, with short recordings
 *   rkvencmft-tool encode OUT.h264 [--size WxH] [--count N] [--fps N] [--bitrate KBIT] [--gop N]
 *                  [--profile 66|77|100] [--quality N] [--cbr] [--low-latency]
 *                  [--input nv12|iyuv|i420|yv12] [--2d] [--hevc] [--save-source OUT.nv12]
 *   rkvencmft-tool record OUT.mp4 [hevc]    let the MP4 writer of Windows choose the encoder
 *   rkvencmft-tool log on|off|show   what programs ask of the encoder
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <initguid.h>
#include <cguid.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <strmif.h>
#include <codecapi.h>
#include <sddl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "rkvencmft.h"

using Microsoft::WRL::ComPtr;

#ifdef __MINGW32__      /* not in these headers yet; only used for a compile check */
DEFINE_GUID(MFT_ENUM_ADAPTER_LUID, 0x1d39518c, 0xe220, 0x4da8, 0xa0, 0x7f, 0xba, 0x17, 0x25, 0x52, 0xd6, 0xb1);
__CRT_UUID_DECL(ICodecAPI, 0x901db4c7, 0x31ce, 0x41a2, 0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda)
#endif

/* The logs come from sandboxed processes too: Everyone, restricted tokens
 * and app containers may write there, from low integrity upwards. */
#define LOG_SDDL L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;GRGWGX;;;WD)(A;OICI;GRGWGX;;;RC)(A;OICI;GRGWGX;;;AC)" \
                 L"S:(ML;OICI;NW;;;LW)"

static int Fail(const char *what, HRESULT hr)
{
    printf("FAIL: %s, 0x%08lx\n", what, (unsigned long)hr);
    return 1;
}

static HRESULT LastError()
{
    return HRESULT_FROM_WIN32(GetLastError());
}

static std::wstring Folder(const wchar_t *variable)
{
    wchar_t dir[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(variable, dir, MAX_PATH);

    if (!n || n >= MAX_PATH)
        return L"";
    return std::wstring(dir) + L"\\" + RKM_FOLDER;
}

/* ------------------------------------------------ register, unregister */

static HRESULT CallDll(const std::wstring &dll, const char *entry)
{
    HMODULE m = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    HRESULT hr;

    if (!m)
        return LastError();
    auto f = reinterpret_cast<HRESULT(STDAPICALLTYPE *)()>(reinterpret_cast<void *>(GetProcAddress(m, entry)));
    hr = f ? f() : LastError();
    FreeLibrary(m);
    return hr;
}

/* A program may have the DLL loaded. It can be renamed then, but not replaced. */
static bool SetAside(const std::wstring &dll)
{
    std::wstring old = dll + L".old";

    if (!MoveFileExW(dll.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING))
        return false;
    if (!DeleteFileW(old.c_str()))
        MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    return true;
}

static int Register()
{
    std::wstring dir = Folder(L"ProgramW6432"), dll = dir + L"\\" + RKM_DLL, source;
    wchar_t exe[MAX_PATH];
    HRESULT hr;

    if (dir.empty() || !GetModuleFileNameW(nullptr, exe, MAX_PATH))
        return Fail("folders", E_UNEXPECTED);
    exe[MAX_PATH - 1] = 0;
    source = exe;
    source = source.substr(0, source.find_last_of(L'\\') + 1) + RKM_DLL;
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return Fail("make the program folder (run as administrator)", LastError());
    if (!CopyFileW(source.c_str(), dll.c_str(), FALSE) &&
        !(SetAside(dll) && CopyFileW(source.c_str(), dll.c_str(), FALSE)))
        return Fail("copy rkvencmft.dll (is it next to this program?)", LastError());
    hr = CallDll(dll, "DllRegisterServer");
    if (FAILED(hr))
        return Fail("register", hr);
    printf("registered: %ls\n", dll.c_str());
    return 0;
}

static std::vector<std::wstring> LogFiles()
{
    std::vector<std::wstring> files;
    std::wstring dir = Folder(L"ProgramData");
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW((dir + L"\\*.log").c_str(), &d);

    if (h == INVALID_HANDLE_VALUE)
        return files;
    do
        files.push_back(dir + L"\\" + d.cFileName);
    while (FindNextFileW(h, &d));
    FindClose(h);
    return files;
}

static int LogOff()
{
    for (const auto &f : LogFiles())
        DeleteFileW(f.c_str());
    RemoveDirectoryW(Folder(L"ProgramData").c_str());
    return 0;
}

static int LogOn()
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, FALSE };
    std::wstring dir = Folder(L"ProgramData");
    BOOL made;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(LOG_SDDL, SDDL_REVISION_1, &sa.lpSecurityDescriptor,
                                                              nullptr))
        return Fail("log folder rights", LastError());
    made = CreateDirectoryW(dir.c_str(), &sa) || GetLastError() == ERROR_ALREADY_EXISTS;
    LocalFree(sa.lpSecurityDescriptor);
    if (!made)
        return Fail("make the log folder (run as administrator)", LastError());
    printf("programs started from now on log to %ls\n", dir.c_str());
    return 0;
}

static int LogShow()
{
    std::vector<std::wstring> files = LogFiles();

    if (files.empty())
        printf("no log: it is off, or no program has loaded the encoder since\n");
    for (const auto &name : files) {
        FILE *f = _wfopen(name.c_str(), L"rb");
        char text[1024];
        size_t n;

        printf("== %ls\n", name.c_str());
        if (!f)
            continue;
        while ((n = fread(text, 1, sizeof(text), f)) > 0)
            fwrite(text, 1, n, stdout);
        fclose(f);
        printf("\n");
    }
    return 0;
}

/* One of the two encoders; the DLL stays for the other one. */
static int UnregisterOne(const wchar_t *which)
{
    std::wstring dll = Folder(L"ProgramW6432") + L"\\" + RKM_DLL;
    HMODULE m = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    HRESULT hr;

    if (!m)
        return Fail("load the registered DLL", LastError());
    auto f = reinterpret_cast<HRESULT(STDAPICALLTYPE *)(BOOL, PCWSTR)>(
        reinterpret_cast<void *>(GetProcAddress(m, "DllInstall")));
    hr = f ? f(FALSE, which) : LastError();
    FreeLibrary(m);
    if (FAILED(hr))
        return Fail("unregister (run as administrator)", hr);
    printf("%ls unregistered\n", which);
    return 0;
}

static int Unregister()
{
    std::wstring dir = Folder(L"ProgramW6432"), dll = dir + L"\\" + RKM_DLL;
    HRESULT hr;

    LogOff();
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        printf("nothing to remove\n");
        return 0;
    }
    hr = CallDll(dll, "DllUnregisterServer");
    if (FAILED(hr))
        return Fail("unregister (run as administrator)", hr);
    DeleteFileW((dll + L".old").c_str());
    if (!DeleteFileW(dll.c_str())) {
        /* a program still has it loaded */
        MoveFileExW(dll.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        printf("unregistered; the DLL is in use and goes away at the next restart\n");
    } else {
        if (!RemoveDirectoryW(dir.c_str()))
            MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);     /* an old DLL still in use */
        printf("unregistered\n");
    }
    return 0;
}

/* ----------------------------------------------------------- searching */

static std::wstring Text(IMFAttributes *a, const GUID &key)
{
    wchar_t *s = nullptr;
    UINT32 n = 0;
    std::wstring text;

    if (SUCCEEDED(a->GetAllocatedString(key, &s, &n)))
        text = s;
    CoTaskMemFree(s);
    return text;
}

typedef HRESULT(STDAPICALLTYPE *ENUM2)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO *, const MFT_REGISTER_TYPE_INFO *,
                                       IMFAttributes *, IMFActivate ***, UINT32 *);

/* Prints what a search returns. True when our encoder is in it. */
static bool Search(const char *what, const LUID *adapter, UINT32 flags, bool hevc)
{
    MFT_REGISTER_TYPE_INFO in = { MFMediaType_Video, MFVideoFormat_NV12 };
    MFT_REGISTER_TYPE_INFO out = { MFMediaType_Video, hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264 };
    IMFActivate **list = nullptr;
    ComPtr<IMFAttributes> a;
    UINT32 count = 0;
    bool ours = false;
    HRESULT hr = S_OK;

    if (adapter) {
        auto enum2 = reinterpret_cast<ENUM2>(
            reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"mfplat.dll"), "MFTEnum2")));

        hr = enum2 ? MFCreateAttributes(&a, 1) : E_NOTIMPL;
        if (SUCCEEDED(hr))
            hr = a->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8 *>(adapter), sizeof(*adapter));
        if (SUCCEEDED(hr))
            hr = enum2(MFT_CATEGORY_VIDEO_ENCODER, flags, &in, &out, a.Get(), &list, &count);
    } else {
        hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, &in, &out, &list, &count);
    }
    printf("%s, %s: 0x%08lx, %u encoder(s)\n", hevc ? "HEVC" : "H.264", what, (unsigned long)hr, count);
    if (FAILED(hr))
        return false;
    for (UINT32 i = 0; i < count; i++) {
        std::wstring name = Text(list[i], MFT_FRIENDLY_NAME_Attribute), url = Text(list[i], MFT_ENUM_HARDWARE_URL_Attribute);

        ours |= url == (hevc ? RKM_HEVC_URL : RKM_URL);
        printf("  %c %ls  [%ls] %ls\n", url == (hevc ? RKM_HEVC_URL : RKM_URL) ? '*' : ' ', name.c_str(),
               Text(list[i], MFT_ENUM_HARDWARE_VENDOR_ID_Attribute).c_str(), url.empty() ? L"software" : L"hardware");
        list[i]->Release();
    }
    CoTaskMemFree(list);
    return ours;
}

static int List()
{
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> adapter;
    HRESULT hr;

    for (bool hevc : { false, true }) {
        Search("every kind, in the order programs see", nullptr,
               MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
               hevc);
        Search("hardware", nullptr, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, hevc);
    }
    hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr))
        return Fail("CreateDXGIFactory1", hr);
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 d;
        char what[300];

        if (SUCCEEDED(adapter->GetDesc1(&d))) {
            snprintf(what, sizeof(what), "hardware, for \"%ls\"", d.Description);
            for (bool hevc : { false, true })
                Search(what, &d.AdapterLuid, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, hevc);
        }
        adapter.Reset();
    }
    return 0;
}

/* ------------------------------------------------------------ encoding */

static const struct {
    const wchar_t *name;
    const GUID *id;
} g_inputs[] = {        /* in the order the encoder offers them */
    { L"nv12", &MFVideoFormat_NV12 },
    { L"iyuv", &MFVideoFormat_IYUV },
    { L"i420", &MFVideoFormat_I420 },
    { L"yv12", &MFVideoFormat_YV12 },
};

struct Options {
    UINT32 width = 1280, height = 720, count = 60, fps = 30, kbit = 4000, gop = 0, profile = 100, quality = 0;
    bool cbr = false, low_latency = false;
    const wchar_t *out = nullptr, *source = nullptr;
    /* the tests: at this picture, 0 is never */
    UINT32 force_key = 0, flush = 0, restart = 0, stop = 0;
    bool two_d = false;                 /* every other picture in a 2D buffer with a pitch of its own */
    const GUID *input = &MFVideoFormat_NV12;
    bool hevc = false;                  /* profile is not used then */

    const GUID &Coded() const { return hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264; }
};

struct Result {
    UINT32 given = 0, taken = 0;
    unsigned long long bytes = 0;
    std::vector<UINT32> keys;
    double seconds = 0;
};

#define TRY(x)                          \
    do {                                \
        hr = (x);                       \
        if (FAILED(hr))                 \
            return Fail(#x, hr);        \
    } while (0)

/* Bars that scroll, a ramp, noise that stays, and a square that falls. */
static void Draw(const Options &o, UINT32 n, std::vector<BYTE> *p)
{
    const UINT32 w = o.width, h = o.height, side = h / 4, top = (4 * n) % (h - side), left = w / 3 + n % 64;

    p->resize((size_t)w * h * 3 / 2);
    BYTE *y = p->data(), *c = y + (size_t)w * h;
    for (UINT32 r = 0; r < h; r++)
        for (UINT32 x = 0; x < w; x++) {
            UINT32 v = r < h / 2 ? 40 + ((x + 5 * n) * 8 / w % 8) * 24 : r < h * 3 / 4 ? 16 + x * 219 / w :
                       64 + ((x * 7919 + r * 104729) >> 3) % 64;

            if (r >= top && r < top + side && x >= left && x < left + side)
                v = 200;
            y[(size_t)r * w + x] = (BYTE)v;
        }
    for (UINT32 r = 0; r < h / 2; r++)
        for (UINT32 x = 0; x < w / 2; x++) {
            c[(size_t)r * w + 2 * x] = (BYTE)(r < h / 4 ? 90 + ((2 * x + 5 * n) * 8 / w % 8) * 10 : 128);
            c[(size_t)r * w + 2 * x + 1] = (BYTE)(r < h / 4 ? 170 - ((2 * x + 5 * n) * 8 / w % 8) * 10 : 128);
        }
}

static LONGLONG Time(const Options &o, UINT32 n)
{
    return 10000000LL * n / o.fps;
}

/* The NV12 picture p in the input format of o, without gaps */
static void Store(const Options &o, const std::vector<BYTE> &p, BYTE *to)
{
    const size_t luma = (size_t)o.width * o.height, chroma = luma / 4;
    BYTE *u = to + luma, *v = u + chroma;

    if (*o.input == MFVideoFormat_NV12) {
        memcpy(to, p.data(), p.size());
        return;
    }
    if (*o.input == MFVideoFormat_YV12)
        std::swap(u, v);
    memcpy(to, p.data(), luma);
    for (size_t i = 0; i < chroma; i++) {
        u[i] = p[luma + 2 * i];
        v[i] = p[luma + 2 * i + 1];
    }
}

static HRESULT MakeSample(const Options &o, UINT32 n, const std::vector<BYTE> &p, IMFSample **out)
{
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMF2DBuffer> two;
    ComPtr<IMFSample> sample;
    BYTE *to = nullptr;
    HRESULT hr;

    if (o.two_d && (n & 1)) {
        std::vector<BYTE> packed(p.size());

        /* Media Foundation lays the planes out, so this does not share a mistake with the encoder */
        Store(o, p, packed.data());
        hr = MFCreate2DMediaBuffer(o.width, o.height, o.input->Data1, FALSE, &buffer);
        if (SUCCEEDED(hr))
            hr = buffer.As(&two);
        if (SUCCEEDED(hr))
            hr = two->ContiguousCopyFrom(packed.data(), (DWORD)packed.size());
        if (FAILED(hr))
            return hr;
    } else {
        hr = MFCreateMemoryBuffer((DWORD)p.size(), &buffer);
        if (SUCCEEDED(hr))
            hr = buffer->Lock(&to, nullptr, nullptr);
        if (FAILED(hr))
            return hr;
        Store(o, p, to);
        buffer->Unlock();
        buffer->SetCurrentLength((DWORD)p.size());
    }
    hr = MFCreateSample(&sample);
    if (SUCCEEDED(hr))
        hr = sample->AddBuffer(buffer.Get());
    if (SUCCEEDED(hr))
        hr = sample->SetSampleTime(Time(o, n));
    if (SUCCEEDED(hr))
        hr = sample->SetSampleDuration(10000000LL / o.fps);
    return SUCCEEDED(hr) ? sample.CopyTo(out) : hr;
}

static HRESULT MakeType(const Options &o, const GUID &subtype, IMFMediaType **out)
{
    ComPtr<IMFMediaType> t;
    HRESULT hr = MFCreateMediaType(&t);

    if (SUCCEEDED(hr))
        hr = t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr))
        hr = t->SetGUID(MF_MT_SUBTYPE, subtype);
    if (SUCCEEDED(hr))
        hr = t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr))
        hr = MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, o.width, o.height);
    if (SUCCEEDED(hr))
        hr = MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, o.fps, 1);
    if (SUCCEEDED(hr))
        hr = MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr) && (subtype == MFVideoFormat_H264 || subtype == MFVideoFormat_HEVC)) {
        hr = t->SetUINT32(MF_MT_AVG_BITRATE, o.kbit * 1000);
        if (SUCCEEDED(hr))
            hr = t->SetUINT32(MF_MT_MPEG2_PROFILE, subtype == MFVideoFormat_HEVC ? 1 : o.profile);
    }
    return SUCCEEDED(hr) ? t.CopyTo(out) : hr;
}

static HRESULT SetCodec(ICodecAPI *api, const GUID &key, ULONG value, VARTYPE type = VT_UI4)
{
    VARIANT v;

    VariantInit(&v);
    v.vt = type;
    if (type == VT_BOOL)
        v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    else
        v.ulVal = value;
    return api->SetValue(&key, &v);
}

static HRESULT Create(bool hevc, IMFTransform **mft)
{
    ComPtr<IMFAttributes> a;
    HRESULT hr = CoCreateInstance(hevc ? CLSID_RkHevcEncoder : CLSID_RkVideoEncoder, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(mft));

    if (SUCCEEDED(hr))
        hr = (*mft)->GetAttributes(&a);
    if (SUCCEEDED(hr))
        hr = a->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
    return hr;
}

static HRESULT Stop(IMFTransform *mft)
{
    ComPtr<IMFShutdown> s;
    HRESULT hr = mft->QueryInterface(IID_PPV_ARGS(&s));

    return SUCCEEDED(hr) ? s->Shutdown() : hr;
}

/* 0 when every picture came back, in order and with its time. */
static int Encode(const Options &o, Result *r)
{
    ComPtr<IMFTransform> mft;
    ComPtr<ICodecAPI> api;
    ComPtr<IMFMediaEventGenerator> events;
    ComPtr<IMFMediaType> in, out;
    std::vector<BYTE> picture;
    std::vector<UINT32> expected;       /* the pictures that must still come out */
    LARGE_INTEGER t0, t1, freq;
    FILE *f = nullptr, *source = nullptr;
    bool drained = false, finished = false, flushed = false, restarted = false;
    HRESULT hr;

    *r = Result();
    TRY(Create(o.hevc, &mft));
    TRY(mft.As(&api));
    if (o.quality) {
        TRY(SetCodec(api.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality));
        TRY(SetCodec(api.Get(), CODECAPI_AVEncCommonQuality, o.quality));
    } else {
        TRY(SetCodec(api.Get(), CODECAPI_AVEncCommonRateControlMode,
                     o.cbr ? eAVEncCommonRateControlMode_CBR : eAVEncCommonRateControlMode_UnconstrainedVBR));
        TRY(SetCodec(api.Get(), CODECAPI_AVEncCommonMeanBitRate, o.kbit * 1000));
    }
    TRY(SetCodec(api.Get(), CODECAPI_AVEncMPVGOPSize, o.gop));
    TRY(SetCodec(api.Get(), CODECAPI_AVLowLatencyMode, o.low_latency, VT_BOOL));
    TRY(MakeType(o, o.Coded(), &out));
    TRY(MakeType(o, *o.input, &in));
    TRY(mft->SetOutputType(0, out.Get(), 0));
    TRY(mft->SetInputType(0, in.Get(), 0));
    TRY(mft.As(&events));
    if (o.out && !(f = _wfopen(o.out, L"wb")))
        return Fail("write the output", E_ACCESSDENIED);
    if (o.source && !(source = _wfopen(o.source, L"wb")))
        return Fail("write the source", E_ACCESSDENIED);
    TRY(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
    TRY(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    while (!finished) {
        ComPtr<IMFMediaEvent> e;
        MediaEventType type = MEUnknown;
        HRESULT status = S_OK;

        /* a lost event must not hang the test */
        for (int wait = 0;; wait++) {
            hr = events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &e);
            if (hr != MF_E_NO_EVENTS_AVAILABLE)
                break;
            if (wait == 10000) {
                printf("FAIL: no event for ten seconds, %u pictures in, %u out\n", r->given, r->taken);
                return 1;
            }
            Sleep(1);
        }
        if (FAILED(hr))
            return Fail("GetEvent", hr);
        TRY(e->GetType(&type));
        TRY(e->GetStatus(&status));
        if (type == MEError || FAILED(status))
            return Fail("the encoder reports an error", status);
        if (type == METransformNeedInput) {
            ComPtr<IMFSample> s;

            if (drained)
                continue;               /* asked before the drain */
            if (o.stop && r->given == o.stop)
                break;                  /* and shut down with pictures inside */
            if (o.flush && r->given == o.flush && !flushed) {
                flushed = true;
                TRY(mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0));
                expected.clear();
                TRY(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
                /* events from before the flush are still in the queue */
                while (events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &e) == S_OK)
                    ;
                TRY(mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0));
                TRY(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
                continue;
            }
            if (r->given == o.count || (o.restart && r->given == o.restart && !restarted)) {
                restarted = drained = true;
                TRY(mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0));
                continue;
            }
            if (o.force_key && r->given == o.force_key)
                TRY(SetCodec(api.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1));
            Draw(o, r->given, &picture);
            TRY(MakeSample(o, r->given, picture, &s));
            hr = mft->ProcessInput(0, s.Get(), 0);
            if (hr == MF_E_NOTACCEPTING && flushed)
                continue;               /* the event was from before the second flush */
            if (FAILED(hr))
                return Fail("ProcessInput", hr);
            if (source)
                fwrite(picture.data(), 1, picture.size(), source);
            expected.push_back(r->given++);
        } else if (type == METransformHaveOutput) {
            MFT_OUTPUT_DATA_BUFFER d = {};
            ComPtr<IMFSample> s;
            ComPtr<IMFMediaBuffer> b;
            LONGLONG time = -1;
            DWORD flags = 0, n = 0;
            BYTE *p = nullptr;

            TRY(mft->ProcessOutput(0, 1, &d, &flags));
            s.Attach(d.pSample);
            TRY(s->GetSampleTime(&time));
            if (expected.empty() || time != Time(o, expected[0])) {
                printf("FAIL: picture %u has the wrong time\n", r->taken);
                return 1;
            }
            if (MFGetAttributeUINT32(s.Get(), MFSampleExtension_CleanPoint, FALSE))
                r->keys.push_back(expected[0]);
            expected.erase(expected.begin());
            TRY(s->ConvertToContiguousBuffer(&b));
            TRY(b->Lock(&p, nullptr, &n));
            if (f)
                fwrite(p, 1, n, f);
            b->Unlock();
            r->bytes += n;
            r->taken++;
        } else if (type == METransformDrainComplete) {
            if (!expected.empty()) {
                printf("FAIL: drained with %u pictures inside\n", (unsigned)expected.size());
                return 1;
            }
            finished = r->given == o.count;
            drained = false;
            if (!finished)
                TRY(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
        }
    }
    QueryPerformanceCounter(&t1);
    r->seconds = (double)(t1.QuadPart - t0.QuadPart) / freq.QuadPart;
    if (f)
        fclose(f);
    if (source)
        fclose(source);
    TRY(Stop(mft.Get()));
    return 0;
}

static int EncodeCommand(int argc, wchar_t **argv)
{
    Options o;
    Result r;
    int i;

    o.out = argv[0];
    for (i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        const wchar_t *v = i + 1 < argc ? argv[i + 1] : L"";

        if (a == L"--cbr") {
            o.cbr = true;
            continue;
        }
        if (a == L"--low-latency") {
            o.low_latency = true;
            continue;
        }
        if (a == L"--hevc") {
            o.hevc = true;
            continue;
        }
        if (a == L"--2d") {
            o.two_d = true;
            continue;
        }
        i++;
        if (a == L"--input") {
            o.input = nullptr;
            for (const auto &f : g_inputs)
                if (!wcscmp(v, f.name))
                    o.input = f.id;
            if (!o.input)
                break;
        } else if (a == L"--count")
            o.count = wcstoul(v, nullptr, 10);
        else if (a == L"--fps")
            o.fps = wcstoul(v, nullptr, 10);
        else if (a == L"--bitrate")
            o.kbit = wcstoul(v, nullptr, 10);
        else if (a == L"--gop")
            o.gop = wcstoul(v, nullptr, 10);
        else if (a == L"--profile")
            o.profile = wcstoul(v, nullptr, 10);
        else if (a == L"--quality")
            o.quality = wcstoul(v, nullptr, 10);
        else if (a == L"--save-source")
            o.source = v;
        else if (a != L"--size" || swscanf(v, L"%ux%u", &o.width, &o.height) != 2)
            break;
    }
    if (i != argc || !o.count || !o.fps || !o.kbit || o.width < 64 || o.height < 64 || o.width > 4096 ||
        o.height > 4096) {
        printf("wrong option\n");
        return 2;
    }
    if (Encode(o, &r))
        return 1;
    printf("%s: %u pictures of %ux%u in, %u out, %u of them IDR\n", r.taken == o.count ? "PASS" : "FAIL", r.given,
           o.width, o.height, r.taken, (unsigned)r.keys.size());
    printf("rate at %u pictures/s: %.0f kbit/s, asked for %u\n", o.fps, r.bytes * 8.0 * o.fps / r.taken / 1000, o.kbit);
    printf("speed, with drawing the test pictures: %.1f pictures/s\n", r.taken / r.seconds);
    return r.taken == o.count ? 0 : 1;
}

/* ---------------------------------------------------------------- test */

static int g_bad;

static void Check(const char *what, bool ok)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    g_bad += !ok;
}

static bool Keys(const Result &r, std::vector<UINT32> want)
{
    if (r.keys == want)
        return true;
    printf("     IDR pictures at:");
    for (UINT32 k : r.keys)
        printf(" %u", k);
    printf("\n");
    return false;
}

static int Test(bool hevc)
{
    ComPtr<IMFTransform> mft;
    ComPtr<ICodecAPI> api;
    ComPtr<IMFMediaType> in, out, current;
    ComPtr<IMFAttributes> a;
    VARIANT v, low, high, step;
    Options o;
    Result r;
    HRESULT hr;

    /* the rules without a picture */
    printf("%s\n", hevc ? "HEVC" : "H.264");
    o.hevc = hevc;
    hr = CoCreateInstance(hevc ? CLSID_RkHevcEncoder : CLSID_RkVideoEncoder, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&mft));
    if (FAILED(hr))
        return Fail("create the encoder (is it registered, is rkvenc.sys running, may this program open it?)", hr);
    TRY(mft->GetAttributes(&a));
    Check("asynchronous", MFGetAttributeUINT32(a.Get(), MF_TRANSFORM_ASYNC, 0) == TRUE);
    Check("refuses work until unlocked",
          mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0) == MF_E_TRANSFORM_ASYNC_LOCKED);
    TRY(a->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE));
    TRY(mft.As(&api));
    o.width = 320;
    o.height = 180;
    TRY(MakeType(o, MFVideoFormat_NV12, &in));
    TRY(MakeType(o, o.Coded(), &out));
    Check("wants the output type first", mft->SetInputType(0, in.Get(), 0) == MF_E_TRANSFORM_TYPE_NOT_SET);
    Check("refuses a D3D manager", mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 1) == E_NOTIMPL);
    TRY(mft->SetOutputType(0, out.Get(), 0));
    TRY(mft->GetOutputCurrentType(0, &current));
    {
        UINT8 blob[128];
        UINT32 n = 0;

        hr = current->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, blob, sizeof(blob), &n);
        if (hevc) {
            /* VPS, SPS and PPS; the level is the last byte of the profile
             * and level part, and 30 * level */
            UINT32 vps = 0, sps = 0, pps = 0, level = MFGetAttributeUINT32(current.Get(), MF_MT_MPEG2_LEVEL, 0);

            for (UINT32 k = 0; SUCCEEDED(hr) && k + 5 < n; k++)
                if (!blob[k] && !blob[k + 1] && blob[k + 2] == 1) {
                    vps += blob[k + 3] >> 1 == 32;
                    sps += blob[k + 3] >> 1 == 33;
                    pps += blob[k + 3] >> 1 == 34;
                }
            Check("the output type has a VPS, an SPS and a PPS", vps == 1 && sps == 1 && pps == 1);
            Check("the level fits", level == 90);
            printf("     level %u / 30 for 320x180 at 30 pictures a second, 4 Mbit/s\n", level);
        } else {
            Check("the output type has an SPS with its profile and level",
                  SUCCEEDED(hr) && n > 8 && (blob[4] & 31) == 7 && blob[5] == 100 &&
                  blob[7] == MFGetAttributeUINT32(current.Get(), MF_MT_MPEG2_LEVEL, 0));
            printf("     level %u for 320x180 at 30 pictures a second, 4 Mbit/s\n", blob[7]);
        }
    }
    TRY(mft->SetInputType(0, in.Get(), 0));
    Check("no picture before the stream starts", [&] {
        ComPtr<IMFSample> s;
        std::vector<BYTE> p;

        Draw(o, 0, &p);
        return SUCCEEDED(MakeSample(o, 0, p, &s)) && mft->ProcessInput(0, s.Get(), 0) == MF_E_NOTACCEPTING;
    }());
    TRY(out->SetGUID(MF_MT_SUBTYPE, hevc ? MFVideoFormat_H264 : MFVideoFormat_HEVC));
    Check("refuses the other codec", mft->SetOutputType(0, out.Get(), 0) == MF_E_INVALIDMEDIATYPE);
    TRY(out->SetGUID(MF_MT_SUBTYPE, o.Coded()));
    TRY(MFSetAttributeSize(out.Get(), MF_MT_FRAME_SIZE, 32, 32));
    Check("refuses 32x32", mft->SetOutputType(0, out.Get(), 0) == MF_E_INVALIDMEDIATYPE);

    /* what Chromium, ffmpeg and OBS set */
    Check("the settings programs use", SUCCEEDED(SetCodec(api.Get(), CODECAPI_AVEncCommonRateControlMode, 1)) &&
          SUCCEEDED(SetCodec(api.Get(), CODECAPI_AVEncCommonMeanBitRate, 4000000)) &&
          SUCCEEDED(SetCodec(api.Get(), CODECAPI_AVEncCommonMaxBitRate, 40000000)) &&
          SUCCEEDED(SetCodec(api.Get(), CODECAPI_AVEncCommonBufferSize, 500000)) &&
          SUCCEEDED(SetCodec(api.Get(), CODECAPI_AVEncMPVGOPSize, 10000)) &&
          SUCCEEDED(SetCodec(api.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0)) &&
          SUCCEEDED(SetCodec(api.Get(), CODECAPI_AVEncCommonQualityVsSpeed, 50)) &&
          SUCCEEDED(SetCodec(api.Get(), CODECAPI_AVLowLatencyMode, 1, VT_BOOL)));
    Check("refuses B pictures", FAILED(SetCodec(api.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 2)));
    Check("refuses quality 200", FAILED(SetCodec(api.Get(), CODECAPI_AVEncCommonQuality, 200)));
    hr = api->GetValue(&CODECAPI_AVEncCommonMeanBitRate, &v);
    Check("a setting can be read back", SUCCEEDED(hr) && v.vt == VT_UI4 && v.ulVal == 4000000);
    hr = api->GetParameterRange(&CODECAPI_AVEncCommonQuality, &low, &high, &step);
    Check("a range", SUCCEEDED(hr) && low.ulVal == 1 && high.ulVal == 100);
    TRY(Stop(mft.Get()));
    Check("after Shutdown", mft->SetInputType(0, in.Get(), 0) == MF_E_SHUTDOWN);
    mft.Reset();
    api.Reset();

    /* short recordings */
    o.count = 40;
    o.two_d = true;
    Check("40 pictures, IDR every two seconds by default", !Encode(o, &r) && r.taken == 40 && Keys(r, { 0 }));
    o.gop = 15;
    Check("GOP of 15", !Encode(o, &r) && Keys(r, { 0, 15, 30 }));
    o.gop = 0;
    o.force_key = 7;
    Check("key picture on request", !Encode(o, &r) && Keys(r, { 0, 7 }));
    o.force_key = 0;
    o.restart = 10;
    Check("drain and go on: nothing is lost", !Encode(o, &r) && r.taken == 40 && Keys(r, { 0 }));
    o.restart = 0;
    o.flush = 12;
    Check("flush: pictures inside are dropped, the next is IDR",
          !Encode(o, &r) && r.taken >= 37 && r.taken <= 40 && r.keys.size() == 2 && r.keys[1] == 12);
    o.flush = 0;
    Check("shut down with pictures inside, 20 times", [&] {
        for (o.stop = 1; o.stop <= 20; o.stop++)
            if (Encode(o, &r))
                return false;
        o.stop = 0;
        return true;
    }());
    o.quality = 70;
    Check("quality mode", !Encode(o, &r) && r.taken == 40);
    o.quality = 0;
    o.width = 322;
    o.height = 182;
    o.profile = 66;
    Check(hevc ? "322x182" : "322x182 baseline", !Encode(o, &r) && r.taken == 40);
    for (const auto &f : g_inputs) {
        char what[40];

        snprintf(what, sizeof(what), "322x182 from %ls", f.name);
        o.input = f.id;
        Check(what, !Encode(o, &r) && r.taken == 40);
    }
    return 0;
}

/* The MP4 writer chooses the encoder itself; say which one it took. */
static int Record(const wchar_t *path, bool hevc)
{
    ComPtr<IMFAttributes> a;
    ComPtr<IMFSinkWriter> writer;
    ComPtr<IMFSinkWriterEx> ex;
    ComPtr<IMFMediaType> in, out;
    std::vector<BYTE> picture;
    DWORD stream = 0;
    bool ours = false;
    Options o;
    HRESULT hr;

    o.hevc = hevc;
    TRY(MFCreateAttributes(&a, 1));
    TRY(a->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE));
    TRY(MFCreateSinkWriterFromURL(path, nullptr, a.Get(), &writer));
    TRY(MakeType(o, o.Coded(), &out));
    TRY(MakeType(o, MFVideoFormat_NV12, &in));
    TRY(writer->AddStream(out.Get(), &stream));
    TRY(writer->SetInputMediaType(stream, in.Get(), nullptr));
    TRY(writer->BeginWriting());
    TRY(writer.As(&ex));
    for (DWORD i = 0;; i++) {
        ComPtr<IMFTransform> mft;
        ComPtr<IMFAttributes> t;
        std::wstring url;
        GUID category = GUID_NULL;

        if (FAILED(ex->GetTransformForStream(stream, i, &category, &mft)))
            break;
        if (SUCCEEDED(mft->GetAttributes(&t)) && t)
            url = Text(t.Get(), MFT_ENUM_HARDWARE_URL_Attribute);
        ours |= url == (hevc ? RKM_HEVC_URL : RKM_URL);
        printf("transform %lu: %s, %ls\n", i, category == MFT_CATEGORY_VIDEO_ENCODER ? "encoder" : "other",
               url.empty() ? L"software" : url.c_str());
    }
    for (UINT32 n = 0; n < o.count; n++) {
        ComPtr<IMFSample> s;

        Draw(o, n, &picture);
        TRY(MakeSample(o, n, picture, &s));
        TRY(writer->WriteSample(stream, s.Get()));
    }
    TRY(writer->Finalize());
    printf("PASS: %u pictures in %ls\nthe MP4 writer used the Rockchip encoder: %s\n", o.count, path,
           ours ? "YES" : "no");
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    std::wstring command = argc > 1 ? argv[1] : L"", second = argc > 2 ? argv[2] : L"";
    int result;
    HRESULT hr;

    setvbuf(stdout, nullptr, _IONBF, 0);
    if (command == L"register" && argc == 2)
        return Register();
    if (command == L"unregister" && argc == 2)
        return Unregister();
    if (command == L"unregister" && argc == 3 && second == L"hevc")
        return UnregisterOne(L"hevc");
    if (command == L"log" && argc == 3 && second == L"on")
        return LogOn();
    if (command == L"log" && argc == 3 && second == L"off")
        return LogOff();
    if (command == L"log" && argc == 3 && second == L"show")
        return LogShow();
    if (!((command == L"list" || command == L"test") && argc == 2) && !(command == L"encode" && argc >= 3) &&
        !(command == L"record" && (argc == 3 || (argc == 4 && !wcscmp(argv[3], L"hevc"))))) {
        printf("rkvencmft-tool register | unregister [hevc] | list | test | record OUT.mp4 [hevc] | log on|off|show\n"
               "rkvencmft-tool encode OUT.h264 [--size WxH] [--count N] [--fps N] [--bitrate KBIT] [--gop N]\n"
               "               [--profile 66|77|100] [--quality N] [--cbr] [--low-latency]\n"
               "               [--input nv12|iyuv|i420|yv12] [--2d] [--hevc] [--save-source OUT.nv12]\n");
        return 2;
    }
    hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr))
        hr = MFStartup(MF_VERSION);
    if (FAILED(hr))
        return Fail("MFStartup", hr);
    if (command == L"list")
        result = List();
    else if (command == L"test") {
        result = Test(false);
        if (!result)
            result = Test(true);
        result = result || g_bad;
        printf("%s\n", result ? "FAIL" : "PASS: every check");
    } else if (command == L"record")
        result = Record(argv[2], argc == 4);
    else
        result = EncodeCommand(argc - 2, argv + 2);
    MFShutdown();
    CoUninitialize();
    return result;
}
