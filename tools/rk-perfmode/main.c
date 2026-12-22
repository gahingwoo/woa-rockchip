/*
 * rk-perfmode.exe - sets the performance mode; the one step of rk-monitor
 * that needs administrator rights
 *
 *   rk-perfmode performance | balanced | quiet   set that mode
 *   rk-perfmode off                              put every old value back
 *   rk-perfmode check                            change nothing: note what this
 *                                                board has and whether the last
 *                                                change arrived (at every start,
 *                                                task \RK3576\Performance mode)
 *
 * Exactly one of these five words is accepted: no path, no name and no
 * value comes from the caller, whatever it is. What it writes is fixed in
 * perfmode.c:
 *   - 19 processor settings of the active power plan (mains power);
 *   - GpuDvfs and GpuDvfsPreset in Device Parameters of the Rockchip GPU,
 *     only with a maliwddm that knows GpuDvfsPreset;
 *   - the firmware variable AcpiFanControl ("Fan Mode" in setup), only when
 *     it is there already;
 *   - its own record, HKLM\SOFTWARE\RK3576\PerfMode, which only
 *     administrators can write and every user can read. rk-monitor shows it.
 * It starts no other program, restarts no driver and not Windows.
 *
 * Exit: 0 done, 1 usage, 2 a part could not be set or put back (the record
 * says which), 3 not an administrator, 4 another one is running, 5 the
 * record could not be written.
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
#include <objbase.h>
#include <powrprof.h>
#include <cfgmgr32.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "perfmode.h"
#include "perfmode_reg.h"

#ifndef EFI_VARIABLE_RUNTIME_ACCESS
#define EFI_VARIABLE_RUNTIME_ACCESS 0x00000004
#endif

/* ------------------------------------------------------------ CPU */

static const GUID SubProcessor =
    { 0x54533251, 0x82be, 0x4824, { 0x96, 0xc1, 0x47, 0xb6, 0x0b, 0x74, 0x0d, 0x00 } };

static BOOL ToGuid(const wchar_t *s, GUID *g)
{
    wchar_t b[48];

    if (!s || wcslen(s) != 36)
        return FALSE;
    swprintf(b, 48, L"{%ls}", s);
    return SUCCEEDED(IIDFromString(b, g));
}

static void FromGuid(const GUID *g, wchar_t *s, size_t cch)
{
    wchar_t b[48];

    StringFromGUID2(g, b, 48);
    b[37] = 0;                      /* without the braces */
    wcsncpy_s(s, cch, b + 1, _TRUNCATE);
}

static BOOL CpuTarget(wchar_t *target, size_t cch)
{
    GUID *g = NULL;

    if (PowerGetActiveScheme(NULL, &g) != ERROR_SUCCESS || !g)
        return FALSE;
    FromGuid(g, target, cch);
    LocalFree(g);
    return TRUE;
}

static int CpuGone(const wchar_t *target)
{
    GUID want, g;
    DWORD sz;
    ULONG i;

    if (!ToGuid(target, &want))
        return 1;
    for (i = 0; ; i++) {
        sz = sizeof(g);
        if (PowerEnumerate(NULL, NULL, NULL, ACCESS_SCHEME, i, (UCHAR *)&g, &sz) != ERROR_SUCCESS)
            return i != 0;          /* no list at all: say nothing */
        if (IsEqualGUID(&g, &want))
            return 0;
    }
}

static uint32_t CpuRead(const wchar_t *target, int item, PmVal *v)
{
    GUID plan, set;
    DWORD x = 0, e;

    if (!ToGuid(target, &plan) || !ToGuid(PmParts[PM_CPU].items[item].guid, &set))
        return ERROR_INVALID_DATA;
    e = PowerReadACValueIndex(NULL, &plan, &SubProcessor, &set, &x);
    v->has = e == ERROR_SUCCESS;
    v->v = x;
    return e == ERROR_FILE_NOT_FOUND ? 0 : e;
}

static uint32_t CpuWrite(const wchar_t *target, int item, const PmVal *v)
{
    GUID plan, set;

    if (!v->has || !ToGuid(target, &plan) || !ToGuid(PmParts[PM_CPU].items[item].guid, &set))
        return ERROR_INVALID_DATA;
    return PowerWriteACValueIndex(NULL, &plan, &SubProcessor, &set, v->v);
}

