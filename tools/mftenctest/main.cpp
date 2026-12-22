/*
 * main.cpp - mftenctest.exe: installs the test encoder and asks Media
 * Foundation about it
 *
 *   mftenctest register             install it (as administrator)
 *   mftenctest list                 what the encoder searches return
 *   mftenctest encode <out.h264>    drive it the way Chromium does
 *   mftenctest record <out.mp4>     let the Media Foundation MP4 writer choose
 *   mftenctest log                  what the encoder was asked, by any program
 *   mftenctest unregister           remove it, its files and its logs
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: MIT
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
#include <cstdio>
#include <string>
#include <vector>

#include "mftenctest.h"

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
    return std::wstring(dir) + L"\\" + RKT_FOLDER;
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

static int Register()
{
    std::wstring dir = Folder(L"ProgramW6432"), logs = Folder(L"ProgramData"), source;
    wchar_t exe[MAX_PATH];
    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, FALSE };
    HRESULT hr;

    if (dir.empty() || logs.empty() || !GetModuleFileNameW(nullptr, exe, MAX_PATH))
        return Fail("folders", E_UNEXPECTED);
    exe[MAX_PATH - 1] = 0;
    source = exe;
    source = source.substr(0, source.find_last_of(L'\\') + 1) + RKT_DLL;

    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return Fail("make the program folder (run as administrator)", LastError());
    if (!CopyFileW(source.c_str(), (dir + L"\\" + RKT_DLL).c_str(), FALSE))
        return Fail("copy rkenctestmft.dll (is it next to this program, or in use?)", LastError());
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(LOG_SDDL, SDDL_REVISION_1, &sa.lpSecurityDescriptor,
                                                              nullptr))
        return Fail("log folder rights", LastError());
    if (!CreateDirectoryW(logs.c_str(), &sa) && GetLastError() != ERROR_ALREADY_EXISTS)
        return Fail("make the log folder", LastError());
    LocalFree(sa.lpSecurityDescriptor);
    hr = CallDll(dir + L"\\" + RKT_DLL, "DllRegisterServer");
    if (FAILED(hr))
        return Fail("register", hr);
    printf("registered: %ls\\%ls\nlogs:       %ls\n", dir.c_str(), RKT_DLL, logs.c_str());
    printf("Programs now may record grey video. Run \"mftenctest unregister\" after the test.\n");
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

static int Unregister()
{
    std::wstring dir = Folder(L"ProgramW6432"), dll = dir + L"\\" + RKT_DLL;
    HRESULT hr;

    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        printf("nothing to remove\n");
        return 0;
    }
    hr = CallDll(dll, "DllUnregisterServer");
    if (FAILED(hr))
        return Fail("unregister (run as administrator)", hr);
    if (!DeleteFileW(dll.c_str())) {
        /* a program still has it loaded */
        MoveFileExW(dll.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        printf("unregistered; the DLL is in use and goes away at the next restart\n");
    } else {
        RemoveDirectoryW(dir.c_str());
        printf("unregistered\n");
    }
    for (const auto &f : LogFiles())
        DeleteFileW(f.c_str());
    RemoveDirectoryW(Folder(L"ProgramData").c_str());
    return 0;
}

static int PrintLogs()
{
    std::vector<std::wstring> files = LogFiles();

    if (files.empty())
        printf("no program has loaded the encoder yet\n");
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

/* ----------------------------------------------------------- searching */

struct Found {
    ComPtr<IMFActivate> activate;
    std::wstring name, vendor, url;
};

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

/* The search Chromium makes: per adapter with MFTEnum2, without with MFTEnumEx. */
static HRESULT Search(const LUID *adapter, UINT32 flags, std::vector<Found> *found)
{
    MFT_REGISTER_TYPE_INFO in = { MFMediaType_Video, MFVideoFormat_NV12 };
    MFT_REGISTER_TYPE_INFO out = { MFMediaType_Video, MFVideoFormat_H264 };
    IMFActivate **list = nullptr;
    UINT32 count = 0;
    HRESULT hr;

    found->clear();
    if (adapter) {
        ComPtr<IMFAttributes> a;
        auto enum2 = reinterpret_cast<ENUM2>(
            reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"mfplat.dll"), "MFTEnum2")));

        if (!enum2)
            return E_NOTIMPL;
        hr = MFCreateAttributes(&a, 1);
        if (SUCCEEDED(hr))
            hr = a->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8 *>(adapter), sizeof(*adapter));
        if (SUCCEEDED(hr))
            hr = enum2(MFT_CATEGORY_VIDEO_ENCODER, flags, &in, &out, a.Get(), &list, &count);
    } else {
        hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, &in, &out, &list, &count);
    }
    if (FAILED(hr))
        return hr;
    for (UINT32 i = 0; i < count; i++) {
        Found f;

        f.activate.Attach(list[i]);
        f.name = Text(list[i], MFT_FRIENDLY_NAME_Attribute);
        f.vendor = Text(list[i], MFT_ENUM_HARDWARE_VENDOR_ID_Attribute);
        f.url = Text(list[i], MFT_ENUM_HARDWARE_URL_Attribute);
        found->push_back(f);
    }
    CoTaskMemFree(list);
    return S_OK;
}

