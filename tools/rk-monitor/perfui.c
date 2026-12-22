/*
 * rk-monitor: performance, balanced, quiet, or as installed
 *
 * This program runs with the user's own rights and changes nothing itself.
 * A choice starts ../rk-perfmode/rk-perfmode.exe from this program's folder
 * with one of four fixed words; Windows asks for administrator rights each
 * time. What is on, what this board has and what waits for a restart is read
 * from that program's record (perfmode_reg.h). What is missing is left out.
 *
 * Text is English, or Simplified Chinese where that is the user's Windows
 * display language. This file is UTF-8 (/utf-8 in the project).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include "perfui.h"
#include "../rk-perfmode/perfmode_reg.h"

#define HELPER L"rk-perfmode.exe"

enum {
    T_TITLE, T_APPLIES, T_BUSY, T_RESTART, T_FAILED, T_NOTBACK, T_LOST, T_REFUSED, T_CONFLICT,
    T_DECLINED, T_NOSTART, T_RUNNING, T_NORECORD, T_SEP, T_COUNT
};

static const wchar_t *const Text[2][T_COUNT] = {
    {
        L"Performance mode",
        L"Applies to",
        L"Waiting for Windows to ask for administrator rights.",
        L"Restart Windows to apply: %ls.",
        L"Could not be set: %ls (error %lu).",
        L"Could not be put back: %ls (error %lu). Choose \"As installed\" again.",
        L"The firmware did not keep the fan mode. Choose Fan Mode in the firmware setup.",
        L"The GPU driver kept its fixed clock (reason %lu).",
        L"CPU left alone: perf-preset.ps1 is in use. Run it with -Restore first.",
        L"Nothing was changed: administrator rights were not given.",
        L"Nothing was changed: rk-perfmode.exe did not start (error %lu).",
        L"Nothing was changed: another change is still running.",
        L"The choice could not be recorded. Try again.",
        L", ",
    },
    {
        L"性能模式",
        L"作用于",
        L"正在等待 Windows 请求管理员权限。",
        L"重启 Windows 后生效：%ls。",
        L"无法设置：%ls（错误 %lu）。",
        L"无法恢复：%ls（错误 %lu）。请再选一次“原设置”。",
        L"固件没有保存风扇模式。请在固件设置里选择“风扇模式”。",
        L"GPU 驱动仍使用固定频率（原因 %lu）。",
        L"CPU 未更改：perf-preset.ps1 正在使用，请先用 -Restore 运行它。",
        L"未做任何更改：没有获得管理员权限。",
        L"未做任何更改：rk-perfmode.exe 没有启动（错误 %lu）。",
        L"未做任何更改：另一个更改还在进行。",
        L"无法记录这次选择，请重试。",
        L"、",
    },
};

static const wchar_t *const Names[2][PM_MODES] = {
    { L"As installed", L"Performance", L"Balanced", L"Quiet" },
    { L"原设置", L"性能", L"均衡", L"静音" },
};

static const wchar_t *const Parts[2][PM_PARTS] = {
    { L"CPU", L"GPU", L"fan" },
    { L"CPU", L"GPU", L"风扇" },
};

/* rk-perfmode's command line, by mode (PmModeNames there) */
static const wchar_t *const Words[PM_MODES] = { L"off", L"performance", L"balanced", L"quiet" };

typedef enum { RES_NONE, RES_DECLINED, RES_NOSTART, RES_RUNNING, RES_NORECORD } Result;

static struct {
    BOOL shown, demo, busy;
    int lang;                       /* index into Text */
    BOOL known;                     /* there is a record */
    int mode;
    unsigned restart;
    struct { BOOL here; int status; DWORD error; } part[PM_PARTS];
    Result result;                  /* of the last choice, when it changed nothing */
    DWORD resultError;
    wchar_t helper[MAX_PATH + 32];
} P;

typedef struct {
    HWND hwnd;
    UINT msg;
    int mode;
} Job;

