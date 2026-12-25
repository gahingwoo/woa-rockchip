/*
 * rkvdisplay.exe - installs, switches and shows the virtual display
 * (drivers/video/rkvdisplay). Usage: see Usage below or README.md.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <newdev.h>
#include <dwmapi.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include "../../drivers/video/rkvdisplay/rkvdisplay_ioctl.h"
#include "../../drivers/video/rkvdisplay/modes.h"

static const GUID ClassDisplay = { 0x4d36e968, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };
static const GUID VdGuid = VD_INTERFACE_GUID;

static int Fail(const wchar_t *what, DWORD err)
{
    wchar_t text[256] = L"";

    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK,
                   nullptr, err, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), text, ARRAYSIZE(text), nullptr);
    wprintf(L"%ls: error 0x%08lx %ls\n", what, err, text);
    if (err == ERROR_ACCESS_DENIED)
        wprintf(L"Run this as administrator.\n");
    return 1;
}

/* ---- the device ---- */

/* The n-th device with our hardware ID, connected or not. */
static bool FindDevice(HDEVINFO set, DWORD *index, SP_DEVINFO_DATA *dev)
{
    for (;; (*index)++) {
        wchar_t ids[512] = L"";

        dev->cbSize = sizeof(*dev);
        if (!SetupDiEnumDeviceInfo(set, *index, dev))
            return false;
        if (!SetupDiGetDeviceRegistryPropertyW(set, dev, SPDRP_HARDWAREID, nullptr, (BYTE *)ids,
                                               sizeof(ids) - 2 * sizeof(wchar_t), nullptr))
            continue;
        for (const wchar_t *p = ids; *p; p += wcslen(p) + 1)
            if (_wcsicmp(p, VD_HARDWARE_ID) == 0) {
                (*index)++;
                return true;
            }
    }
}

static HDEVINFO DisplayDevices() { return SetupDiGetClassDevsW(&ClassDisplay, nullptr, nullptr, 0); }