static bool Print(const char *what, HRESULT hr, const std::vector<Found> &found)
{
    bool ours = false;

    printf("%s: 0x%08lx, %u encoder(s)\n", what, (unsigned long)hr, (unsigned)found.size());
    for (const auto &f : found) {
        bool me = f.url == RKT_URL;

        ours |= me;
        printf("  %c %ls  [%ls] [%ls]\n", me ? '*' : ' ', f.name.c_str(), f.vendor.c_str(), f.url.c_str());
    }
    return ours;
}

static void PrintSwitch(const wchar_t *key, const wchar_t *name)
{
    DWORD value = 0, size = sizeof(value);
    LSTATUS s = RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size);

    if (s == ERROR_SUCCESS)
        printf("HKLM\\%ls\\%ls = %lu\n", key, name, value);
    else
        printf("HKLM\\%ls\\%ls is not set\n", key, name);
}

static int List()
{
    const UINT32 hardware = MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER;
    std::vector<Found> found, ours;
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> adapter;
    bool any, per_adapter = false;
    HRESULT hr;

    PrintSwitch(L"SOFTWARE\\Microsoft\\Windows Media Foundation\\HardwareMFT", L"EnableEncoders");
    PrintSwitch(L"SOFTWARE\\Microsoft\\Windows Media Foundation\\HardwareMFT", L"EnableDecoders");

    hr = Search(nullptr, MFT_ENUM_FLAG_HARDWARE, &found);
    Print("hardware, not filtered (MFTEnumEx)", hr, found);
    hr = Search(nullptr, hardware, &found);
    any = Print("hardware, sorted and filtered (MFTEnumEx)", hr, found);
    ours = found;
    hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr))
        return Fail("CreateDXGIFactory1", hr);
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 d;
        char what[300];

        if (SUCCEEDED(adapter->GetDesc1(&d))) {
            snprintf(what, sizeof(what), "adapter %u \"%ls\" vendor %04x luid %08lx:%08lx (MFTEnum2)", i,
                     d.Description, d.VendorId, (unsigned long)d.AdapterLuid.HighPart, d.AdapterLuid.LowPart);
            hr = Search(&d.AdapterLuid, hardware, &found);
            per_adapter |= Print(what, hr, found);
        }
        adapter.Reset();
    }

    for (const auto &f : ours) {
        typedef HRESULT(STDAPICALLTYPE * MERIT)(IUnknown *, UINT32, const BYTE *, DWORD *);
        ComPtr<IMFTransform> mft;
        DWORD merit = 0;
        auto get = reinterpret_cast<MERIT>(
            reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"mfplat.dll"), "MFGetMFTMerit")));

        if (f.url != RKT_URL)
            continue;
        hr = f.activate->ActivateObject(IID_PPV_ARGS(&mft));
        printf("test encoder: ActivateObject 0x%08lx", (unsigned long)hr);
        if (SUCCEEDED(hr) && get) {
            hr = get(mft.Get(), 0, nullptr, &merit);
            printf(", merit 0x%08lx, %lu", (unsigned long)hr, merit);
        }
        printf("\n");
        mft.Reset();
        f.activate->ShutdownObject();
    }
    printf("\ntest encoder found by the general search: %s\n", any ? "YES" : "no");
    printf("test encoder found for an adapter (what Edge asks): %s\n", per_adapter ? "YES" : "no");
    return 0;
}