/* Windows reads a changed plan when it is activated; one that is not the
 * active one stays inactive. */
static uint32_t CpuCommit(const wchar_t *target)
{
    wchar_t now[PM_TARGET_CCH];
    GUID plan;

    if (!CpuTarget(now, PM_TARGET_CCH) || _wcsicmp(now, target) || !ToGuid(target, &plan))
        return 0;
    return PowerSetActiveScheme(NULL, &plan);
}

/* ------------------------------------------------------------ GPU */

static BOOL GpuIdOk(const wchar_t *id)
{
    return !_wcsnicmp(id, L"ACPI\\RKCP7402\\", 14) || !_wcsnicmp(id, L"ACPI\\RKCP7410\\", 14);
}

static uint32_t GpuOpen(const wchar_t *id, REGSAM access, HKEY *key)
{
    wchar_t b[PM_TARGET_CCH];
    DEVINST dev;
    CONFIGRET cr;

    if (!GpuIdOk(id))
        return ERROR_INVALID_DATA;
    wcsncpy_s(b, PM_TARGET_CCH, id, _TRUNCATE);
    /* also when it is not running now, so that a restore reaches it */
    cr = CM_Locate_DevNodeW(&dev, b, CM_LOCATE_DEVNODE_PHANTOM);
    if (cr == CR_SUCCESS)
        cr = CM_Open_DevNode_Key(dev, access, 0, RegDisposition_OpenExisting, key, CM_REGISTRY_HARDWARE);
    return cr == CR_SUCCESS ? 0 : CM_MapCrToWin32Err(cr, ERROR_GEN_FAILURE);
}

static BOOL GpuTrace(HKEY key, const wchar_t *name, DWORD *v)
{
    DWORD sz = sizeof(*v);

    return RegGetValueW(key, L"maliwddm", name, RRF_RT_REG_DWORD, NULL, v, &sz) == ERROR_SUCCESS;
}

/* The adapter maliwddm runs, if that maliwddm follows GpuDvfsPreset: what it
 * traced at its start says so. The RK3588's traces GpuDvfsPreset always; the
 * RK3576's traces GpuDvfs always, and never had it without the presets. */