static HANDLE OpenDriver(DWORD *err)
{
    wchar_t list[1024] = L"";
    CONFIGRET cr = CM_Get_Device_Interface_ListW(const_cast<GUID *>(&VdGuid), nullptr, list, ARRAYSIZE(list),
                                                 CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    HANDLE h;

    if (cr != CR_SUCCESS || list[0] == 0) {
        *err = ERROR_DEV_NOT_EXIST;
        return INVALID_HANDLE_VALUE;
    }
    h = CreateFileW(list, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    *err = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    return h;
}

static bool GetStatus(VD_STATUS *st, DWORD *err)
{
    HANDLE h = OpenDriver(err);
    DWORD got = 0;
    bool ok;

    if (h == INVALID_HANDLE_VALUE)
        return false;
    ok = DeviceIoControl(h, VD_IOCTL_STATUS, nullptr, 0, st, sizeof(*st), &got, nullptr) &&
         got == sizeof(*st) && st->Version == VD_STATUS_VERSION;
    *err = ok ? 0 : GetLastError();
    CloseHandle(h);
    return ok;
}

static bool Apply(DWORD *err)
{
    HANDLE h = OpenDriver(err);
    DWORD got;
    bool ok;

    if (h == INVALID_HANDLE_VALUE)
        return false;
    ok = DeviceIoControl(h, VD_IOCTL_APPLY, nullptr, 0, nullptr, 0, &got, nullptr) != 0;
    *err = ok ? 0 : GetLastError();
    CloseHandle(h);
    return ok;
}

static int NoDriver(DWORD err)
{
    if (err != ERROR_DEV_NOT_EXIST)
        return Fail(L"The virtual display driver", err);
    wprintf(L"The virtual display is not installed or not started (rkvdisplay install).\n");
    return 2;
}

static int Install(const wchar_t *given)
{
    wchar_t inf[MAX_PATH], *slash;
    const wchar_t id[] = VD_HARDWARE_ID L"\0";
    SP_DEVINFO_DATA dev;
    DWORD index = 0, err;
    BOOL reboot = FALSE;
    HDEVINFO set, made = INVALID_HANDLE_VALUE;
    bool there;

    if (given != nullptr) {
        if (!GetFullPathNameW(given, ARRAYSIZE(inf), inf, nullptr))
            return Fail(given, GetLastError());
    } else {
        DWORD n = GetModuleFileNameW(nullptr, inf, ARRAYSIZE(inf));

        slash = n > 0 && n < ARRAYSIZE(inf) ? wcsrchr(inf, L'\\') : nullptr;
        if (slash == nullptr || wcscpy_s(slash + 1, ARRAYSIZE(inf) - (size_t)(slash + 1 - inf), L"rkvdisplay.inf") != 0)
            return Fail(L"rkvdisplay.inf", ERROR_FILE_NOT_FOUND);
    }
    if (GetFileAttributesW(inf) == INVALID_FILE_ATTRIBUTES)
        return Fail(inf, GetLastError());

    set = DisplayDevices();
    if (set == INVALID_HANDLE_VALUE)
        return Fail(L"Display devices", GetLastError());
    there = FindDevice(set, &index, &dev);
    SetupDiDestroyDeviceInfoList(set);
    if (!there) {
        made = SetupDiCreateDeviceInfoList(&ClassDisplay, nullptr);
        dev.cbSize = sizeof(dev);
        if (made == INVALID_HANDLE_VALUE ||
            !SetupDiCreateDeviceInfoW(made, L"RKVDISPLAY", &ClassDisplay, nullptr, nullptr, DICD_GENERATE_ID, &dev) ||
            !SetupDiSetDeviceRegistryPropertyW(made, &dev, SPDRP_HARDWAREID, (const BYTE *)id, sizeof(id)) ||
            !SetupDiCallClassInstaller(DIF_REGISTERDEVICE, made, &dev)) {
            err = GetLastError();
            if (made != INVALID_HANDLE_VALUE)
                SetupDiDestroyDeviceInfoList(made);
            return Fail(L"Creating the device", err);
        }
    }
    if (!UpdateDriverForPlugAndPlayDevicesW(nullptr, VD_HARDWARE_ID, inf, INSTALLFLAG_FORCE | INSTALLFLAG_NONINTERACTIVE, &reboot)) {
        err = GetLastError();
        if (made != INVALID_HANDLE_VALUE) {
            SetupDiCallClassInstaller(DIF_REMOVE, made, &dev);
            SetupDiDestroyDeviceInfoList(made);
        }
        Fail(inf, err);
        wprintf(L"If the signer is not trusted: import signer.cer into Root and TrustedPublisher first (README.md).\n");
        return 1;
    }
    if (made != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(made);
    wprintf(there ? L"Driver updated; the settings are kept.\n" : L"Installed. The virtual display is off: rkvdisplay on, or rkvdisplay auto.\n");
    if (reboot)
        wprintf(L"Restart Windows to finish.\n");
    return 0;
}

static bool WriteSetting(const wchar_t *name, DWORD value, DWORD *err)
{
    HDEVINFO set = DisplayDevices();
    SP_DEVINFO_DATA dev;
    DWORD index = 0;
    HKEY key;

    if (set == INVALID_HANDLE_VALUE) {
        *err = GetLastError();
        return false;
    }
    if (!FindDevice(set, &index, &dev)) {
        *err = ERROR_DEV_NOT_EXIST;
    } else {
        key = SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_SET_VALUE);
        if (key == INVALID_HANDLE_VALUE) {
            *err = GetLastError();
        } else {
            *err = (DWORD)RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
            RegCloseKey(key);
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return *err == 0;
}

/* Polls until the driver has done what was asked. */
static bool WaitFor(DWORD ms, bool connected, bool active, VD_STATUS *st)
{
    ULONGLONG end = GetTickCount64() + ms;
    DWORD err;

    do {
        if (GetStatus(st, &err) && (st->Connected != 0) == connected &&
            (!active || (st->Active && st->ActiveWidth == st->Width && st->ActiveHeight == st->Height)))
            return true;
        Sleep(200);
    } while (GetTickCount64() < end);
    return false;
}

static int Remove()
{
    HDEVINFO set;
    SP_DEVINFO_DATA dev;
    VD_STATUS st;
    DWORD index = 0, err;
    int found = 0, bad = 0;
    BOOL reboot = FALSE;

    /* the monitor first: Windows moves the windows off it */
    if (WriteSetting(VD_VALUE_MODE, VD_MODE_OFF, &err) && Apply(&err))
        WaitFor(5000, false, false, &st);
    set = DisplayDevices();
    if (set == INVALID_HANDLE_VALUE)
        return Fail(L"Display devices", GetLastError());
    while (FindDevice(set, &index, &dev)) {
        wchar_t inf[MAX_PATH] = L"";
        DEVPROPTYPE type;
        BOOL r = FALSE;

        found++;
        SetupDiGetDevicePropertyW(set, &dev, &DEVPKEY_Device_DriverInfPath, &type, (BYTE *)inf,
                                  sizeof(inf) - sizeof(wchar_t), nullptr, 0);
        if (!DiUninstallDevice(nullptr, set, &dev, 0, &r)) {
            bad += Fail(L"Removing the device", GetLastError());
            continue;
        }
        reboot |= r;
        if (_wcsnicmp(inf, L"oem", 3) == 0 && !SetupUninstallOEMInfW(inf, SUOI_FORCEDELETE, nullptr))
            bad += Fail(inf, GetLastError());
    }
    SetupDiDestroyDeviceInfoList(set);
    if (bad)
        return 1;
    wprintf(found ? L"Removed.\n" : L"There was no virtual display.\n");
    if (reboot)
        wprintf(L"Restart Windows to finish.\n");
    return 0;
}

/* ---- the desktop (only from a program on it) ---- */

struct Path {
    bool    Virtual;
    LONG    X, Y;
    UINT32  W, H;
    wchar_t Gdi[CCHDEVICENAME];
    wchar_t Name[64];
};

static DISPLAYCONFIG_PATH_INFO PathInfo[32];
static DISPLAYCONFIG_MODE_INFO ModeInfo[64];
static UINT32 PathCount, ModeCount;

/* The active displays; -1 when this session has no access to them. */
static int GetPaths(Path *p, int room, LONG *err)
{
    int n = 0;

    PathCount = ARRAYSIZE(PathInfo);
    ModeCount = ARRAYSIZE(ModeInfo);
    *err = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &PathCount, PathInfo, &ModeCount, ModeInfo, nullptr);
    if (*err != ERROR_SUCCESS)
        return -1;
    for (UINT32 i = 0; i < PathCount && n < room; i++, n++) {
        DISPLAYCONFIG_TARGET_DEVICE_NAME t = {};
        DISPLAYCONFIG_SOURCE_DEVICE_NAME s = {};
        UINT32 m = PathInfo[i].sourceInfo.modeInfoIdx;

        ZeroMemory(&p[n], sizeof(p[n]));
        t.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        t.header.size = sizeof(t);
        t.header.adapterId = PathInfo[i].targetInfo.adapterId;
        t.header.id = PathInfo[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&t.header) == ERROR_SUCCESS) {
            wcsncpy_s(p[n].Name, t.monitorFriendlyDeviceName, _TRUNCATE);
            p[n].Virtual = wcslen(t.monitorDevicePath) > 4 &&
                           _wcsnicmp(t.monitorDevicePath + 4, VD_EDID_PREFIX, ARRAYSIZE(VD_EDID_PREFIX) - 1) == 0;
        }
        s.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        s.header.size = sizeof(s);
        s.header.adapterId = PathInfo[i].sourceInfo.adapterId;
        s.header.id = PathInfo[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&s.header) == ERROR_SUCCESS)
            wcsncpy_s(p[n].Gdi, s.viewGdiDeviceName, _TRUNCATE);
        if (m < ModeCount && ModeInfo[m].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
            p[n].X = ModeInfo[m].sourceMode.position.x;
            p[n].Y = ModeInfo[m].sourceMode.position.y;
            p[n].W = ModeInfo[m].sourceMode.width;
            p[n].H = ModeInfo[m].sourceMode.height;
        }
    }
    return n;
}

static void ShowPaths()
{
    Path p[32];
    LONG err;
    int n = GetPaths(p, ARRAYSIZE(p), &err);

    if (n < 0) {
        wprintf(L"Desktop layout: not visible from this session (error %ld)\n", err);
        return;
    }
    for (int i = 0; i < n; i++)
        wprintf(L"Desktop: %ls \"%ls\" %ux%u at %ld,%ld%ls%ls\n", p[i].Gdi, p[i].Name, p[i].W, p[i].H, p[i].X, p[i].Y,
                p[i].X == 0 && p[i].Y == 0 ? L", main display" : L"", p[i].Virtual ? L", virtual" : L"");
}

/*
 * Makes a real display (or the virtual one) the main display and puts the
 * others to its right. With every display on, and only then: nothing is
 * switched off or on.
 */
static int Layout(bool wantVirtual, bool quiet)
{
    Path p[32];
    LONG err;
    int n = GetPaths(p, ARRAYSIZE(p), &err), first = -1;
    LONG x, dx, dy;

    if (n < 0) {
        if (quiet)
            wprintf(L"To set the main display, run \"rkvdisplay main real\" on the desktop.\n");
        else
            Fail(L"Reading the desktop layout (this has to run on the desktop, not over SSH)", (DWORD)err);
        return quiet ? 0 : 1;
    }
    for (int i = 0; i < n; i++)
        if (p[i].Virtual == wantVirtual && (first < 0 || (p[i].X == 0 && p[i].Y == 0)))
            first = i;
    if (first < 0) {
        if (!quiet)
            wprintf(L"There is no active %ls display.\n", wantVirtual ? L"virtual" : L"real");
        return quiet ? 0 : 1;
    }
    if (p[first].X == 0 && p[first].Y == 0) {
        if (!quiet)
            wprintf(L"Already the main display: %ls\n", p[first].Gdi);
        return 0;
    }
    /* Move everything so that the chosen one is at 0,0, then the other kind to the right. */
    dx = p[first].X;
    dy = p[first].Y;
    x = 0;
    for (int i = 0; i < n; i++)
        if (p[i].Virtual == wantVirtual && p[i].X - dx + (LONG)p[i].W > x)
            x = p[i].X - dx + (LONG)p[i].W;
    for (int i = 0; i < n; i++) {
        UINT32 m = PathInfo[i].sourceInfo.modeInfoIdx;
        bool seen = false;

        if (m >= ModeCount)
            continue;
        for (int k = 0; k < i; k++)     /* a cloned source: once */
            seen |= PathInfo[k].sourceInfo.modeInfoIdx == m;
        if (seen)
            continue;
        if (p[i].Virtual == wantVirtual) {
            ModeInfo[m].sourceMode.position.x -= dx;
            ModeInfo[m].sourceMode.position.y -= dy;
        } else {
            ModeInfo[m].sourceMode.position.x = x;
            ModeInfo[m].sourceMode.position.y = 0;
            x += (LONG)p[i].W;
        }
    }
    err = SetDisplayConfig(PathCount, PathInfo, ModeCount, ModeInfo,
                           SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_SAVE_TO_DATABASE | SDC_ALLOW_CHANGES);
    if (err != ERROR_SUCCESS)
        return Fail(L"Setting the main display", (DWORD)err);
    wprintf(L"Main display: %ls (%ls)\n", p[first].Gdi, wantVirtual ? L"virtual" : L"real");
    return 0;
}

/* Copies the virtual display into a BMP: what a remote desktop program would get. */
static int Grab(const wchar_t *file)
{
    Path p[32];
    LONG err;
    int n, v = -1, ret = 1;
    HDC screen, mem;
    HBITMAP bmp;
    BITMAPINFO bi = {};
    BITMAPFILEHEADER fh = {};
    void *bits = nullptr;
    unsigned long long lit = 0, count;
    HANDLE f;
    DWORD put;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    n = GetPaths(p, ARRAYSIZE(p), &err);
    if (n < 0)
        return Fail(L"Reading the desktop layout (this has to run on the desktop, not over SSH)", (DWORD)err);
    for (int i = 0; i < n; i++)
        if (p[i].Virtual)
            v = i;
    if (v < 0) {
        wprintf(L"The virtual display is not part of the desktop.\n");
        return 1;
    }
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = (LONG)p[v].W;
    bi.bmiHeader.biHeight = (LONG)p[v].H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    count = (unsigned long long)p[v].W * p[v].H;
    screen = GetDC(nullptr);
    mem = CreateCompatibleDC(screen);
    bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp != nullptr) {
        HGDIOBJ old = SelectObject(mem, bmp);

        if (!BitBlt(mem, 0, 0, (int)p[v].W, (int)p[v].H, screen, p[v].X, p[v].Y, SRCCOPY | CAPTUREBLT)) {
            Fail(L"BitBlt", GetLastError());
        } else {
            GdiFlush();
            for (unsigned long long i = 0; i < count; i++) {
                DWORD c = ((DWORD *)bits)[i];

                lit += (c & 0xff) > 16 || (c >> 8 & 0xff) > 16 || (c >> 16 & 0xff) > 16;
            }
            fh.bfType = 0x4d42;
            fh.bfOffBits = sizeof(fh) + sizeof(bi.bmiHeader);
            fh.bfSize = fh.bfOffBits + (DWORD)(count * 4);
            f = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            if (f == INVALID_HANDLE_VALUE || !WriteFile(f, &fh, sizeof(fh), &put, nullptr) ||
                !WriteFile(f, &bi.bmiHeader, sizeof(bi.bmiHeader), &put, nullptr) ||
                !WriteFile(f, bits, (DWORD)(count * 4), &put, nullptr)) {
                Fail(file, GetLastError());
            } else {
                wprintf(L"%ls: %ux%u, %llu%% of it not black\n", file, p[v].W, p[v].H, lit * 100 / count);
                ret = 0;
            }
            if (f != INVALID_HANDLE_VALUE)
                CloseHandle(f);
        }
        SelectObject(mem, old);
        DeleteObject(bmp);
    } else {
        Fail(L"CreateDIBSection", GetLastError());
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ret;
}

static int PlayBar;

static LRESULT CALLBACK PlayProc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        RECT all, bar;
        HDC dc = BeginPaint(w, &ps);

        GetClientRect(w, &all);
        bar = all;
        bar.left = PlayBar % (all.right > 0 ? all.right : 1);
        bar.right = bar.left + 40;
        FillRect(dc, &all, (HBRUSH)GetStockObject(GRAY_BRUSH));
        FillRect(dc, &bar, (HBRUSH)GetStockObject(WHITE_BRUSH));
        EndPaint(w, &ps);
        return 0;
    }
    if (msg == WM_ERASEBKGND)
        return 1;
    return DefWindowProcW(w, msg, wp, lp);
}