/* ------------------------------------------------------------ encoding */

static const UINT32 kWidth = 1280, kHeight = 720, kRate = 30, kPictures = 60;

/* A moving pattern: a file that shows it was not made by the test encoder. */
static HRESULT MakeSample(unsigned int n, IMFSample **out)
{
    const UINT32 size = kWidth * kHeight * 3 / 2;
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    BYTE *p = nullptr;
    HRESULT hr = MFCreateMemoryBuffer(size, &buffer);

    if (SUCCEEDED(hr))
        hr = buffer->Lock(&p, nullptr, nullptr);
    if (FAILED(hr))
        return hr;
    for (UINT32 y = 0; y < kHeight; y++)
        for (UINT32 x = 0; x < kWidth; x++)
            p[y * kWidth + x] = (BYTE)(16 + (((x + 8 * n) >> 6) + (y >> 6)) % 2 * 200);
    memset(p + kWidth * kHeight, 0x60, kWidth * kHeight / 2);
    buffer->Unlock();
    buffer->SetCurrentLength(size);
    hr = MFCreateSample(&sample);
    if (SUCCEEDED(hr))
        hr = sample->AddBuffer(buffer.Get());
    if (SUCCEEDED(hr))
        hr = sample->SetSampleTime(10000000LL * n / kRate);
    if (SUCCEEDED(hr))
        hr = sample->SetSampleDuration(10000000LL / kRate);
    return SUCCEEDED(hr) ? sample.CopyTo(out) : hr;
}

static HRESULT MakeType(const GUID &subtype, IMFMediaType **out)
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
        hr = MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, kWidth, kHeight);
    if (SUCCEEDED(hr))
        hr = MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, kRate, 1);
    if (SUCCEEDED(hr))
        hr = MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr) && subtype == MFVideoFormat_H264) {
        hr = t->SetUINT32(MF_MT_AVG_BITRATE, 4000000);
        if (SUCCEEDED(hr))
            hr = t->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    }
    return SUCCEEDED(hr) ? t.CopyTo(out) : hr;
}

static HRESULT SetCodec(ICodecAPI *api, const GUID &key, ULONG value)
{
    VARIANT v;

    VariantInit(&v);
    v.vt = VT_UI4;
    v.ulVal = value;
    return api->SetValue(&key, &v);
}