void PerfUiInit(BOOL rockchip)
{
    LANGID l = GetUserDefaultUILanguage();
    wchar_t *slash;
    DWORD n;

    P.lang = PRIMARYLANGID(l) == LANG_CHINESE &&
             (SUBLANGID(l) == SUBLANG_CHINESE_SIMPLIFIED || SUBLANGID(l) == SUBLANG_CHINESE_SINGAPORE);
    n = GetModuleFileNameW(NULL, P.helper, MAX_PATH);
    slash = n && n < MAX_PATH ? wcsrchr(P.helper, L'\\') : NULL;
    if (!slash)
        return;
    wcscpy_s(slash + 1, ARRAYSIZE(P.helper) - (size_t)(slash + 1 - P.helper), HELPER);
    P.shown = rockchip && GetFileAttributesW(P.helper) != INVALID_FILE_ATTRIBUTES;
}

BOOL PerfUiShown(void) { return P.shown; }
int PerfUiMode(void) { return P.mode; }
BOOL PerfUiBusy(void) { return P.busy; }
const wchar_t *PerfUiTitle(void) { return Text[P.lang][T_TITLE]; }
const wchar_t *PerfUiName(int mode) { return Names[P.lang][mode]; }
const wchar_t *PerfUiAppliesLabel(void) { return Text[P.lang][T_APPLIES]; }

static DWORD RecordGet(const wchar_t *sub, const wchar_t *name, DWORD dflt)
{
    wchar_t key[96];
    DWORD v, sz = sizeof(v);

    swprintf(key, 96, L"%ls%ls%ls", PM_REG_KEY, sub ? L"\\" : L"", sub ? sub : L"");
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, NULL, &v, &sz) ==
           ERROR_SUCCESS ? v : dflt;
}

void PerfUiRefresh(void)
{
    static const wchar_t *const sub[PM_PARTS] = { L"Cpu", L"Gpu", L"Fan" };
    DWORD v;
    int p;

    if (!P.shown || P.demo)
        return;
    v = RecordGet(NULL, PM_REG_MODE, PM_MODES);
    P.known = v < PM_MODES;
    P.mode = P.known ? (int)v : PM_OFF;
    P.restart = RecordGet(PM_REG_BOOT, PM_REG_RESTART, 0);
    for (p = 0; p < PM_PARTS; p++) {
        P.part[p].here = RecordGet(sub[p], PM_REG_HERE, 0) != 0;
        v = RecordGet(sub[p], PM_REG_STATUS, PM_ST_NONE);
        P.part[p].status = v < PM_ST_COUNT ? (int)v : PM_ST_NONE;
        P.part[p].error = RecordGet(sub[p], PM_REG_ERROR, 0);
    }
}

BOOL PerfUiApplies(wchar_t *out, size_t cap)
{
    int p;

    out[0] = 0;
    if (!P.known)
        return FALSE;
    for (p = 0; p < PM_PARTS; p++)
        if (P.part[p].here) {
            if (out[0])
                wcscat_s(out, cap, Text[P.lang][T_SEP]);
            wcscat_s(out, cap, Parts[P.lang][p]);
        }
    return out[0] != 0;
}

static PerfNote *Note(PerfNote *out, int max, int *n, PerfNoteKind kind)
{
    static PerfNote drop;
    PerfNote *r = *n < max ? &out[(*n)++] : &drop;

    r->kind = kind;
    r->text[0] = 0;
    return r;
}