/* Something that moves with every picture, for the frame count of "status". */
static int Play(int seconds)
{
    Path p[32];
    LONG err;
    int n, v = -1, frames = 0;
    WNDCLASSW wc = {};
    HWND w;
    ULONGLONG start, now;
    COLORREF seen;
    HWND top;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    n = GetPaths(p, ARRAYSIZE(p), &err);
    for (int i = 0; i < n; i++)
        if (p[i].Virtual)
            v = i;
    if (v < 0) {
        wprintf(L"The virtual display is not part of this desktop.\n");
        return 1;
    }
    wc.lpfnWndProc = PlayProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"rkvdisplay-play";
    RegisterClassW(&wc);
    w = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"rkvdisplay", WS_POPUP | WS_VISIBLE,
                        p[v].X + 100, p[v].Y + 100, 640, 360, nullptr, nullptr, wc.hInstance, nullptr);
    if (w == nullptr)
        return Fail(L"CreateWindow", GetLastError());
    /* twice: the first call obeys a console that was started hidden */
    ShowWindow(w, SW_SHOWNOACTIVATE);
    ShowWindow(w, SW_SHOWNOACTIVATE);
    SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    start = GetTickCount64();
    do {
        MSG m;

        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
            DispatchMessageW(&m);
        PlayBar += 8;
        InvalidateRect(w, nullptr, FALSE);
        UpdateWindow(w);
        if (FAILED(DwmFlush()))
            Sleep(16);
        frames++;
        now = GetTickCount64();
    } while (now - start < (ULONGLONG)seconds * 1000);
    {
        HDC screen = GetDC(nullptr);

        /* grey or white if the window is really there */
        seen = GetPixel(screen, p[v].X + 100 + 320, p[v].Y + 100 + 180);
        ReleaseDC(nullptr, screen);
        top = WindowFromPoint({ p[v].X + 100 + 320, p[v].Y + 100 + 180 });
        if (top != w) {
            wchar_t cls[128] = L"";
            DWORD pid = 0;

            GetClassNameW(top, cls, ARRAYSIZE(cls));
            GetWindowThreadProcessId(top, &pid);
            wprintf(L"Covered by a window of class %ls, process %lu\n", cls, pid);
        }
    }
    wprintf(L"Moved %d times in %d s at %ld,%ld, %ls, colour there 0x%06lx\n", frames, seconds, p[v].X + 100, p[v].Y + 100,
            IsWindowVisible(w) ? L"visible" : L"hidden", seen);
    DestroyWindow(w);
    return 0;
}