#define TRY(x)                          \
    do {                                \
        hr = (x);                       \
        if (FAILED(hr))                 \
            return Fail(#x, hr);        \
    } while (0)

/* The asynchronous encoder, in the order Chromium calls it. */
static int Encode(const wchar_t *path)
{
    std::vector<Found> found;
    ComPtr<IMFTransform> mft;
    ComPtr<IMFAttributes> a;
    ComPtr<ICodecAPI> api;
    ComPtr<IMFMediaEventGenerator> events;
    ComPtr<IMFMediaType> in, out;
    const Found *use = nullptr;
    unsigned int given = 0, taken = 0;
    unsigned long long bytes = 0;
    bool done = false;
    FILE *f;
    HRESULT hr;

    TRY(Search(nullptr, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, &found));
    for (const auto &x : found)
        if (x.url == RKT_URL)
            use = &x;
    if (use) {
        TRY(use->activate->ActivateObject(IID_PPV_ARGS(&mft)));
    } else {
        printf("the search does not return the test encoder; creating it by class\n");
        TRY(CoCreateInstance(CLSID_RkTestEncoder, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mft)));
    }
    TRY(mft->GetAttributes(&a));
    if (!MFGetAttributeUINT32(a.Get(), MF_TRANSFORM_ASYNC, 0)) {
        printf("FAIL: not asynchronous\n");
        return 1;
    }
    TRY(a->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE));
    TRY(mft.As(&api));
    TRY(SetCodec(api.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR));
    TRY(SetCodec(api.Get(), CODECAPI_AVEncCommonMeanBitRate, 4000000));
    TRY(MakeType(MFVideoFormat_H264, &out));
    TRY(MakeType(MFVideoFormat_NV12, &in));
    TRY(mft->SetOutputType(0, out.Get(), 0));
    TRY(mft->SetInputType(0, in.Get(), 0));
    TRY(mft.As(&events));
    TRY(mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0));
    TRY(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
    TRY(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
    f = _wfopen(path, L"wb");
    if (!f) {
        printf("FAIL: cannot write %ls\n", path);
        return 1;
    }
    while (!done) {
        ComPtr<IMFMediaEvent> e;
        MediaEventType type = MEUnknown;

        TRY(events->GetEvent(0, &e));
        TRY(e->GetType(&type));
        if (type == METransformNeedInput) {
            if (given < kPictures) {
                ComPtr<IMFSample> s;

                TRY(MakeSample(given, &s));
                TRY(mft->ProcessInput(0, s.Get(), 0));
                given++;
            } else if (given == kPictures) {
                given++;
                TRY(mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0));
            }
        } else if (type == METransformHaveOutput) {
            MFT_OUTPUT_DATA_BUFFER o = {};
            ComPtr<IMFSample> s;
            ComPtr<IMFMediaBuffer> b;
            LONGLONG time = -1;
            DWORD status = 0, n = 0;
            BYTE *p = nullptr;

            TRY(mft->ProcessOutput(0, 1, &o, &status));
            s.Attach(o.pSample);
            TRY(s->GetSampleTime(&time));
            if (time != 10000000LL * taken / kRate) {
                printf("FAIL: picture %u has the wrong time\n", taken);
                return 1;
            }
            TRY(s->ConvertToContiguousBuffer(&b));
            TRY(b->Lock(&p, nullptr, &n));
            fwrite(p, 1, n, f);
            b->Unlock();
            bytes += n;
            taken++;
        } else if (type == METransformDrainComplete) {
            done = true;
        }
    }
    fclose(f);
    mft.Reset();
    if (use)
        use->activate->ShutdownObject();
    printf("%s: %u pictures in, %u out, %llu bytes in %ls\n", taken == kPictures ? "PASS" : "FAIL", kPictures, taken,
           bytes, path);
    return taken == kPictures ? 0 : 1;
}

/* The MP4 writer chooses the encoder itself; say which one it took. */
static int Record(const wchar_t *path)
{
    ComPtr<IMFAttributes> a;
    ComPtr<IMFSinkWriter> writer;
    ComPtr<IMFSinkWriterEx> ex;
    ComPtr<IMFMediaType> in, out;
    DWORD stream = 0;
    bool ours = false;
    HRESULT hr;

    TRY(MFCreateAttributes(&a, 1));
    TRY(a->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE));
    TRY(MFCreateSinkWriterFromURL(path, nullptr, a.Get(), &writer));
    TRY(MakeType(MFVideoFormat_H264, &out));
    TRY(MakeType(MFVideoFormat_NV12, &in));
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
        ours |= url == RKT_URL;
        printf("transform %lu: %s, %ls\n", i, category == MFT_CATEGORY_VIDEO_ENCODER ? "encoder" : "other",
               url.empty() ? L"software" : url.c_str());
    }
    for (unsigned int n = 0; n < kPictures; n++) {
        ComPtr<IMFSample> s;

        TRY(MakeSample(n, &s));
        TRY(writer->WriteSample(stream, s.Get()));
    }
    TRY(writer->Finalize());
    printf("PASS: %u pictures in %ls\nthe MP4 writer used the test encoder: %s\n", kPictures, path,
           ours ? "YES" : "no");
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    std::wstring command = argc > 1 ? argv[1] : L"";
    int result;
    HRESULT hr;

    setvbuf(stdout, nullptr, _IONBF, 0);
    if (command == L"register" && argc == 2)
        return Register();
    if (command == L"unregister" && argc == 2)
        return Unregister();
    if (command == L"log" && argc == 2)
        return PrintLogs();
    if (!(command == L"list" && argc == 2) && !((command == L"encode" || command == L"record") && argc == 3)) {
        printf("mftenctest register | list | encode <out.h264> | record <out.mp4> | log | unregister\n");
        return 2;
    }
    hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr))
        hr = MFStartup(MF_VERSION);
    if (FAILED(hr))
        return Fail("MFStartup", hr);
    result = command == L"list" ? List() : command == L"encode" ? Encode(argv[2]) : Record(argv[2]);
    MFShutdown();
    CoUninitialize();
    return result;
}