static BOOL GpuTarget(wchar_t *target, size_t cch)
{
    wchar_t cls[] = L"{4d36e968-e325-11ce-bfc1-08002be10318}", list[2048], svc[32], *id;
    ULONG sz;
    DEVINST dev;
    HKEY key;
    DWORD v;
    BOOL ok;

    if (CM_Get_Device_ID_ListW(cls, list, 2048, CM_GETIDLIST_FILTER_CLASS | CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS)
        return FALSE;
    for (id = list; *id; id += wcslen(id) + 1) {
        if (!GpuIdOk(id) || wcslen(id) >= cch || CM_Locate_DevNodeW(&dev, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
            continue;
        sz = sizeof(svc);
        if (CM_Get_DevNode_Registry_PropertyW(dev, CM_DRP_SERVICE, NULL, svc, &sz, 0) != CR_SUCCESS ||
            _wcsicmp(svc, L"maliwddm"))
            continue;
        if (GpuOpen(id, KEY_QUERY_VALUE, &key))
            continue;
        ok = GpuTrace(key, _wcsnicmp(id, L"ACPI\\RKCP7402\\", 14) ? L"GpuDvfsPreset" : L"GpuDvfs", &v);
        RegCloseKey(key);
        if (ok) {
            wcscpy_s(target, cch, id);
            return TRUE;
        }
    }
    return FALSE;
}

static int GpuGone(const wchar_t *target)
{
    wchar_t b[PM_TARGET_CCH];
    DEVINST dev;

    if (!GpuIdOk(target))
        return 1;
    wcsncpy_s(b, PM_TARGET_CCH, target, _TRUNCATE);
    return CM_Locate_DevNodeW(&dev, b, CM_LOCATE_DEVNODE_PHANTOM) == CR_NO_SUCH_DEVNODE;
}

static uint32_t GpuRead(const wchar_t *target, int item, PmVal *v)
{
    HKEY key;
    DWORD x = 0, type = 0, sz = sizeof(x);
    LONG r;
    uint32_t e = GpuOpen(target, KEY_QUERY_VALUE, &key);

    if (e)
        return e;
    r = RegQueryValueExW(key, PmParts[PM_GPU].items[item].name, NULL, &type, (BYTE *)&x, &sz);
    RegCloseKey(key);
    v->has = 0;
    if (r == ERROR_FILE_NOT_FOUND)
        return 0;
    /* something else than a number: it could not be put back, so hands off */
    if (r == ERROR_MORE_DATA || (r == ERROR_SUCCESS && (type != REG_DWORD || sz != sizeof(x))))
        return ERROR_INVALID_DATATYPE;
    if (r != ERROR_SUCCESS)
        return (uint32_t)r;
    v->has = 1;
    v->v = x;
    return 0;
}

static uint32_t GpuWrite(const wchar_t *target, int item, const PmVal *v)
{
    const wchar_t *name = PmParts[PM_GPU].items[item].name;
    HKEY key;
    DWORD x = v->v;
    LONG r;
    uint32_t e = GpuOpen(target, KEY_SET_VALUE, &key);

    if (e)
        return e;
    r = v->has ? RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&x, sizeof(x)) : RegDeleteValueW(key, name);
    RegCloseKey(key);
    return r == ERROR_FILE_NOT_FOUND && !v->has ? 0 : (uint32_t)r;
}

static uint32_t GpuCommit(const wchar_t *target)
{
    HKEY key;
    uint32_t e = GpuOpen(target, KEY_QUERY_VALUE, &key);

    if (!e) {
        e = (uint32_t)RegFlushKey(key);
        RegCloseKey(key);
    }
    return e;
}

/* ------------------------------------------------------------ fan */

/* the setup formsets of the RK3576's and the RK3588's firmware */
static const wchar_t *const FanGuids[] = {
    L"{8b4f2e3d-ac5e-4f9b-c2d6-3e7e9f1b4d8c}",
    L"{10f41c33-a468-42cd-85ee-7043213f73a3}",
};
#define FAN_VAR L"AcpiFanControl"
#define FAN_MAX 4                   /* ACPI_FAN_MODE_MAX */

static BOOL FanGuidOk(const wchar_t *g)
{
    size_t i;

    for (i = 0; i < ARRAYSIZE(FanGuids); i++)
        if (!wcscmp(g, FanGuids[i]))
            return TRUE;
    return FALSE;
}

static uint32_t FanGet(const wchar_t *guid, BYTE *v, DWORD *attr)
{
    BYTE b[8];
    DWORD n;

    if (!FanGuidOk(guid))
        return ERROR_INVALID_DATA;
    *attr = 0;
    n = GetFirmwareEnvironmentVariableExW(FAN_VAR, guid, b, sizeof(b), attr);
    if (n == 0)
        return GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
    /* a firmware with another meaning for it: not ours to change */
    if (n != 1 || b[0] > FAN_MAX || !(*attr & EFI_VARIABLE_RUNTIME_ACCESS))
        return ERROR_INVALID_DATA;
    *v = b[0];
    return 0;
}

static BOOL FanTarget(wchar_t *target, size_t cch)
{
    size_t i;
    BYTE v;
    DWORD attr;

    for (i = 0; i < ARRAYSIZE(FanGuids); i++)
        if (!FanGet(FanGuids[i], &v, &attr)) {
            wcscpy_s(target, cch, FanGuids[i]);
            return TRUE;
        }
    return FALSE;
}

static uint32_t FanWrite(const wchar_t *target, const PmVal *v)
{
    BYTE b;
    DWORD attr;
    uint32_t e = FanGet(target, &b, &attr);

    if (e)
        return e;
    if (!v->has || v->v > FAN_MAX)
        return ERROR_INVALID_DATA;
    b = (BYTE)v->v;
    if (!SetFirmwareEnvironmentVariableExW(FAN_VAR, target, &b, sizeof(b), attr))
        return GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
    return 0;
}

/* ------------------------------------------------------------ PmOps */

static int OpFind(void *ctx, int p, wchar_t *target, size_t cch)
{
    (void)ctx;
    return p == PM_CPU ? CpuTarget(target, cch) : p == PM_GPU ? GpuTarget(target, cch) : FanTarget(target, cch);
}

static int OpGone(void *ctx, int p, const wchar_t *target)
{
    (void)ctx;
    return p == PM_CPU ? CpuGone(target) : p == PM_GPU ? GpuGone(target) : !FanGuidOk(target);
}

static uint32_t OpRead(void *ctx, int p, const wchar_t *target, int item, PmVal *v)
{
    BYTE b = 0;
    DWORD attr;
    uint32_t e;

    (void)ctx;
    if (p == PM_CPU)
        return CpuRead(target, item, v);
    if (p == PM_GPU)
        return GpuRead(target, item, v);
    e = FanGet(target, &b, &attr);
    v->has = !e;
    v->v = b;
    return e;
}

static uint32_t OpWrite(void *ctx, int p, const wchar_t *target, int item, const PmVal *v)
{
    (void)ctx;
    return p == PM_CPU ? CpuWrite(target, item, v) : p == PM_GPU ? GpuWrite(target, item, v) : FanWrite(target, v);
}

static uint32_t OpCommit(void *ctx, int p, const wchar_t *target)
{
    (void)ctx;
    return p == PM_CPU ? CpuCommit(target) : p == PM_GPU ? GpuCommit(target) : 0;
}

/* perf-preset.ps1 keeps its own old values: two sets of them would restore
 * each other's presets */
static int OpConflict(void *ctx, int p)
{
    wchar_t dir[MAX_PATH], f[MAX_PATH + 64];

    (void)ctx;
    if (p != PM_CPU || SHGetFolderPathW(NULL, CSIDL_COMMON_APPDATA, NULL, SHGFP_TYPE_CURRENT, dir) != S_OK)
        return 0;
    swprintf(f, ARRAYSIZE(f), L"%ls\\RK3576\\perf-preset-backup.json", dir);
    return GetFileAttributesW(f) != INVALID_FILE_ATTRIBUTES;
}

static uint32_t OpRefused(void *ctx, int p, const wchar_t *target)
{
    HKEY key;
    DWORD v = 0;

    (void)ctx;
    if (p != PM_GPU || GpuOpen(target, KEY_QUERY_VALUE, &key))
        return 0;
    if (!GpuTrace(key, L"GpuDvfsOff", &v))
        v = 0;
    RegCloseKey(key);
    return v;
}

/* ------------------------------------------------------------ the record */

static LONG g_regErr;

static void Put(HKEY k, const wchar_t *name, DWORD v)
{
    LONG r = RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof(v));

    if (r && !g_regErr)
        g_regErr = r;
}

static DWORD Get(HKEY k, const wchar_t *sub, const wchar_t *name, DWORD dflt)
{
    DWORD v, sz = sizeof(v);

    return RegGetValueW(k, sub, name, RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS ? v : dflt;
}

static LONG Create(HKEY parent, const wchar_t *sub, DWORD opt, HKEY *k)
{
    return RegCreateKeyExW(parent, sub, 0, NULL, opt, KEY_READ | KEY_WRITE | DELETE | KEY_WOW64_64KEY, NULL, k, NULL);
}

static void SavePart(HKEY root, int p, const PmPart *t)
{
    HKEY k, o;
    LONG r;
    int i;
    wchar_t was[PM_TARGET_CCH] = L"";
    DWORD sz = sizeof(was);

    if ((r = Create(root, PmParts[p].name, 0, &k)) != 0) {
        if (!g_regErr)
            g_regErr = r;
        return;
    }
    RegGetValueW(k, NULL, PM_REG_TARGET, RRF_RT_REG_SZ, NULL, was, &sz);
    if (!t->saved) {
        Put(k, PM_REG_SAVED, 0);
        RegDeleteTreeW(k, PM_REG_OLD);
        RegDeleteValueW(k, PM_REG_TARGET);
    } else if (!Get(k, NULL, PM_REG_SAVED, 0) || wcscmp(was, t->target)) {
        /* Saved last: a half-written set of old values does not count */
        Put(k, PM_REG_SAVED, 0);
        RegDeleteTreeW(k, PM_REG_OLD);
        r = Create(k, PM_REG_OLD, 0, &o);
        if (!r) {
            for (i = 0; i < PmParts[p].n; i++)
                if (t->old[i].has)
                    Put(o, PmParts[p].items[i].name, t->old[i].v);
            RegCloseKey(o);
            r = RegSetValueExW(k, PM_REG_TARGET, 0, REG_SZ, (const BYTE *)t->target,
                               (DWORD)((wcslen(t->target) + 1) * sizeof(wchar_t)));
        }
        if (r && !g_regErr)
            g_regErr = r;
        if (!g_regErr)
            Put(k, PM_REG_SAVED, 1);
    }
    Put(k, PM_REG_HERE, (DWORD)(t->here != 0));
    Put(k, PM_REG_ERROR, t->error);
    Put(k, PM_REG_STATUS, (DWORD)t->status);
    RegCloseKey(k);
}

static uint32_t OpSave(void *ctx, const PmState *s)
{
    HKEY root, b;
    wchar_t n[64];
    int p, i;

    (void)ctx;
    g_regErr = Create(HKEY_LOCAL_MACHINE, PM_REG_KEY, 0, &root);
    if (g_regErr)
        return (uint32_t)g_regErr;
    for (p = 0; p < PM_PARTS; p++)
        SavePart(root, p, &s->part[p]);
    Put(root, PM_REG_LASTMODE, (DWORD)s->lastMode);
    Put(root, PM_REG_MODE, (DWORD)s->mode);
    /* volatile: gone at the next start, and with it "restart to apply" */
    if (!g_regErr && !(g_regErr = Create(root, PM_REG_BOOT, REG_OPTION_VOLATILE, &b))) {
        for (p = 0; p < PM_PARTS; p++) {
            if (!s->part[p].bootKnown)
                continue;
            for (i = 0; i < PmParts[p].n; i++)
                if (s->part[p].boot[i].has)
                    Put(b, PmParts[p].items[i].name, s->part[p].boot[i].v);
            swprintf(n, 64, L"%lsKnown", PmParts[p].name);
            Put(b, n, 1);
        }
        Put(b, PM_REG_RESTART, s->restart);
        RegCloseKey(b);
    }
    if (!g_regErr)
        g_regErr = RegFlushKey(root);
    RegCloseKey(root);
    return (uint32_t)g_regErr;
}

static void Load(PmState *s)
{
    HKEY root, o, b = NULL;
    wchar_t sub[64], n[64];
    DWORD sz, v;
    int p, i;

    memset(s, 0, sizeof(*s));
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PM_REG_KEY, 0, KEY_READ | KEY_WOW64_64KEY, &root) != ERROR_SUCCESS)
        return;
    v = Get(root, NULL, PM_REG_MODE, 0);
    s->mode = v < PM_MODES ? (int)v : PM_OFF;
    v = Get(root, NULL, PM_REG_LASTMODE, 0);
    s->lastMode = v < PM_MODES ? (int)v : PM_OFF;
    if (RegOpenKeyExW(root, PM_REG_BOOT, 0, KEY_READ, &b) != ERROR_SUCCESS)
        b = NULL;
    s->checked = b != NULL;
    for (p = 0; p < PM_PARTS; p++) {
        PmPart *t = &s->part[p];

        v = Get(root, PmParts[p].name, PM_REG_STATUS, 0);
        t->status = v < PM_ST_COUNT ? (int)v : PM_ST_NONE;
        t->error = Get(root, PmParts[p].name, PM_REG_ERROR, 0);
        sz = sizeof(t->target);
        swprintf(sub, 64, L"%ls\\%ls", PmParts[p].name, PM_REG_OLD);
        if (Get(root, PmParts[p].name, PM_REG_SAVED, 0) == 1 &&
            RegGetValueW(root, PmParts[p].name, PM_REG_TARGET, RRF_RT_REG_SZ, NULL, t->target, &sz) == ERROR_SUCCESS &&
            RegOpenKeyExW(root, sub, 0, KEY_READ, &o) == ERROR_SUCCESS) {
            for (i = 0; i < PmParts[p].n; i++) {
                sz = sizeof(v);
                if (RegGetValueW(o, NULL, PmParts[p].items[i].name, RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS) {
                    t->old[i].has = 1;
                    t->old[i].v = v;
                }
            }
            RegCloseKey(o);
            t->saved = 1;
        }
        swprintf(n, 64, L"%lsKnown", PmParts[p].name);
        if (b && Get(b, NULL, n, 0)) {
            t->bootKnown = 1;
            for (i = 0; i < PmParts[p].n; i++) {
                sz = sizeof(v);
                if (RegGetValueW(b, NULL, PmParts[p].items[i].name, RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS) {
                    t->boot[i].has = 1;
                    t->boot[i].v = v;
                }
            }
        }
    }
    if (b)
        RegCloseKey(b);
    RegCloseKey(root);
}

/* ------------------------------------------------------------ main */

static BOOL IsAdmin(void)
{
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID admins;
    BOOL yes = FALSE;

    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins)) {
        if (!CheckTokenMembership(NULL, admins, &yes))
            yes = FALSE;
        FreeSid(admins);
    }
    return yes;
}