/* ---- commands ---- */

static int Status()
{
    static const wchar_t *modes[] = { L"off", L"on", L"auto (only while no real monitor is connected)" };
    static const wchar_t *steps[] = { L"-", L"adapter", L"Direct3D device", L"thread", L"SetDevice", L"acquire", L"finish" };
    VD_STATUS s, t;
    DWORD err;

    if (!GetStatus(&s, &err))
        return NoDriver(err);
    Sleep(1000);
    if (!GetStatus(&t, &err))
        return NoDriver(err);
    wprintf(L"Setting: %ls, %lux%lu, drawn by %ls\n", modes[t.Mode < 3 ? t.Mode : 0], t.Width, t.Height,
            t.Render == VD_RENDER_SOFTWARE ? L"the CPU" : L"the GPU");
    wprintf(L"Virtual monitor: %ls\n", t.GivenUp ? L"unplugged after repeated errors (\"rkvdisplay on\" tries again)" :
            t.Connected ? L"connected" : L"not connected");
    wprintf(L"Real monitors: %ls%lu\n", t.Mode == VD_MODE_OFF ? L"not counted while off, last " : L"", t.RealMonitors);
    if (t.Active)
        wprintf(L"Picture: %lux%lu, %lu.%03lu Hz, %llu frames in the last second\n", t.ActiveWidth, t.ActiveHeight,
                t.ActiveMilliHz / 1000, t.ActiveMilliHz % 1000, t.Frames - s.Frames);
    else
        wprintf(L"Picture: none\n");
    if (t.SwapChains)
        wprintf(L"Drawn on: %ls%ls%ls\n", t.RenderName, t.RenderIsSoftware ? L" (software)" : L"",
                t.SoftwareForced ? L", because the GPU failed" : L"");
    wprintf(L"Frames: %llu, swap chains: %lu, errors: %lu", t.Frames, t.SwapChains, t.Failures);
    if (t.Failures)
        wprintf(L", last 0x%08lx at %ls", (ULONG)t.LastError, steps[t.LastErrorStep < ARRAYSIZE(steps) ? t.LastErrorStep : 0]);
    wprintf(L"\nIddCx: 0x%04lx, adapter 0x%08lx, monitor 0x%08lx\n", t.IddCxVersion, (ULONG)t.AdapterStatus, (ULONG)t.MonitorStatus);
    ShowPaths();
    return 0;
}