int PerfUiNotes(PerfNote *out, int max)
{
    const wchar_t *const *t = Text[P.lang];
    wchar_t list[48] = L"";
    PerfNote *r;
    int n = 0, p;

    if (P.busy) {
        wcscpy_s(Note(out, max, &n, PERF_NOTE_PLAIN)->text, 112, t[T_BUSY]);
        return n;
    }
    if (P.result != RES_NONE) {
        r = Note(out, max, &n, PERF_NOTE_WARN);
        if (P.result == RES_NOSTART)
            swprintf(r->text, 112, t[T_NOSTART], P.resultError);
        else
            wcscpy_s(r->text, 112, t[P.result == RES_DECLINED ? T_DECLINED : P.result == RES_RUNNING ? T_RUNNING
                                                                                                    : T_NORECORD]);
    }
    for (p = 0; p < PM_PARTS; p++)
        if (P.restart & (1u << p)) {
            if (list[0])
                wcscat_s(list, 48, t[T_SEP]);
            wcscat_s(list, 48, Parts[P.lang][p]);
        }
    if (list[0])
        swprintf(Note(out, max, &n, PERF_NOTE_RESTART)->text, 112, t[T_RESTART], list);
    for (p = 0; p < PM_PARTS; p++) {
        switch (P.part[p].status) {
        case PM_ST_FAILED:
            swprintf(Note(out, max, &n, PERF_NOTE_WARN)->text, 112, t[P.mode == PM_OFF ? T_NOTBACK : T_FAILED],
                     Parts[P.lang][p], P.part[p].error);
            break;
        case PM_ST_LOST:
            wcscpy_s(Note(out, max, &n, PERF_NOTE_WARN)->text, 112, t[T_LOST]);
            break;
        case PM_ST_REFUSED:
            swprintf(Note(out, max, &n, PERF_NOTE_WARN)->text, 112, t[T_REFUSED], P.part[p].error);
            break;
        case PM_ST_CONFLICT:
            wcscpy_s(Note(out, max, &n, PERF_NOTE_WARN)->text, 112, t[T_CONFLICT]);
            break;
        default:
            break;
        }
    }
    return n;
}

/* What the thread posts: wParam 0 and the exit code, or 1 and the Windows
 * error that kept rk-perfmode.exe from starting. */
static DWORD WINAPI Worker(void *arg)
{
    Job j = *(Job *)arg;
    SHELLEXECUTEINFOW e;
    WPARAM wp = 1;
    DWORD r;
    HRESULT co;

    free(arg);
    co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    memset(&e, 0, sizeof(e));
    e.cbSize = sizeof(e);
    e.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    e.hwnd = j.hwnd;
    e.lpVerb = L"runas";
    e.lpFile = P.helper;
    e.lpParameters = Words[j.mode];
    e.nShow = SW_HIDE;
    if (!ShellExecuteExW(&e)) {
        r = GetLastError();
    } else if (!e.hProcess) {
        r = ERROR_INVALID_HANDLE;
    } else {
        wp = 0;
        r = 4;                      /* still running: as "another one" */
        if (WaitForSingleObject(e.hProcess, 120000) == WAIT_OBJECT_0)
            GetExitCodeProcess(e.hProcess, &r);
        CloseHandle(e.hProcess);
    }
    if (SUCCEEDED(co))
        CoUninitialize();
    PostMessageW(j.hwnd, j.msg, wp, (LPARAM)r);
    return 0;
}

void PerfUiChoose(HWND hwnd, UINT msg, int mode)
{
    Job *j;
    HANDLE t;

    if (!P.shown || P.demo || P.busy || mode < 0 || mode >= PM_MODES)
        return;
    j = malloc(sizeof(*j));
    if (!j)
        return;
    j->hwnd = hwnd;
    j->msg = msg;
    j->mode = mode;
    P.result = RES_NONE;
    P.busy = TRUE;
    t = CreateThread(NULL, 0, Worker, j, 0, NULL);
    if (t) {
        CloseHandle(t);
    } else {
        free(j);
        P.busy = FALSE;
    }
}

void PerfUiDone(WPARAM wp, LPARAM lp)
{
    DWORD r = (DWORD)lp;

    P.busy = FALSE;
    P.resultError = r;
    if (wp)
        P.result = r == ERROR_CANCELLED ? RES_DECLINED : RES_NOSTART;
    else        /* rk-perfmode's exit code; 2 is in the record, per part */
        P.result = r == 0 || r == 2 ? RES_NONE : r == 4 ? RES_RUNNING : r == 5 ? RES_NORECORD
                 : r == 3 ? RES_DECLINED : RES_NOSTART;
    PerfUiRefresh();
}

void PerfUiDemo(int mode, BOOL chinese, unsigned restart, BOOL fanLost)
{
    int p;

    P.shown = P.demo = P.known = TRUE;
    P.lang = chinese != 0;
    P.mode = mode;
    P.restart = restart;
    for (p = 0; p < PM_PARTS; p++)
        P.part[p].here = TRUE;
    if (fanLost)
        P.part[PM_FAN].status = PM_ST_LOST;
}