/* Firmware variables need it; an administrator holds it, switched off. */
static void FirmwarePrivilege(void)
{
    TOKEN_PRIVILEGES tp;
    HANDLE t;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &t))
        return;
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, SE_SYSTEM_ENVIRONMENT_NAME, &tp.Privileges[0].Luid))
        AdjustTokenPrivileges(t, FALSE, &tp, 0, NULL, NULL);
    CloseHandle(t);
}

static void Print(const PmState *s)
{
    static const wchar_t *const st[PM_ST_COUNT] = {
        L"not set", L"set", L"failed", L"not kept by the firmware", L"refused by the driver", L"perf-preset.ps1 is in use",
    };
    int p, i;

    wprintf(L"mode %ls\n", PmModeNames[s->mode]);
    for (p = 0; p < PM_PARTS; p++) {
        const PmPart *t = &s->part[p];

        wprintf(L"%-4ls %ls, %ls", PmParts[p].name, t->here ? L"here" : L"not here", st[t->status]);
        if (t->error)
            wprintf(L" (%lu)", (unsigned long)t->error);
        wprintf(L"%ls\n", s->restart & (1u << p) ? L", restart Windows to apply" : L"");
        if (!t->saved)
            continue;
        wprintf(L"     old values of %ls:", t->target);
        for (i = 0; i < PmParts[p].n; i++) {
            if (t->old[i].has)
                wprintf(L" %ls=%lu", PmParts[p].items[i].name, (unsigned long)t->old[i].v);
            else
                wprintf(L" %ls=none", PmParts[p].items[i].name);
        }
        wprintf(L"\n");
    }
}