static int Switch(DWORD mode, const wchar_t *size)
{
    VD_STATUS st = {};
    DWORD err = 0;

    if (size != nullptr) {
        unsigned w, h;
        wchar_t end;

        if (swscanf_s(size, L"%ux%u%c", &w, &h, &end, 1) != 2 || vd_mode_find(w, h) < 0) {
            wprintf(L"No such size: %ls. See \"rkvdisplay modes\".\n", size);
            return 1;
        }
        if (!WriteSetting(VD_VALUE_WIDTH, w, &err) || !WriteSetting(VD_VALUE_HEIGHT, h, &err))
            return err == ERROR_DEV_NOT_EXIST ? NoDriver(err) : Fail(L"Writing the setting", err);
    }
    if (!WriteSetting(VD_VALUE_MODE, mode, &err))
        return err == ERROR_DEV_NOT_EXIST ? NoDriver(err) : Fail(L"Writing the setting", err);
    if (!Apply(&err))
        return NoDriver(err);
    if (mode == VD_MODE_AUTO) {
        wprintf(L"Auto: there while no real monitor is connected.\n");
        return 0;
    }
    if (mode == VD_MODE_OFF) {
        if (!WaitFor(5000, false, false, &st)) {
            wprintf(L"Off, but the monitor is still connected after 5 s.\n");
            return 1;
        }
        wprintf(L"Off.\n");
        return 0;
    }
    if (!WaitFor(10000, true, false, &st)) {
        wprintf(L"The virtual monitor did not come up in 10 s:\n");
        Status();
        return 1;
    }
    if (WaitFor(5000, true, true, &st))
        wprintf(L"On: %lux%lu.\n", st.ActiveWidth, st.ActiveHeight);
    else if (st.Active)
        wprintf(L"On, at %lux%lu, not at the size asked for.\n", st.ActiveWidth, st.ActiveHeight);
    else
        wprintf(L"Connected, but Windows shows nothing on it yet (Win+P: Extend; or a remote desktop session is open).\n");
    return Layout(false, true);
}

static int Usage()
{
    wprintf(L"rkvdisplay - a virtual display for remote desktop programs and boards without a monitor\n\n"
            L"  install [rkvdisplay.inf]   install or update the driver (stays off)\n"
            L"  on [WIDTHxHEIGHT]          switch it on, now and after every start\n"
            L"  auto [WIDTHxHEIGHT]        on only while no real monitor is connected\n"
            L"  off                        switch it off\n"
            L"  status                     setting, picture, errors\n"
            L"  modes                      the sizes\n"
            L"  render gpu|cpu             who draws its desktop\n"
            L"  main real|virtual          which display is the main one (run on the desktop)\n"
            L"  grab FILE.bmp              save its picture (run on the desktop)\n"
            L"  play SECONDS               a moving bar on it (run on the desktop)\n"
            L"  remove                     remove the driver\n\n"
            L"All but modes, main, grab and play need an administrator.\n");
    return 1;
}

int wmain(int argc, wchar_t **argv)
{
    const wchar_t *c = argc > 1 ? argv[1] : L"", *a = argc > 2 ? argv[2] : nullptr;
    DWORD err;

    if (argc > 3)
        return Usage();
    if (!_wcsicmp(c, L"install"))
        return Install(a);
    if (!_wcsicmp(c, L"on"))
        return Switch(VD_MODE_ON, a);
    if (!_wcsicmp(c, L"auto"))
        return Switch(VD_MODE_AUTO, a);
    if (!_wcsicmp(c, L"render") && a && (!_wcsicmp(a, L"gpu") || !_wcsicmp(a, L"cpu"))) {
        if (!WriteSetting(VD_VALUE_RENDER, _wcsicmp(a, L"cpu") ? VD_RENDER_GPU : VD_RENDER_SOFTWARE, &err))
            return err == ERROR_DEV_NOT_EXIST ? NoDriver(err) : Fail(L"Writing the setting", err);
        return Apply(&err) ? 0 : NoDriver(err);
    }
    if (!_wcsicmp(c, L"main") && a && (!_wcsicmp(a, L"real") || !_wcsicmp(a, L"virtual")))
        return Layout(!_wcsicmp(a, L"virtual"), false);
    if (!_wcsicmp(c, L"grab") && a)
        return Grab(a);
    if (!_wcsicmp(c, L"play") && a && _wtoi(a) > 0 && _wtoi(a) <= 3600)
        return Play(_wtoi(a));
    if (a)
        return Usage();
    if (!_wcsicmp(c, L"off"))
        return Switch(VD_MODE_OFF, nullptr);
    if (!_wcsicmp(c, L"status"))
        return Status();
    if (!_wcsicmp(c, L"remove"))
        return Remove();
    if (!_wcsicmp(c, L"modes")) {
        for (unsigned i = 0; i < vd_mode_count(); i++) {
            VD_TIMING t;

            vd_mode_timing(i, &t);
            wprintf(L"%ux%u%ls\n", t.Width, t.Height, i == vd_mode_default() ? L" (default)" : L"");
        }
        return 0;
    }
    return Usage();
}