int wmain(int argc, wchar_t **argv)
{
    static PmState s;
    static const PmOps ops = {
        NULL, OpFind, OpGone, OpRead, OpWrite, OpCommit, OpConflict, OpRefused, OpSave,
    };
    HANDLE m;
    DWORD w;
    int mode, check, rc = 0;

    check = argc == 2 && !wcscmp(argv[1], L"check");
    mode = argc == 2 ? PmParseMode(argv[1]) : -1;
    if (!check && mode < 0) {
        fwprintf(stderr, L"usage: rk-perfmode performance | balanced | quiet | off | check\n");
        return 1;
    }
    if (!IsAdmin()) {
        fwprintf(stderr, L"rk-perfmode: needs an administrator\n");
        return 3;
    }
    m = CreateMutexW(NULL, FALSE, L"Global\\RkPerfMode");
    w = m ? WaitForSingleObject(m, 15000) : WAIT_FAILED;
    if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) {
        fwprintf(stderr, L"rk-perfmode: another one is running\n");
        return 4;
    }
    FirmwarePrivilege();
    Load(&s);
    if (check) {
        PmCheck(&ops, &s);
        if (OpSave(NULL, &s))
            rc = 5;
    } else {
        int bad = PmApply(&ops, &s, mode);
        rc = bad < 0 ? 5 : bad ? 2 : 0;
    }
    if (rc == 5)
        fwprintf(stderr, L"rk-perfmode: HKLM\\%ls was not written (error %ld)\n", PM_REG_KEY, g_regErr);
    Print(&s);
    ReleaseMutex(m);
    CloseHandle(m);
    return rc;
}
