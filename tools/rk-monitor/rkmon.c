/*
 * rk-monitor - a tray monitor for Rockchip boards (RK3576, RK3588) under
 * Windows on Arm
 *
 * A tray icon (the hottest ACPI thermal zone, in degrees) with a tooltip,
 * and a small popup with CPU, GPU and NPU state, refreshed every second.
 * Everything comes from performance counters through PDH:
 *
 *   CPU  \Processor(*)\% Processor Time, per cluster (the efficiency
 *        classes Windows reports, else cores 0-3 and 4-7 of an 8-core SoC),
 *        named after the core (MIDR part number in the registry's
 *        CentralProcessor\N\Identifier: A53/A72 on the RK3576, A55/A76 on
 *        the RK3588);
 *        \Processor Information(*)\Processor Frequency;
 *        \Thermal Zone Information(*)\High Precision Temperature (tenths of
 *        a kelvin; WMI's MSAcpi_ThermalZoneTemperature is a stale cache on
 *        these boards, the counter is not), each zone named after the TSADC
 *        channel the firmware gives it (SocZones: the SoC comes from the
 *        processor name the firmware puts in SMBIOS, "Rockchip RK3588")
 *   GPU  \GPU Engine(*)\Utilization Percentage, summed per engine and shown
 *        per engine type, as Task Manager does; \GPU Adapter Memory(*);
 *        both only for the Mali adapter (found by name through DXGI, matched
 *        by its LUID in the instance names): without maliwddm the only
 *        adapter is Microsoft's Basic Render Driver, which renders on the
 *        CPU, and its numbers are not the GPU's;
 *        \RK3576 GPU\Temperature (C) and Clock (MHz) from maliwddm (the
 *        set keeps that name on every SoC); a clock of 0 is "not known",
 *        and without the set the GPU's thermal zone stands in
 *   NPU  \RK3576 NPU(*)\% Busy Time and Jobs/sec from rknpu.sys (the KMDF
 *        driver, RK3576 and RK3588); else, for rknpumcdm (the RK3588's MCDM
 *        driver, 24H2 and later), the GPU Engine instances whose engine type
 *        names an NPU ("rk3588 npu core 0"), summed per engine as Task
 *        Manager does, and that adapter's GPU Adapter Memory
 *
 * A counter set that is not there is shown as such ("not reported", "driver
 * has no counters") and looked for again every 30 seconds.
 *
 * The desktop widget (tray menu, "Desktop widget") is a small panel on the
 * desktop itself: a child of the window that holds the desktop icons, so it
 * stays below every application and stays visible on Win+D. Semi-transparent
 * (a per-pixel alpha layered window), draggable, its position remembered,
 * optionally click-through; it is redrawn only when its text or graphs change.
 *
 *   rk-monitor.exe              tray icon; left click: the popup, right click:
 *                               the menu (desktop widget, start with Windows, exit)
 *   rk-monitor.exe --autostart  the same, started at logon: exits quietly if
 *                               one is already running; shows "..." and takes
 *                               its first sample after 5 s, and runs in
 *                               background mode for its first minute
 *   rk-monitor.exe --once       print one sample as text and exit
 *   rk-monitor.exe --shot ...   draw the popup into a file, for CI (Shot)
 *
 * The performance mode choice (popup and tray menu): perfui.c; the rights it
 * needs are ../rk-perfmode's.
 *
 * Tray menu, auto-switch to headphones (on by default; the item's label is
 * Chinese, "zi dong qie huan er ji", written as \u escapes in MenuShow):
 * when a plug goes into the board's headphone jack the headphones become the
 * default playback device, and the previous one comes back on unplug
 * (audioswitch.cpp; it uses an undocumented interface, see there).
 *
 * Settings: HKCU\Software\RK3576\Monitor (Widget, WidgetClickThrough,
 * WidgetX, WidgetY, AutoSwitchHeadphones); a value missing there is read from
 * HKLM\Software\RK3576\Monitor, which the installer sets (Widget = 1).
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
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#define COBJMACROS
#include <dxgi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>

#include "audioswitch.h"
#include "perfui.h"

#define APP_NAME        L"Rockchip Monitor"
#define APP_CLASS       L"Rk3576MonitorPopup"
#define APP_MUTEX       L"Local\\Rk3576MonitorSingleInstance"
#define RUN_KEY         L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_VALUE       L"RK3576 Monitor"

#define WM_TRAY         (WM_APP + 1)
#define WM_SHOWPOPUP    (WM_APP + 2)
#define WM_AUDIOSWITCH  (WM_APP + 3)     /* an audio endpoint changed state */
#define WM_PERFMODE     (WM_APP + 4)     /* rk-perfmode.exe is done */
#define TIMER_SAMPLE    1
#define SAMPLE_MS       1000
#define RETRY_TICKS     30
#define TRAY_ID         1

#define IDM_SHOW        100
#define IDM_AUTOSTART   101
#define IDM_EXIT        102
#define IDM_CLICKTHRU   104
#define IDM_AUDIOSWITCH 105
#define IDM_PLACE_DESKTOP 106
#define IDM_PLACE_TOP   107
#define IDM_PLACE_DEMAND 108
#define IDM_VIEWCOMPACT 109
#define IDM_PERF        120     /* + PM_OFF..PM_QUIET */
#define HOTKEY_ID       1

#define SET_KEY         L"Software\\RK3576\\Monitor"
#define WIDGET_CLASS    L"Rk3576MonitorWidget"
#define WIDGET_W        250         /* DIP */

#define HIST            60          /* sparkline samples */
#define MAX_CPU         64
#define MAX_TZ          8
#define MAX_ENG         64
#define MAX_ROWS        48
#define MAX_NPU         4
#define POPUP_W         360         /* DIP */

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#define RK_DWMWCP_ROUND 2

/* ------------------------------------------------------------ PDH */

typedef struct {
    const wchar_t *paths[2];        /* tried in order: "(*)" and plain forms */
    PDH_HCOUNTER h;
    BOOL ok;                        /* added to the query */
    BOOL wild;                      /* the path that worked has "(*)" */
} Ctr;

enum {
    C_CPU, C_FREQ, C_PARK, C_TZ, C_GPU_ENG, C_GPU_DED, C_GPU_SH,
    C_GPU_TEMP, C_GPU_CLK, C_GPU_BUSY, C_GPU_THR, C_NPU_BUSY, C_NPU_JOBS, C_COUNT
};

static Ctr g_ctr[C_COUNT] = {
    /* use = 100 - % Idle Time, not % Processor Time: for a core Windows has
     * parked (CPPC firmware, an idle A76 cluster) % Processor Time reads
     * 100 while % Idle Time, % C1 Time and % Processor Utility say idle */
    [C_CPU]      = { { L"\\Processor(*)\\% Idle Time" }, NULL, FALSE, FALSE },
    [C_PARK]     = { { L"\\Processor Information(*)\\Parking Status" }, NULL, FALSE, FALSE },
    [C_FREQ]     = { { L"\\Processor Information(*)\\Processor Frequency" }, NULL, FALSE, FALSE },
    [C_TZ]       = { { L"\\Thermal Zone Information(*)\\High Precision Temperature" }, NULL, FALSE, FALSE },
    [C_GPU_ENG]  = { { L"\\GPU Engine(*)\\Utilization Percentage" }, NULL, FALSE, FALSE },
    [C_GPU_DED]  = { { L"\\GPU Adapter Memory(*)\\Dedicated Usage" }, NULL, FALSE, FALSE },
    [C_GPU_SH]   = { { L"\\GPU Adapter Memory(*)\\Shared Usage" }, NULL, FALSE, FALSE },
    /* maliwddm: one instance, "gpu0"; the plain form in case it becomes a single-instance set */
    [C_GPU_TEMP] = { { L"\\RK3576 GPU(*)\\Temperature (C)", L"\\RK3576 GPU\\Temperature (C)" }, NULL, FALSE, FALSE },
    [C_GPU_CLK]  = { { L"\\RK3576 GPU(*)\\Clock (MHz)", L"\\RK3576 GPU\\Clock (MHz)" }, NULL, FALSE, FALSE },
    [C_GPU_BUSY] = { { L"\\RK3576 GPU(*)\\% busy", L"\\RK3576 GPU\\% busy" }, NULL, FALSE, FALSE },
    [C_GPU_THR]  = { { L"\\RK3576 GPU(*)\\Throttled", L"\\RK3576 GPU\\Throttled" }, NULL, FALSE, FALSE },
    [C_NPU_BUSY] = { { L"\\RK3576 NPU(*)\\% Busy Time" }, NULL, FALSE, FALSE },
    [C_NPU_JOBS] = { { L"\\RK3576 NPU(*)\\Jobs/sec" }, NULL, FALSE, FALSE },
};

static PDH_HQUERY g_query;

static void CtrTryAdd(Ctr *c)
{
    int i;

    if (c->ok)
        return;
    for (i = 0; i < 2 && c->paths[i]; i++) {
        if (PdhAddEnglishCounterW(g_query, c->paths[i], 0, &c->h) == ERROR_SUCCESS) {
            c->ok = TRUE;
            c->wild = wcsstr(c->paths[i], L"(*)") != NULL;
            return;
        }
    }
}

static void CtrAddMissing(void)
{
    int i;

    for (i = 0; i < C_COUNT; i++)
        CtrTryAdd(&g_ctr[i]);
}

/* The instances of a wildcard counter, valid values only. Caller frees. */
static PDH_FMT_COUNTERVALUE_ITEM_W *CtrArray(Ctr *c, DWORD *n, DWORD fmt)
{
    DWORD bytes = 0, count = 0;
    PDH_FMT_COUNTERVALUE_ITEM_W *items;
    PDH_STATUS st;

    *n = 0;
    if (!c->ok)
        return NULL;
    st = PdhGetFormattedCounterArrayW(c->h, fmt, &bytes, &count, NULL);
    if (st != (PDH_STATUS)PDH_MORE_DATA || bytes == 0)
        return NULL;
    items = (PDH_FMT_COUNTERVALUE_ITEM_W *)malloc(bytes);
    if (!items)
        return NULL;
    if (PdhGetFormattedCounterArrayW(c->h, fmt, &bytes, &count, items) != ERROR_SUCCESS) {
        free(items);
        return NULL;
    }
    *n = count;
    return items;
}

static BOOL ItemValid(const PDH_FMT_COUNTERVALUE_ITEM_W *it)
{
    return it->FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || it->FmtValue.CStatus == PDH_CSTATUS_NEW_DATA;
}

/* A single value: the plain counter, or the largest instance of a "(*)" one. */
static BOOL CtrOne(Ctr *c, double *v)
{
    PDH_FMT_COUNTERVALUE fv;
    PDH_FMT_COUNTERVALUE_ITEM_W *it;
    DWORD n, i;
    BOOL got = FALSE;

    if (!c->ok)
        return FALSE;
    if (!c->wild) {
        if (PdhGetFormattedCounterValue(c->h, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, NULL, &fv) != ERROR_SUCCESS ||
            (fv.CStatus != PDH_CSTATUS_VALID_DATA && fv.CStatus != PDH_CSTATUS_NEW_DATA))
            return FALSE;
        *v = fv.doubleValue;
        return TRUE;
    }
    it = CtrArray(c, &n, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100);
    for (i = 0; i < n; i++) {
        if (ItemValid(&it[i]) && (!got || it[i].FmtValue.doubleValue > *v)) {
            *v = it[i].FmtValue.doubleValue;
            got = TRUE;
        }
    }
    free(it);
    return got;
}

/* ------------------------------------------------------------ model */

typedef struct {
    double v[HIST];
    int n, head;
} Series;

static void SeriesPush(Series *s, double v)
{
    s->v[s->head] = v;
    s->head = (s->head + 1) % HIST;
    if (s->n < HIST)
        s->n++;
}

typedef struct {
    wchar_t name[32];               /* "TZ05" */
    const wchar_t *what;            /* "GPU", from SocZones; NULL if unknown */
    int group;                      /* ZG_* */
    double celsius;
} Zone;

enum { ZG_NONE, ZG_CPU, ZG_GPU, ZG_NPU, ZG_SOC };

typedef struct {
    wchar_t label[40];
    wchar_t core[8];                /* "A55", for the widget */
    ULONG64 mask;                   /* logical processors 0..63 of group 0 */
    double usage;
    double mhz;
    BOOL usageOk, mhzOk, parked;
    Series hist;
} Cluster;

typedef struct {
    wchar_t name[16];
    double busy, jobs;
    BOOL busyOk, jobsOk;
    Series hist;
} NpuCore;

static struct {
    Cluster cl[2];
    int ncl;
    Zone tz[MAX_TZ];
    int ntz;
    BOOL tzOk;

    BOOL gpuOk;                     /* GPU Engine counters exist */
    double gpu;                     /* busiest engine */
    wchar_t gpuTypes[96];
    Series gpuHist;
    BOOL memOk;
    double gpuDed, gpuShared;
    BOOL gpuTempOk, gpuClkOk, gpuSetOk, gpuBusyOk, gpuThrOk;
    BOOL gpuTempZone;               /* gpuTemp is the GPU's thermal zone */
    double gpuTemp, gpuClk, gpuBusy, gpuThr;

    BOOL npuSet;                    /* rknpu's counter set exists */
    BOOL npuMcdm;                   /* the cores are rknpumcdm's engines */
    NpuCore npu[MAX_NPU];
    int nnpu;
    BOOL npuMemOk;
    double npuMem;                  /* MCDM: the adapter's shared usage */
    double npuTemp;

    Series cpuAll, npuAll;          /* the widget's graphs */
} M;

typedef enum { R_HEAD, R_ROW, R_NOTE, R_MODES } RowKind;

typedef struct {
    RowKind kind;
    wchar_t label[48];
    wchar_t value[112];
    const Series *spark;
    BOOL warn, strong;
} Row;

static Row g_rows[MAX_ROWS];
static int g_nrows;
static wchar_t g_tip[128];
static double g_hottest;
static BOOL g_hottestOk;

/* ------------------------------------------------------------ the SoC */

/* "RK3588" from the processor name the firmware puts in SMBIOS ("Rockchip
 * RK3588"), else "Rockchip". */
static wchar_t g_soc[16] = L"Rockchip";

static BOOL RegCpuString(int cpu, const wchar_t *value, wchar_t *out, DWORD cch)
{
    wchar_t key[96];
    DWORD bytes = cch * sizeof(wchar_t);

    swprintf(key, 96, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\%d", cpu);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_SZ, NULL, out, &bytes) != ERROR_SUCCESS)
        return FALSE;
    out[cch - 1] = 0;
    return TRUE;
}

static void SocInit(void)
{
    wchar_t name[128];
    const wchar_t *p;
    int n = 0;

    if (!RegCpuString(0, L"ProcessorNameString", name, 128))
        return;
    for (p = name; *p; p++)
        if ((p[0] == L'R' || p[0] == L'r') && (p[1] == L'K' || p[1] == L'k') && iswdigit(p[2]))
            break;
    if (!*p)
        return;
    g_soc[n++] = L'R';
    g_soc[n++] = L'K';
    for (p += 2; iswalnum(*p) && n < 15; p++)
        g_soc[n++] = towupper(*p);
    g_soc[n] = 0;
}

/* The thermal zones the firmware publishes, one per TSADC channel, in
 * channel order (edk2-rk3576 Silicon/Rockchip/RK3576/AcpiTables/Thermal.asl,
 * edk2-rk3588 tspi4m Thermal.asl). */
typedef struct {
    const wchar_t *soc, *zone, *what;
    int group;
} ZoneName;

static const ZoneName SocZones[] = {
    { L"RK3576", L"TZ00", L"SoC centre", ZG_SOC },
    { L"RK3576", L"TZ01", L"Big cores", ZG_CPU },
    { L"RK3576", L"TZ02", L"Little cores", ZG_CPU },
    { L"RK3588", L"TZ00", L"SoC top", ZG_SOC },
    { L"RK3588", L"TZ01", L"Big 0-1", ZG_CPU },
    { L"RK3588", L"TZ02", L"Big 2-3", ZG_CPU },
    { L"RK3588", L"TZ03", L"Little cores", ZG_CPU },
    { L"RK3588", L"TZ04", L"SoC centre", ZG_SOC },
    { L"RK3588", L"TZ05", L"GPU", ZG_GPU },
    { L"RK3588", L"TZ06", L"NPU", ZG_NPU },
};

static void ZoneNameOf(Zone *z)
{
    size_t i;

    z->what = NULL;
    z->group = ZG_NONE;
    for (i = 0; i < sizeof(SocZones) / sizeof(SocZones[0]); i++)
        if (!_wcsicmp(SocZones[i].soc, g_soc) && !_wcsicmp(SocZones[i].zone, z->name)) {
            z->what = SocZones[i].what;
            z->group = SocZones[i].group;
            return;
        }
}

/* The core's name from the MIDR part number Windows shows in
 * CentralProcessor\N\Identifier ("ARMv8 (64-bit) Family 8 Model D05 ..."). */
static const wchar_t *CoreName(int cpu)
{
    static const struct { unsigned part; const wchar_t *name; } parts[] = {
        { 0xD03, L"A53" }, { 0xD04, L"A35" }, { 0xD05, L"A55" }, { 0xD07, L"A57" },
        { 0xD08, L"A72" }, { 0xD09, L"A73" }, { 0xD0A, L"A75" }, { 0xD0B, L"A76" },
        { 0xD0D, L"A77" }, { 0xD41, L"A78" },
    };
    wchar_t id[128];
    const wchar_t *m;
    unsigned part;
    size_t i;

    if (!RegCpuString(cpu, L"Identifier", id, 128) || !(m = wcsstr(id, L"Model ")))
        return NULL;
    part = (unsigned)wcstoul(m + 6, NULL, 16);
    for (i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
        if (parts[i].part == part)
            return parts[i].name;
    return NULL;
}

/* Clusters: by efficiency class when Windows reports more than one, else
 * cores 0-3 and 4-7 when there are 8 (the RK3576 and the RK3588 both put
 * the little cores first), else one. */
static void ClustersInit(void)
{
    BYTE buf[16384];
    DWORD len = sizeof(buf), off = 0;
    ULONG64 bycls[2] = { 0, 0 };
    BYTE lo = 255, hi = 0;
    SYSTEM_INFO si;
    int i, cpus;

    if (GetLogicalProcessorInformationEx(RelationProcessorCore, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &len)) {
        while (off < len) {
            PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX p = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf + off);
            BYTE c = p->Processor.EfficiencyClass;
            if (c < lo) lo = c;
            if (c > hi) hi = c;
            off += p->Size;
        }
        off = 0;
        while (lo != hi && off < len) {
            PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX p = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf + off);
            if (p->Processor.GroupMask[0].Group == 0)
                bycls[p->Processor.EfficiencyClass == lo ? 0 : 1] |= (ULONG64)p->Processor.GroupMask[0].Mask;
            off += p->Size;
        }
    }
    GetSystemInfo(&si);
    cpus = (int)si.dwNumberOfProcessors;
    if (lo != hi && bycls[0] && bycls[1]) {
        M.cl[0].mask = bycls[0];
        M.cl[1].mask = bycls[1];
        M.ncl = 2;
    } else if (cpus == 8) {
        M.cl[0].mask = 0x0F;
        M.cl[1].mask = 0xF0;
        M.ncl = 2;
    } else {
        M.cl[0].mask = cpus >= 64 ? ~0ull : ((1ull << cpus) - 1);
        M.ncl = 1;
    }
    for (i = 0; i < M.ncl; i++) {
        int first = -1, last = -1, b;
        for (b = 0; b < 64; b++)
            if (M.cl[i].mask & (1ull << b)) {
                if (first < 0) first = b;
                last = b;
            }
        if (M.ncl == 1)
            swprintf(M.cl[i].label, 40, L"Cores %d-%d", first, last);
        else {
            const wchar_t *core = CoreName(first);
            if (!core)
                core = i == 0 ? L"Little" : L"Big";
            wcscpy_s(M.cl[i].core, 8, core);
            swprintf(M.cl[i].label, 40, L"%ls, cores %d-%d", core, first, last);
        }
    }
}

static int ClusterOf(int cpu)
{
    int i;

    if (cpu < 0 || cpu >= 64)
        return -1;
    for (i = 0; i < M.ncl; i++)
        if (M.cl[i].mask & (1ull << cpu))
            return i;
    return -1;
}

static void SampleCpu(void)
{
    PDH_FMT_COUNTERVALUE_ITEM_W *it;
    DWORD n, i;
    double sum[2] = { 0, 0 }, fmax[2] = { 0, 0 };
    int cnt[2] = { 0, 0 }, fcnt[2] = { 0, 0 }, pcnt[2] = { 0, 0 }, k;

    it = CtrArray(&g_ctr[C_CPU], &n, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100);
    for (i = 0; i < n; i++) {
        wchar_t *end;
        long cpu;
        double use;
        if (!ItemValid(&it[i]) || !iswdigit(it[i].szName[0]))
            continue;               /* "_Total" */
        cpu = wcstol(it[i].szName, &end, 10);
        k = ClusterOf((int)cpu);
        use = 100.0 - it[i].FmtValue.doubleValue;
        if (use < 0) use = 0;
        if (use > 100) use = 100;
        if (k >= 0) {
            sum[k] += use;
            cnt[k]++;
        }
    }
    free(it);

    /* parked cores, "\Processor Information(0,N)" = 1 */
    it = CtrArray(&g_ctr[C_PARK], &n, PDH_FMT_LONG);
    for (i = 0; i < n; i++) {
        const wchar_t *comma = wcschr(it[i].szName, L',');
        if (!ItemValid(&it[i]) || !comma || it[i].szName[0] != L'0' || !iswdigit(comma[1]))
            continue;
        k = ClusterOf((int)wcstol(comma + 1, NULL, 10));
        if (k >= 0 && it[i].FmtValue.longValue)
            pcnt[k]++;
    }
    free(it);

    /* "\Processor Information(G,N)": group 0 only, as above */
    it = CtrArray(&g_ctr[C_FREQ], &n, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100);
    for (i = 0; i < n; i++) {
        const wchar_t *comma = wcschr(it[i].szName, L',');
        if (!ItemValid(&it[i]) || !comma || it[i].szName[0] != L'0' || !iswdigit(comma[1]))
            continue;
        k = ClusterOf((int)wcstol(comma + 1, NULL, 10));
        if (k >= 0) {
            if (it[i].FmtValue.doubleValue > fmax[k])
                fmax[k] = it[i].FmtValue.doubleValue;
            fcnt[k]++;
        }
    }
    free(it);

    for (k = 0; k < M.ncl; k++) {
        Cluster *c = &M.cl[k];
        c->usageOk = cnt[k] > 0;
        c->usage = cnt[k] ? sum[k] / cnt[k] : 0;
        c->mhzOk = fcnt[k] > 0 && fmax[k] > 0;
        c->mhz = fmax[k];
        /* every core of it parked, and idle over the second: its
         * "frequency" is the one Windows last asked for, not a clock
         * anything runs at. Parking is read at one instant, use over the
         * second: a cluster that woke up in it is not called parked. */
        c->parked = cnt[k] > 0 && pcnt[k] >= cnt[k] && c->usage < 1.0;
        SeriesPush(&c->hist, c->usage);
    }
    {
        double tot = 0;
        int cores = 0;
        for (k = 0; k < M.ncl; k++) {
            tot += sum[k];
            cores += cnt[k];
        }
        SeriesPush(&M.cpuAll, cores ? tot / cores : 0);
    }
}

static void SampleThermal(void)
{
    PDH_FMT_COUNTERVALUE_ITEM_W *it;
    DWORD n, i;

    M.ntz = 0;
    M.tzOk = g_ctr[C_TZ].ok;
    it = CtrArray(&g_ctr[C_TZ], &n, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100);
    for (i = 0; i < n && M.ntz < MAX_TZ; i++) {
        const wchar_t *nm = it[i].szName, *dot;
        double tk = it[i].FmtValue.doubleValue;
        if (!ItemValid(&it[i]) || tk <= 0)
            continue;
        dot = wcsrchr(nm, L'.');    /* "\_sb.tz00" -> "TZ00" */
        wcsncpy_s(M.tz[M.ntz].name, 32, dot ? dot + 1 : nm, _TRUNCATE);
        _wcsupr_s(M.tz[M.ntz].name, 32);
        ZoneNameOf(&M.tz[M.ntz]);
        M.tz[M.ntz].celsius = tk / 10.0 - 273.15;
        M.ntz++;
    }
    free(it);
}

/* The hottest zone of a group (ZG_*), from the zones SocZones names. */
static BOOL ZoneGroup(int group, double *c)
{
    BOOL got = FALSE;
    int i;

    for (i = 0; i < M.ntz; i++)
        if (M.tz[i].group == group && (!got || M.tz[i].celsius > *c)) {
            *c = M.tz[i].celsius;
            got = TRUE;
        }
    return got;
}

/* The Mali adapter's LUID as PDH writes it in instance names:
 * "luid_0x00000000_0x0000C2E4_". Looked up again every RETRY_TICKS. */
static BOOL g_maliFound;
static wchar_t g_maliLuid[40];

typedef HRESULT (WINAPI *PFN_CreateDXGIFactory1)(REFIID, void **);
/* IID_IDXGIFactory1, spelled out so no dxguid.lib is needed */
static const IID kIidDxgiFactory1 =
    { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };

static void FindMali(void)
{
    static HMODULE dxgi;
    PFN_CreateDXGIFactory1 create;
    IDXGIFactory1 *f = NULL;
    IDXGIAdapter1 *a;
    DXGI_ADAPTER_DESC1 d;
    UINT i;

    g_maliFound = FALSE;
    if (!dxgi)
        dxgi = LoadLibraryW(L"dxgi.dll");
    if (!dxgi)
        return;
    create = (PFN_CreateDXGIFactory1)(void *)GetProcAddress(dxgi, "CreateDXGIFactory1");
    if (!create || FAILED(create(&kIidDxgiFactory1, (void **)&f)))
        return;
    for (i = 0; IDXGIFactory1_EnumAdapters1(f, i, &a) == S_OK; i++) {
        if (SUCCEEDED(IDXGIAdapter1_GetDesc1(a, &d)) && wcsstr(d.Description, L"Mali")) {
            swprintf(g_maliLuid, 40, L"luid_0x%08X_0x%08X_",
                     (unsigned)d.AdapterLuid.HighPart, (unsigned)d.AdapterLuid.LowPart);
            g_maliFound = TRUE;
        }
        IDXGIAdapter1_Release(a);
        if (g_maliFound)
            break;
    }
    IDXGIFactory1_Release(f);
}

static BOOL IsMali(const wchar_t *inst)
{
    const wchar_t *l = wcsstr(inst, L"luid_");
    return g_maliFound && l && _wcsnicmp(l, g_maliLuid, wcslen(g_maliLuid)) == 0;
}

typedef struct {
    wchar_t key[96];                /* "luid_..._phys_0_eng_3" */
    wchar_t type[32];
    double sum;
} Engine;

static void SampleGpu(void)
{
    static Engine eng[MAX_ENG];
    PDH_FMT_COUNTERVALUE_ITEM_W *it;
    DWORD n, i;
    int ne = 0, e, t, nt = 0;
    wchar_t types[8][32];
    double tmax[8];

    M.gpuOk = g_ctr[C_GPU_ENG].ok && g_maliFound;
    M.gpu = 0;
    M.gpuTypes[0] = 0;
    it = CtrArray(&g_ctr[C_GPU_ENG], &n, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100);
    for (i = 0; i < n; i++) {
        const wchar_t *luid = wcsstr(it[i].szName, L"luid_");
        const wchar_t *et = wcsstr(it[i].szName, L"_engtype_");
        size_t klen;
        if (!ItemValid(&it[i]) || !luid || !et || et < luid || !IsMali(it[i].szName))
            continue;
        klen = (size_t)(et - luid);
        if (klen >= 96)
            klen = 95;
        for (e = 0; e < ne; e++)
            if (wcsncmp(eng[e].key, luid, klen) == 0 && eng[e].key[klen] == 0)
                break;
        if (e == ne) {
            if (ne == MAX_ENG)
                continue;
            wcsncpy_s(eng[e].key, 96, luid, klen);
            wcsncpy_s(eng[e].type, 32, et + 9, _TRUNCATE);
            eng[e].sum = 0;
            ne++;
        }
        eng[e].sum += it[i].FmtValue.doubleValue;
    }
    free(it);

    for (e = 0; e < ne; e++) {
        double v = eng[e].sum > 100 ? 100 : eng[e].sum;
        if (v > M.gpu)
            M.gpu = v;
        for (t = 0; t < nt; t++)
            if (!wcscmp(types[t], eng[e].type))
                break;
        if (t == nt) {
            if (nt == 8)
                continue;
            wcscpy_s(types[t], 32, eng[e].type);
            tmax[t] = 0;
            nt++;
        }
        if (v > tmax[t])
            tmax[t] = v;
    }
    for (t = 0; t < nt && t < 4; t++) {
        wchar_t part[48];
        swprintf(part, 48, L"%ls%ls %.0f%%", t ? L", " : L"", types[t], tmax[t]);
        wcscat_s(M.gpuTypes, 96, part);
    }
    SeriesPush(&M.gpuHist, M.gpu);

    /* adapter memory, the Mali adapter only */
    M.memOk = FALSE;
    M.gpuDed = M.gpuShared = 0;
    {
        int which;
        for (which = 0; which < 2; which++) {
            it = CtrArray(&g_ctr[which ? C_GPU_SH : C_GPU_DED], &n, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100);
            for (i = 0; i < n; i++) {
                if (!ItemValid(&it[i]) || !IsMali(it[i].szName))
                    continue;
                if (which)
                    M.gpuShared += it[i].FmtValue.doubleValue;
                else
                    M.gpuDed += it[i].FmtValue.doubleValue;
                M.memOk = TRUE;
            }
            free(it);
        }
    }

    M.gpuSetOk = g_ctr[C_GPU_TEMP].ok || g_ctr[C_GPU_CLK].ok;
    M.gpuTempOk = CtrOne(&g_ctr[C_GPU_TEMP], &M.gpuTemp) && M.gpuTemp > 0;
    M.gpuTempZone = FALSE;
    if (!M.gpuTempOk && ZoneGroup(ZG_GPU, &M.gpuTemp))
        M.gpuTempOk = M.gpuTempZone = TRUE;
    /* 0: the driver does not know this SoC's GPU clock (maliwddm reads it
     * on the RK3576 only) */
    M.gpuClkOk = CtrOne(&g_ctr[C_GPU_CLK], &M.gpuClk) && M.gpuClk > 0;
    M.gpuBusyOk = CtrOne(&g_ctr[C_GPU_BUSY], &M.gpuBusy);
    M.gpuThrOk = CtrOne(&g_ctr[C_GPU_THR], &M.gpuThr);
}

/* One NPU core's row, by name; a new one while there is room. */
static NpuCore *NpuSlot(const wchar_t *name)
{
    int k;

    for (k = 0; k < M.nnpu; k++)
        if (!wcscmp(M.npu[k].name, name))
            return &M.npu[k];
    if (M.nnpu == MAX_NPU)
        return NULL;
    memset(&M.npu[M.nnpu], 0, sizeof(M.npu[M.nnpu]));
    wcsncpy_s(M.npu[M.nnpu].name, 16, name, _TRUNCATE);
    return &M.npu[M.nnpu++];
}

/* rknpumcdm: the GPU Engine instances whose engine type names an NPU,
 * "pid_1234_luid_0x00000000_0x0000CC98_phys_0_eng_0_engtype_rk3588 npu core 0",
 * summed over processes per engine; "core0" from "... npu core 0". Remembers
 * the adapter's LUID for its memory. Not the Mali adapter. */
static wchar_t g_npuLuid[40];

static BOOL SampleNpuMcdm(void)
{
    PDH_FMT_COUNTERVALUE_ITEM_W *it;
    DWORD n, i;
    BOOL any = FALSE;
    int k;

    g_npuLuid[0] = 0;
    it = CtrArray(&g_ctr[C_GPU_ENG], &n, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100);
    for (i = 0; i < n; i++) {
        const wchar_t *luid = wcsstr(it[i].szName, L"luid_");
        const wchar_t *et = wcsstr(it[i].szName, L"_engtype_");
        const wchar_t *core;
        wchar_t lt[64], name[16];
        NpuCore *c;
        size_t j;

        if (!ItemValid(&it[i]) || !luid || !et || IsMali(it[i].szName))
            continue;
        wcsncpy_s(lt, 64, et + 9, _TRUNCATE);
        _wcslwr_s(lt, 64);
        if (!wcsstr(lt, L"npu"))
            continue;
        core = wcsstr(lt, L"core");
        if (core) {
            /* "core 0" -> "core0" */
            size_t m = 0;
            for (j = 0; core[j] && m < 15; j++)
                if (core[j] != L' ')
                    name[m++] = core[j];
            name[m] = 0;
        } else {
            wcsncpy_s(name, 16, lt, _TRUNCATE);
        }
        c = NpuSlot(name);
        if (!c)
            continue;
        if (!c->busyOk) {
            c->busy = 0;
            c->busyOk = TRUE;
        }
        c->busy += it[i].FmtValue.doubleValue;
        if (!g_npuLuid[0]) {
            /* "luid_0x00000000_0x0000CC98_" */
            const wchar_t *ph = wcsstr(luid, L"_phys_");
            size_t len = ph ? (size_t)(ph - luid) + 1 : 0;
            if (len && len < 40)
                wcsncpy_s(g_npuLuid, 40, luid, len);
        }
        any = TRUE;
    }
    free(it);
    for (k = 0; k < M.nnpu; k++)
        if (M.npu[k].busyOk && M.npu[k].busy > 100)
            M.npu[k].busy = 100;

    M.npuMemOk = FALSE;
    M.npuMem = 0;
    if (any && g_npuLuid[0]) {
        it = CtrArray(&g_ctr[C_GPU_SH], &n, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100);
        for (i = 0; i < n; i++) {
            const wchar_t *l = wcsstr(it[i].szName, L"luid_");
            if (ItemValid(&it[i]) && l && !_wcsnicmp(l, g_npuLuid, wcslen(g_npuLuid))) {
                M.npuMem += it[i].FmtValue.doubleValue;
                M.npuMemOk = TRUE;
            }
        }
        free(it);
    }
    return any;
}

static void SampleNpu(void)
{
    PDH_FMT_COUNTERVALUE_ITEM_W *it;
    DWORD n, i;
    int k, which;
    BOOL any = FALSE;

    M.npuSet = g_ctr[C_NPU_BUSY].ok;
    for (k = 0; k < M.nnpu; k++)
        M.npu[k].busyOk = M.npu[k].jobsOk = FALSE;
    for (which = 0; which < 2 && M.npuSet; which++) {
        it = CtrArray(&g_ctr[which ? C_NPU_JOBS : C_NPU_BUSY], &n, PDH_FMT_DOUBLE);
        for (i = 0; i < n; i++) {
            NpuCore *c;
            if (!ItemValid(&it[i]))
                continue;
            if (M.npuMcdm) {
                /* rknpu came back (a driver switch): start the rows again */
                M.npuMcdm = FALSE;
                M.nnpu = 0;
            }
            c = NpuSlot(it[i].szName);
            if (!c)
                continue;
            any = TRUE;
            if (which) {
                c->jobs = it[i].FmtValue.doubleValue;
                c->jobsOk = TRUE;
            } else {
                c->busy = it[i].FmtValue.doubleValue;
                c->busyOk = TRUE;
            }
        }
        free(it);
    }
    if (!any) {
        /* rknpu's set has no instance (absent, or that driver not running):
         * rknpumcdm, if it is the one bound */
        if (!M.npuMcdm) {
            M.nnpu = 0;
            M.npuMcdm = TRUE;
        }
        if (!SampleNpuMcdm()) {
            M.npuMcdm = FALSE;
            M.nnpu = 0;
            M.npuMemOk = FALSE;
        }
    } else {
        M.npuMemOk = FALSE;
    }
    {
        double mx = 0;
        for (k = 0; k < M.nnpu; k++) {
            SeriesPush(&M.npu[k].hist, M.npu[k].busyOk ? M.npu[k].busy : 0);
            if (M.npu[k].busyOk && M.npu[k].busy > mx)
                mx = M.npu[k].busy;
        }
        SeriesPush(&M.npuAll, mx);
    }
}

static Row *AddRow(RowKind kind, const wchar_t *label, const Series *spark)
{
    Row *r;

    if (g_nrows == MAX_ROWS)
        return &g_rows[MAX_ROWS - 1];
    r = &g_rows[g_nrows++];
    memset(r, 0, sizeof(*r));
    r->kind = kind;
    wcsncpy_s(r->label, 48, label, _TRUNCATE);
    r->spark = spark;
    return r;
}

static void FmtMB(wchar_t *out, size_t cap, double bytes)
{
    if (bytes >= 1024.0 * 1024 * 1024)
        swprintf(out, cap, L"%.2f GB", bytes / (1024.0 * 1024 * 1024));
    else
        swprintf(out, cap, L"%.0f MB", bytes / (1024.0 * 1024));
}

/* The widget, the compact view: a line a CPU cluster (use and clock), then
 * GPU, NPU and the temperatures; label, value and (for the use lines) a
 * graph. */
static Row g_wrows[6];
static int g_nwrows;

static void BuildWidgetRows(void)
{
    Row *r;
    wchar_t part[32];
    int i;

    memset(g_wrows, 0, sizeof(g_wrows));
    for (i = 0; i < M.ncl; i++) {
        r = &g_wrows[i];
        wcscpy_s(r->label, 48, M.ncl == 2 ? M.cl[i].core : L"CPU");
        r->spark = &M.cl[i].hist;
        if (M.cl[i].parked)
            swprintf(r->value, 112, L"%.0f%%   parked", M.cl[i].usage);
        else if (M.cl[i].mhzOk)
            swprintf(r->value, 112, L"%.0f%%   %.0f MHz", M.cl[i].usage, M.cl[i].mhz);
        else
            swprintf(r->value, 112, L"%.0f%%", M.cl[i].usage);
    }
    g_nwrows = M.ncl + 3;

    r = &g_wrows[M.ncl];
    wcscpy_s(r->label, 48, L"GPU");
    r->spark = M.gpuOk ? &M.gpuHist : NULL;
    if (M.gpuOk)
        swprintf(r->value, 112, L"%.0f%%", M.gpu);
    else
        wcscpy_s(r->value, 112, g_maliFound ? L"no counters" : L"no Mali driver");
    if (M.gpuTempOk) {
        swprintf(part, 32, L"   %.0f \x00B0" L"C", M.gpuTemp);
        wcscat_s(r->value, 112, part);
        r->warn = M.gpuTemp >= 85.0;
    }
    if (M.gpuClkOk) {
        swprintf(part, 32, L"   %.0f MHz", M.gpuClk);
        wcscat_s(r->value, 112, part);
    }
    if (M.gpuThrOk && M.gpuThr >= 0.5) {
        wcscat_s(r->value, 112, L" (throttled)");
        r->warn = TRUE;
    }

    r = &g_wrows[M.ncl + 1];
    wcscpy_s(r->label, 48, L"NPU");
    if (M.nnpu == 0) {
        wcscpy_s(r->value, 112, M.npuSet ? L"driver not running" : L"no counters");
    } else {
        r->spark = &M.npuAll;
        for (i = 0; i < M.nnpu; i++) {
            swprintf(part, 32, L"%ls%.0f%%", i ? L" / " : L"", M.npu[i].busy);
            wcscat_s(r->value, 112, part);
        }
    }

    r = &g_wrows[M.ncl + 2];
    wcscpy_s(r->label, 48, L"Temp");
    if (M.ntz == 0)
        wcscpy_s(r->value, 112, L"not reported");
    for (i = 0; i < M.ntz; i++)
        if (M.tz[i].celsius >= 85.0)
            r->warn = TRUE;
    if (M.ntz > 0 && M.tz[0].what) {
        /* named zones: the hottest of each kind, CPU first; the SoC's own
         * zones only where there is nothing else (the RK3576 has 3 zones) */
        static const struct { int g; const wchar_t *n; } kinds[] = {
            { ZG_CPU, L"CPU" }, { ZG_GPU, L"GPU" }, { ZG_NPU, L"NPU" }, { ZG_SOC, L"SoC" },
        };
        int shown = 0, k;
        double c;
        for (k = 0; k < 4; k++) {
            if (kinds[k].g == ZG_SOC && shown > 1)
                continue;
            if (!ZoneGroup(kinds[k].g, &c))
                continue;
            swprintf(part, 32, L"%ls%ls %.0f", shown ? L"   " : L"", kinds[k].n, c);
            wcscat_s(r->value, 112, part);
            shown++;
        }
    } else {
        for (i = 0; i < M.ntz; i++) {
            swprintf(part, 32, L"%ls%.0f", i ? L" / " : L"", M.tz[i].celsius);
            wcscat_s(r->value, 112, part);
        }
    }
    if (M.ntz)
        wcscat_s(r->value, 112, L" \x00B0" L"C");
}

/* The performance mode choice (perfui.c), on boards that have it. */
static void AddPerfRows(void)
{
    PerfNote note[PERF_NOTES];
    wchar_t parts[48];
    Row *r;
    int i, n;

    PerfUiRefresh();
    if (!PerfUiShown())
        return;
    AddRow(R_HEAD, PerfUiTitle(), NULL);
    r = AddRow(R_MODES, PerfUiTitle(), NULL);
    wcscpy_s(r->value, 112, PerfUiName(PerfUiMode()));
    if (PerfUiApplies(parts, 48)) {
        r = AddRow(R_ROW, PerfUiAppliesLabel(), NULL);
        wcscpy_s(r->value, 112, parts);
    }
    n = PerfUiNotes(note, PERF_NOTES);
    for (i = 0; i < n; i++) {
        r = AddRow(R_NOTE, L"", NULL);
        wcscpy_s(r->value, 112, note[i].text);
        r->strong = note[i].kind == PERF_NOTE_RESTART;
        r->warn = note[i].kind == PERF_NOTE_WARN;
    }
}

static void BuildRows(void)
{
    wchar_t a[48], b[48], tz[48];
    Row *r;
    int i;

    g_nrows = 0;
    g_hottestOk = FALSE;
    for (i = 0; i < M.ntz; i++)
        if (!g_hottestOk || M.tz[i].celsius > g_hottest) {
            g_hottest = M.tz[i].celsius;
            g_hottestOk = TRUE;
        }

    AddRow(R_HEAD, L"CPU", NULL);
    for (i = 0; i < M.ncl; i++) {
        Cluster *c = &M.cl[i];
        r = AddRow(R_ROW, c->label, &c->hist);
        if (!c->usageOk)
            wcscpy_s(r->value, 112, L"not reported");
        else if (c->parked)
            swprintf(r->value, 112, L"%.0f%%   parked", c->usage);
        else if (c->mhzOk)
            swprintf(r->value, 112, L"%.0f%%   %.0f MHz", c->usage, c->mhz);
        else
            swprintf(r->value, 112, L"%.0f%%", c->usage);
    }
    if (!M.tzOk) {
        r = AddRow(R_ROW, L"Temperature", NULL);
        wcscpy_s(r->value, 112, L"no thermal zone counters");
    } else if (M.ntz == 0) {
        r = AddRow(R_ROW, L"Temperature", NULL);
        wcscpy_s(r->value, 112, L"no thermal zones reported");
    }
    for (i = 0; i < M.ntz; i++) {
        if (M.tz[i].what)
            swprintf(a, 48, L"%ls (%ls)", M.tz[i].what, M.tz[i].name);
        else
            swprintf(a, 48, L"Zone %ls", M.tz[i].name);
        r = AddRow(R_ROW, a, NULL);
        swprintf(r->value, 112, L"%.1f \x00B0" L"C", M.tz[i].celsius);
        r->warn = M.tz[i].celsius >= 85.0;
    }

    AddRow(R_HEAD, L"GPU", NULL);
    r = AddRow(R_ROW, L"Utilization", M.gpuOk ? &M.gpuHist : NULL);
    if (!g_maliFound)
        wcscpy_s(r->value, 112, L"Mali driver not installed");
    else if (!M.gpuOk)
        wcscpy_s(r->value, 112, L"no GPU engine counters");
    else if (M.gpuTypes[0])
        swprintf(r->value, 112, L"%.0f%%   %ls", M.gpu, M.gpuTypes);
    else
        swprintf(r->value, 112, L"%.0f%%", M.gpu);
    r = AddRow(R_ROW, L"Memory", NULL);
    if (M.memOk) {
        FmtMB(a, 48, M.gpuShared);
        FmtMB(b, 48, M.gpuDed);
        swprintf(r->value, 112, L"%ls shared, %ls dedicated", a, b);
    } else {
        wcscpy_s(r->value, 112, L"not reported");
    }
    if (M.gpuBusyOk) {
        r = AddRow(R_ROW, L"Busy (driver)", NULL);
        swprintf(r->value, 112, L"%.0f%%", M.gpuBusy);
    }
    r = AddRow(R_ROW, L"Temperature", NULL);
    if (M.gpuTempOk) {
        swprintf(r->value, 112, L"%.0f \x00B0" L"C%ls", M.gpuTemp, M.gpuTempZone ? L" (thermal zone)" : L"");
        r->warn = M.gpuTemp >= 85.0;
    } else {
        wcscpy_s(r->value, 112, M.gpuSetOk ? L"not reported (driver not running)" : L"not reported");
    }
    r = AddRow(R_ROW, L"Clock", NULL);
    if (M.gpuClkOk)
        swprintf(r->value, 112, L"%.0f MHz%ls", M.gpuClk,
                 M.gpuThrOk && M.gpuThr >= 0.5 ? L", throttled (thermal)" : L"");
    else
        wcscpy_s(r->value, 112, M.gpuSetOk ? L"not reported by the driver" : L"not reported");
    r->warn = M.gpuThrOk && M.gpuThr >= 0.5;
    if (!M.gpuSetOk && g_maliFound) {
        r = AddRow(R_NOTE, L"", NULL);
        wcscpy_s(r->value, 112, L"maliwddm's counters are not registered: install the tools again, or maliwddm-counters.cmd install");
    }

    AddRow(R_HEAD, M.npuMcdm ? L"NPU (MCDM)" : L"NPU", NULL);
    if (M.nnpu == 0 && !M.npuSet) {
        r = AddRow(R_ROW, L"Status", NULL);
        wcscpy_s(r->value, 112, L"no NPU counters");
        r = AddRow(R_NOTE, L"", NULL);
        wcscpy_s(r->value, 112, L"No NPU driver running, or rknpu's counters not registered: run rknpu-perfcounters.ps1");
    } else if (M.nnpu == 0) {
        r = AddRow(R_ROW, L"Status", NULL);
        wcscpy_s(r->value, 112, L"driver not running");
    }
    for (i = 0; i < M.nnpu; i++) {
        NpuCore *c = &M.npu[i];
        swprintf(a, 48, L"NPU %ls", c->name);
        r = AddRow(R_ROW, a, &c->hist);
        if (!c->busyOk)
            wcscpy_s(r->value, 112, L"no data");
        else if (c->jobsOk)
            swprintf(r->value, 112, L"%.0f%% busy   %.0f jobs/s", c->busy, c->jobs);
        else
            swprintf(r->value, 112, L"%.0f%% busy", c->busy);
    }
    if (M.npuMcdm && M.npuMemOk) {
        r = AddRow(R_ROW, L"Memory", NULL);
        FmtMB(a, 48, M.npuMem);
        swprintf(r->value, 112, L"%ls shared", a);
    }
    if (M.nnpu > 0 && ZoneGroup(ZG_NPU, &M.npuTemp)) {
        r = AddRow(R_ROW, L"Temperature", NULL);
        swprintf(r->value, 112, L"%.0f \x00B0" L"C (thermal zone)", M.npuTemp);
        r->warn = M.npuTemp >= 85.0;
    }

    AddPerfRows();

    /* the tooltip: 127 characters at most */
    if (g_hottestOk)
        swprintf(tz, 48, L"   %.0f \x00B0" L"C", g_hottest);
    else
        tz[0] = 0;
    if (M.ncl == 2)
        swprintf(a, 48, L"CPU %.0f%% / %.0f%%", M.cl[0].usage, M.cl[1].usage);
    else
        swprintf(a, 48, L"CPU %.0f%%", M.cl[0].usage);
    if (M.nnpu > 0) {
        wcscpy_s(b, 48, L"NPU ");
        for (i = 0; i < M.nnpu; i++) {
            wchar_t part[16];
            swprintf(part, 16, L"%ls%.0f%%", i ? L" / " : L"", M.npu[i].busy);
            wcscat_s(b, 48, part);
        }
    } else {
        wcscpy_s(b, 48, L"NPU no counters");
    }
    swprintf(g_tip, 128, L"%ls\n%ls%ls\nGPU %.0f%%\n%ls", APP_NAME, a, tz, M.gpu, b);
    BuildWidgetRows();
}

static int g_tick;
static BOOL g_warm = TRUE;          /* no sample yet: every value shows as "..." */

/* Before the first sample: the rows with their labels and an ellipsis, so
 * the tray icon and the widget are there at once. */
static void BuildWarmRows(void)
{
    static const wchar_t *const sec[3] = { L"CPU", L"GPU", L"NPU" };
    static const wchar_t *const wl[3] = { L"GPU", L"NPU", L"Temp" };
    Row *r;
    int i;

    g_nrows = 0;
    for (i = 0; i < 3; i++) {
        AddRow(R_HEAD, sec[i], NULL);
        r = AddRow(R_ROW, L"Starting", NULL);
        wcscpy_s(r->value, 112, L"\x2026");
    }
    memset(g_wrows, 0, sizeof(g_wrows));
    g_nwrows = M.ncl + 3;
    for (i = 0; i < g_nwrows; i++) {
        wcscpy_s(g_wrows[i].label, 48, i < M.ncl ? (M.ncl == 2 ? M.cl[i].core : L"CPU") : wl[i - M.ncl]);
        wcscpy_s(g_wrows[i].value, 112, L"\x2026");
    }
    swprintf(g_tip, 128, L"%ls\nstarting\x2026", APP_NAME);
}

static void Sample(void)
{
    if (!g_query && PdhOpenQueryW(NULL, 0, &g_query) != ERROR_SUCCESS) {
        g_query = NULL;
        return;
    }
    if (g_tick % RETRY_TICKS == 0) {
        CtrAddMissing();
        FindMali();
    }
    g_tick++;
    g_warm = FALSE;
    PdhCollectQueryData(g_query);
    SampleCpu();
    SampleThermal();
    SampleGpu();
    SampleNpu();
    BuildRows();
}

/* ------------------------------------------------------------ theme */

typedef struct {
    COLORREF bg, text, dim, line, accent, warn;
} Palette;

static BOOL g_appsDark, g_taskbarDark;
static Palette g_pal;

static BOOL RegLight(const wchar_t *value, BOOL dflt)
{
    DWORD v = 0, sz = sizeof(v);

    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     value, RRF_RT_REG_DWORD, NULL, &v, &sz) != ERROR_SUCCESS)
        return dflt;
    return v != 0;
}

static void PaletteSet(BOOL dark)
{
    if (dark) {
        g_pal.bg = RGB(0x2B, 0x2B, 0x2B);
        g_pal.text = RGB(0xFF, 0xFF, 0xFF);
        g_pal.dim = RGB(0xC5, 0xC5, 0xC5);
        g_pal.line = RGB(0x45, 0x45, 0x45);
        g_pal.accent = RGB(0x60, 0xCD, 0xFF);
        g_pal.warn = RGB(0xFF, 0x99, 0xA4);
    } else {
        g_pal.bg = RGB(0xF9, 0xF9, 0xF9);
        g_pal.text = RGB(0x1A, 0x1A, 0x1A);
        g_pal.dim = RGB(0x5D, 0x5D, 0x5D);
        g_pal.line = RGB(0xE0, 0xE0, 0xE0);
        g_pal.accent = RGB(0x00, 0x5F, 0xB8);
        g_pal.warn = RGB(0xC4, 0x2B, 0x1C);
    }
}

static void ThemeRead(void)
{
    g_appsDark = !RegLight(L"AppsUseLightTheme", TRUE);
    g_taskbarDark = !RegLight(L"SystemUsesLightTheme", FALSE);
    PaletteSet(g_appsDark);
}

/* ------------------------------------------------------------ tray icon */

static HWND g_hwnd;
static HICON g_icon;
static UINT g_msgTaskbarCreated;
static BOOL g_trayAdded;

/* The hottest temperature as text, drawn white on black, the brightness
 * then used as the alpha of the taskbar's text colour. */
static HICON MakeIcon(void)
{
    int sz = GetSystemMetrics(SM_CXSMICON), h, x;
    BITMAPINFO bi;
    void *bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP dib, mask, old;
    HFONT font = NULL, oldf;
    wchar_t txt[8];
    SIZE ext;
    RECT rc;
    ICONINFO ii;
    HICON icon;
    COLORREF col;
    DWORD *px;

    if (g_hottestOk)
        swprintf(txt, 8, L"%d", (int)(g_hottest + 0.5));
    else
        wcscpy_s(txt, 8, L"--");
    col = g_taskbarDark ? RGB(0xFF, 0xFF, 0xFF) : RGB(0x1A, 0x1A, 0x1A);
    if (g_hottestOk && g_hottest >= 85.0)
        col = g_taskbarDark ? RGB(0xFF, 0x99, 0xA4) : RGB(0xC4, 0x2B, 0x1C);

    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = sz;
    bi.bmiHeader.biHeight = -sz;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!dib || !bits) {
        DeleteDC(dc);
        return LoadIconW(NULL, IDI_APPLICATION);
    }
    old = (HBITMAP)SelectObject(dc, dib);
    memset(bits, 0, (size_t)sz * sz * 4);

    /* the largest bold font whose text fits the icon */
    for (h = sz + 2; h > 6; h--) {
        if (font)
            DeleteObject(font);
        font = CreateFontW(-h, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        oldf = (HFONT)SelectObject(dc, font);
        GetTextExtentPoint32W(dc, txt, (int)wcslen(txt), &ext);
        SelectObject(dc, oldf);
        if (ext.cx <= sz + 1)
            break;
    }
    oldf = (HFONT)SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    SetRect(&rc, 0, 0, sz, sz);
    DrawTextW(dc, txt, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldf);
    DeleteObject(font);
    GdiFlush();

    px = (DWORD *)bits;
    for (x = 0; x < sz * sz; x++) {
        DWORD p = px[x];
        DWORD a = ((p & 0xFF) + ((p >> 8) & 0xFF) + ((p >> 16) & 0xFF)) / 3;
        DWORD r = GetRValue(col) * a / 255, g = GetGValue(col) * a / 255, b = GetBValue(col) * a / 255;
        px[x] = (a << 24) | (r << 16) | (g << 8) | b;      /* premultiplied BGRA */
    }
    SelectObject(dc, old);

    mask = CreateBitmap(sz, sz, 1, 1, NULL);
    memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmColor = dib;
    ii.hbmMask = mask;
    icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(dib);
    DeleteDC(dc);
    return icon ? icon : LoadIconW(NULL, IDI_APPLICATION);
}

static void TrayUpdate(BOOL add)
{
    NOTIFYICONDATAW nid;
    HICON icon = MakeIcon();

    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hwnd;
    nid.uID = TRAY_ID;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP | NIF_MESSAGE;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = icon;
    wcsncpy_s(nid.szTip, 128, g_tip[0] ? g_tip : APP_NAME, _TRUNCATE);
    if (add || !g_trayAdded) {
        if (Shell_NotifyIconW(NIM_ADD, &nid)) {
            nid.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &nid);
            g_trayAdded = TRUE;
        }
    } else {
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
    if (g_icon)
        DestroyIcon(g_icon);
    g_icon = icon;
}

static void TrayRemove(void)
{
    NOTIFYICONDATAW nid;

    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hwnd;
    nid.uID = TRAY_ID;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_trayAdded = FALSE;
}

/* ------------------------------------------------------------ autostart */

static BOOL AutostartGet(void)
{
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_VALUE, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                        NULL, NULL, NULL) == ERROR_SUCCESS;
}

/* The installer starts it for every user (its logon task, which it notes
 * as AutostartTask = 1, or the HKLM Run entry of an offline install before
 * its first boot); then the per-user entry is not offered. */
static BOOL AutostartMachine(void)
{
    DWORD v = 0, sz = sizeof(v);

    if (RegGetValueW(HKEY_LOCAL_MACHINE, SET_KEY, L"AutostartTask", RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS &&
        v != 0)
        return TRUE;
    return RegGetValueW(HKEY_LOCAL_MACHINE, RUN_KEY, RUN_VALUE, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                        NULL, NULL, NULL) == ERROR_SUCCESS;
}

/* A setting: the user's, else the machine default the installer wrote, else Dflt. */
static DWORD SettingGet(const wchar_t *name, DWORD dflt)
{
    DWORD v, sz = sizeof(v);

    if (RegGetValueW(HKEY_CURRENT_USER, SET_KEY, name, RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS)
        return v;
    sz = sizeof(v);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, SET_KEY, name, RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS)
        return v;
    return dflt;
}

static BOOL SettingHas(const wchar_t *name)
{
    return RegGetValueW(HKEY_CURRENT_USER, SET_KEY, name, RRF_RT_REG_DWORD, NULL, NULL, NULL) == ERROR_SUCCESS;
}

static void SettingSet(const wchar_t *name, DWORD v)
{
    RegSetKeyValueW(HKEY_CURRENT_USER, SET_KEY, name, REG_DWORD, &v, sizeof(v));
}

/*
 * THE DIAGNOSTIC LOG (DiagLog = 1 in HKCU\Software\RK3576\Monitor, read
 * again every 5 s): every decision about where the compact view and the
 * popup are, as UTF-8 lines in %LOCALAPPDATA%\rk-monitor\rk-monitor.log;
 * past 1 MiB it becomes rk-monitor.log.1 and a new one starts.
 */
#define DIAG_MAX    (1024 * 1024)
static BOOL g_diag;

static void Diag(const wchar_t *fmt, ...)
{
    wchar_t dir[MAX_PATH], path[MAX_PATH], old[MAX_PATH], line[768];
    char u8[2304];
    va_list ap;
    SYSTEMTIME t;
    HANDLE f;
    DWORD n, len;
    LARGE_INTEGER size;
    int k;

    if (!g_diag)
        return;
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!n || n >= MAX_PATH - 40)
        return;
    wcscat_s(dir, MAX_PATH, L"\\rk-monitor");
    CreateDirectoryW(dir, NULL);
    swprintf(path, MAX_PATH, L"%ls\\rk-monitor.log", dir);
    f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return;
    if (GetFileSizeEx(f, &size) && size.QuadPart > DIAG_MAX) {
        CloseHandle(f);
        swprintf(old, MAX_PATH, L"%ls.1", path);
        MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING);
        f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE)
            return;
    }
    GetLocalTime(&t);
    k = swprintf(line, 768, L"%04u-%02u-%02u %02u:%02u:%02u.%03u ", t.wYear, t.wMonth, t.wDay, t.wHour,
                 t.wMinute, t.wSecond, t.wMilliseconds);
    va_start(ap, fmt);
    if (k > 0)
        vswprintf(line + k, 768 - k - 3, fmt, ap);
    va_end(ap);
    wcscat_s(line, 768, L"\r\n");
    len = (DWORD)WideCharToMultiByte(CP_UTF8, 0, line, -1, u8, sizeof(u8), NULL, NULL);
    if (len > 1)
        WriteFile(f, u8, len - 1, &n, NULL);
    CloseHandle(f);
}

/* A window as the log shows it: handle, class, parent, topmost, visible,
 * rectangle, and the monitor and DPI it is on. */
static const wchar_t *DiagWnd(HWND h, wchar_t *buf, int n)
{
    wchar_t cls[48] = L"-", pcls[48] = L"-";
    HWND parent;
    RECT rc = { 0, 0, 0, 0 }, mr = { 0, 0, 0, 0 };
    MONITORINFO mi;
    HMONITOR mon;
    UINT dx = 0, dy = 0;

    if (!h) {
        swprintf(buf, n, L"(none)");
        return buf;
    }
    if (!IsWindow(h)) {
        swprintf(buf, n, L"%p(dead)", (void *)h);
        return buf;
    }
    GetClassNameW(h, cls, 48);
    parent = GetAncestor(h, GA_PARENT);
    if (parent == GetDesktopWindow())
        parent = NULL;
    if (parent)
        GetClassNameW(parent, pcls, 48);
    GetWindowRect(h, &rc);
    mon = MonitorFromRect(&rc, MONITOR_DEFAULTTONULL);
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi))
        mr = mi.rcMonitor;
    if (mon)
        GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
    swprintf(buf, n, L"%p %ls parent=%p %ls topmost=%d visible=%d rect=%ld,%ld %ldx%ld monitor=%ls%ld,%ld %ldx%ld dpi=%u",
             (void *)h, cls, (void *)parent, pcls, (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0,
             IsWindowVisible(h) != 0, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
             mon ? L"" : L"NONE ", mr.left, mr.top, mr.right - mr.left, mr.bottom - mr.top, dx);
    return buf;
}

/* All monitors, for a display change. */
static BOOL CALLBACK DiagMonitor(HMONITOR mon, HDC dc, LPRECT r, LPARAM lp)
{
    MONITORINFOEXW mi;
    UINT dx = 0, dy = 0;

    (void)dc; (void)r; (void)lp;
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, (MONITORINFO *)&mi);
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
    Diag(L"  monitor %ls%ls %ld,%ld %ldx%ld work %ld,%ld %ldx%ld dpi=%u", mi.szDevice,
         (mi.dwFlags & MONITORINFOF_PRIMARY) ? L" primary" : L"", mi.rcMonitor.left, mi.rcMonitor.top,
         mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, mi.rcWork.left,
         mi.rcWork.top, mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top, dx);
    return TRUE;
}

static void DiagMonitors(void)
{
    if (g_diag)
        EnumDisplayMonitors(NULL, NULL, DiagMonitor, 0);
}

static void AutostartSet(BOOL on)
{
    HKEY k;
    wchar_t exe[MAX_PATH], cmd[MAX_PATH + 16];

    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS)
        return;
    if (on) {
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        swprintf(cmd, MAX_PATH + 16, L"\"%ls\" --autostart", exe);
        RegSetValueExW(k, RUN_VALUE, 0, REG_SZ, (const BYTE *)cmd, (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, RUN_VALUE);
    }
    RegCloseKey(k);
}

/* ------------------------------------------------------------ popup */

static UINT g_dpi = 96;
static HFONT g_fBody, g_fHead, g_fTitle, g_fIcon;

/* The Windows 11 icon font, or Windows 10's (same code points), for the
 * expand and collapse chevrons. */
#define GLYPH_EXPAND    L"\xE70D"  /* ChevronDown */
#define GLYPH_COLLAPSE  L"\xE70E"  /* ChevronUp */
static const wchar_t *IconFace(void)
{
    static const wchar_t *face;
    if (!face) {
        HDC dc = GetDC(NULL);
        HFONT f = CreateFontW(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe Fluent Icons");
        HFONT o = (HFONT)SelectObject(dc, f);
        wchar_t got[LF_FACESIZE] = L"";
        GetTextFaceW(dc, LF_FACESIZE, got);
        face = !_wcsicmp(got, L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
        SelectObject(dc, o);
        DeleteObject(f);
        ReleaseDC(NULL, dc);
    }
    return face;
}
static ULONGLONG g_hiddenAt;

static int S(int v)
{
    return MulDiv(v, (int)g_dpi, 96);
}

static void FontsMake(void)
{
    if (g_fBody) DeleteObject(g_fBody);
    if (g_fHead) DeleteObject(g_fHead);
    if (g_fTitle) DeleteObject(g_fTitle);
    if (g_fIcon) DeleteObject(g_fIcon);
    g_fIcon = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, IconFace());
    g_fBody = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fHead = CreateFontW(-S(14), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fTitle = CreateFontW(-S(16), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

#define PAD         16
#define ROW_H       22
#define HEAD_H      30
#define TITLE_H     28
#define FOOT_H      30
#define LABEL_W     112
#define SPARK_W     64

/* The popup's collapse button (client coordinates), set by Layout. */
static RECT g_pbtn;

/* The four performance mode buttons (client coordinates), set by Layout;
 * empty while they are not shown. */
#define MODES_H     34
static RECT g_mbtn[PM_MODES];

/* One line of buttons across the content, each as wide as its word plus an
 * equal share of what is left; the one in use has the accent colour. */
static void LayoutModes(HDC dc, int width, int y)
{
    HDC mdc = dc ? dc : GetDC(NULL);
    HFONT of = (HFONT)SelectObject(mdc, g_fBody);
    int gap = S(4), room = width - 2 * S(PAD) - (PM_MODES - 1) * gap, x = S(PAD), i;
    SIZE sz[PM_MODES];

    for (i = 0; i < PM_MODES; i++) {
        const wchar_t *t = PerfUiName(i);
        GetTextExtentPoint32W(mdc, t, (int)wcslen(t), &sz[i]);
        room -= sz[i].cx;
    }
    if (room < 0)
        room = 0;
    for (i = 0; i < PM_MODES; i++) {
        int w = sz[i].cx + room / PM_MODES;

        SetRect(&g_mbtn[i], x, y + S(2), i == PM_MODES - 1 ? width - S(PAD) : x + w, y + S(MODES_H) - S(4));
        x += w + gap;
        if (dc) {
            BOOL on = i == PerfUiMode();
            HPEN pen = CreatePen(PS_SOLID, on ? S(1) + 1 : 1, on ? g_pal.accent : g_pal.line);
            HPEN op = (HPEN)SelectObject(dc, pen);
            HBRUSH ob = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));

            RoundRect(dc, g_mbtn[i].left, g_mbtn[i].top, g_mbtn[i].right, g_mbtn[i].bottom, S(8), S(8));
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(pen);
            SetTextColor(dc, PerfUiBusy() ? g_pal.dim : on ? g_pal.accent : g_pal.text);
            DrawTextW(dc, PerfUiName(i), -1, &g_mbtn[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }
    SelectObject(mdc, of);
    if (!dc)
        ReleaseDC(NULL, mdc);
}

/* The mode button at a point, or -1. */
static int ModeAt(POINT pt)
{
    int i;

    for (i = 0; i < PM_MODES; i++)
        if (PtInRect(&g_mbtn[i], pt))
            return i;
    return -1;
}

/* Height of the content; paints it too when dc is not NULL. */
static int Layout(HDC dc, int width)
{
    int y = S(PAD), i;
    RECT rc;

    SetRect(&g_pbtn, width - S(PAD) - S(TITLE_H), y, width - S(PAD) + S(6), y + S(TITLE_H));
    memset(g_mbtn, 0, sizeof(g_mbtn));
    if (dc) {
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, g_fTitle);
        SetTextColor(dc, g_pal.text);
        SetRect(&rc, S(PAD), y, width - S(PAD), y + S(TITLE_H));
        DrawTextW(dc, g_soc, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, g_fIcon);
        SetTextColor(dc, g_pal.dim);
        DrawTextW(dc, GLYPH_COLLAPSE, -1, &g_pbtn, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    y += S(TITLE_H);

    for (i = 0; i < g_nrows; i++) {
        const Row *r = &g_rows[i];

        if (r->kind == R_HEAD) {
            y += S(6);
            if (dc) {
                HPEN pen = CreatePen(PS_SOLID, 1, g_pal.line), op = (HPEN)SelectObject(dc, pen);
                MoveToEx(dc, S(PAD), y, NULL);
                LineTo(dc, width - S(PAD), y);
                SelectObject(dc, op);
                DeleteObject(pen);
                SelectObject(dc, g_fHead);
                SetTextColor(dc, g_pal.text);
                SetRect(&rc, S(PAD), y, width - S(PAD), y + S(HEAD_H));
                DrawTextW(dc, r->label, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            y += S(HEAD_H);
            continue;
        }
        if (r->kind == R_MODES) {
            LayoutModes(dc, width, y);
            y += S(MODES_H);
            continue;
        }
        if (r->kind == R_NOTE) {
            if (dc) {
                SelectObject(dc, g_fBody);
                SetTextColor(dc, r->warn ? g_pal.warn : r->strong ? g_pal.text : g_pal.dim);
                SetRect(&rc, S(PAD), y, width - S(PAD), y + S(ROW_H) * 2);
                DrawTextW(dc, r->value, -1, &rc, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
            }
            y += S(ROW_H) * 2;
            continue;
        }
        if (dc) {
            int right = width - S(PAD);

            SelectObject(dc, g_fBody);
            SetTextColor(dc, g_pal.dim);
            SetRect(&rc, S(PAD), y, S(PAD) + S(LABEL_W), y + S(ROW_H));
            DrawTextW(dc, r->label, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            if (r->spark) {
                const Series *s = r->spark;
                int x0 = right - S(SPARK_W), y0 = y + S(3), y1 = y + S(ROW_H) - S(3), k;
                HPEN base = CreatePen(PS_SOLID, 1, g_pal.line), pen = CreatePen(PS_SOLID, S(1), g_pal.accent);
                HPEN op = (HPEN)SelectObject(dc, base);
                POINT pt[HIST];

                MoveToEx(dc, x0, y1, NULL);
                LineTo(dc, right, y1);
                for (k = 0; k < s->n; k++) {
                    int idx = (s->head - s->n + k + HIST) % HIST;
                    double v = s->v[idx];
                    if (v < 0) v = 0;
                    if (v > 100) v = 100;
                    pt[k].x = x0 + MulDiv(HIST - s->n + k, S(SPARK_W), HIST - 1);
                    pt[k].y = y1 - (int)((y1 - y0) * v / 100.0 + 0.5);
                }
                SelectObject(dc, pen);
                if (s->n > 1)
                    Polyline(dc, pt, s->n);
                SelectObject(dc, op);
                DeleteObject(base);
                DeleteObject(pen);
                right = x0 - S(8);
            }
            SetTextColor(dc, r->warn ? g_pal.warn : g_pal.text);
            SetRect(&rc, S(PAD) + S(LABEL_W), y, right, y + S(ROW_H));
            DrawTextW(dc, r->value, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
        y += S(ROW_H);
    }

    y += S(8);
    if (dc) {
        SelectObject(dc, g_fBody);
        SetTextColor(dc, g_pal.dim);
        SetRect(&rc, S(PAD), y, width - S(PAD), y + S(FOOT_H));
        DrawTextW(dc, L"Every second. Right-click the tray icon for options.", -1, &rc,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    y += S(FOOT_H) + S(PAD) / 2;
    return y;
}

static void PopupApplyFrame(void)
{
    BOOL dark = g_appsDark;
    DWORD corner = RK_DWMWCP_ROUND;

    DwmSetWindowAttribute(g_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(g_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
}

/* The popup's own place, once the user has dragged it (PopupX, PopupY in
 * HKCU\Software\RK3576\Monitor), if a monitor still shows its top left. */
static BOOL g_popupPlaced;
static ULONGLONG g_viewOpened;      /* when the popup was shown or the compact view raised */

static BOOL PopupSavedPos(POINT *p)
{
    RECT r;

    if (!SettingHas(L"PopupX") || !SettingHas(L"PopupY"))
        return FALSE;
    p->x = (LONG)SettingGet(L"PopupX", 0);
    p->y = (LONG)SettingGet(L"PopupY", 0);
    SetRect(&r, p->x, p->y, p->x + 40, p->y + 20);
    return MonitorFromRect(&r, MONITOR_DEFAULTTONULL) != NULL;
}

/* Above the tray icon, inside the work area of its monitor; or where the
 * user last dragged it. */
static void PopupShow(void)
{
    NOTIFYICONIDENTIFIER id;
    RECT icon, work;
    MONITORINFO mi;
    HMONITOR mon;
    POINT cur;
    int w, h, x, y, gap;

    memset(&id, 0, sizeof(id));
    id.cbSize = sizeof(id);
    id.hWnd = g_hwnd;
    id.uID = TRAY_ID;
    if (FAILED(Shell_NotifyIconGetRect(&id, &icon))) {
        GetCursorPos(&cur);
        SetRect(&icon, cur.x, cur.y, cur.x + 1, cur.y + 1);
    }
    g_popupPlaced = PopupSavedPos(&cur);
    if (g_popupPlaced)
        SetRect(&icon, cur.x, cur.y, cur.x + 1, cur.y + 1);
    mon = MonitorFromRect(&icon, MONITOR_DEFAULTTONEAREST);
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    work = mi.rcWork;

    /* on that monitor first, so the DPI is the monitor's */
    SetWindowPos(g_hwnd, HWND_TOPMOST, work.right - 10, work.bottom - 10, 1, 1, SWP_NOACTIVATE);
    g_dpi = GetDpiForWindow(g_hwnd);
    FontsMake();

    w = S(POPUP_W);
    h = Layout(NULL, w);
    gap = S(12);
    x = icon.right - w;
    if (x + w > work.right - gap) x = work.right - gap - w;
    if (x < work.left + gap) x = work.left + gap;
    if (icon.top >= work.bottom - 1 || icon.top > (work.top + work.bottom) / 2)
        y = work.bottom - gap - h;  /* taskbar at the bottom (or the icon is low) */
    else
        y = work.top + gap;
    if (y < work.top + gap) y = work.top + gap;
    if (g_popupPlaced) {
        /* where it was dropped, kept on that monitor whole */
        x = cur.x;
        y = cur.y;
        if (x + w > work.right) x = work.right - w;
        if (y + h > work.bottom) y = work.bottom - h;
        if (x < work.left) x = work.left;
        if (y < work.top) y = work.top;
    }

    PopupApplyFrame();
    g_viewOpened = GetTickCount64();
    SetWindowPos(g_hwnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    {
        BOOL fg = SetForegroundWindow(g_hwnd);
        wchar_t b[320];
        Diag(L"popup shown, SetForegroundWindow=%d active=%d: %ls", fg, GetForegroundWindow() == g_hwnd,
             DiagWnd(g_hwnd, b, 320));
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void PopupHide(void)
{
    if (IsWindowVisible(g_hwnd)) {
        Diag(L"popup hidden");
        ShowWindow(g_hwnd, SW_HIDE);
        g_hiddenAt = GetTickCount64();
    }
}

/* ------------------------------------------------------------ widget */

static HWND g_widget, g_widgetHost;
static BOOL g_clickThrough, g_widgetDrag;

/*
 * THE COMPACT VIEW (this widget) AND THE EXPANDED VIEW (the popup) are one
 * panel in two sizes; the chevron in each switches, and a tray click or
 * Ctrl+Alt+R opens the one used last (CompactView). Where the compact view
 * lives (WidgetPlace): on the desktop (a child of the icon window, under
 * every application), always on top, or only when opened. Opened from the
 * tray or by collapsing the popup it is raised on top until it is closed
 * the same way or another application comes to the front (g_widgetRaised,
 * ForegroundChanged).
 */
enum { WP_DESKTOP, WP_TOP, WP_DEMAND };
static int g_wplace;
static BOOL g_widgetRaised, g_viewCompact, g_hotkey, g_wbtnDown;
static RECT g_wbtn;                 /* the widget's expand button, client coordinates */

static BOOL WidgetWanted(void) { return g_wplace != WP_DEMAND || g_widgetRaised; }
static BOOL WidgetOnTop(void) { return g_wplace == WP_TOP || g_widgetRaised; }
static HWND g_childFailed;          /* the desktop window that refused a child: top-level until it changes */
static ULONGLONG g_startTick;       /* GetTickCount64 at start */
static ULONGLONG g_hostWait;        /* since when the desktop window is waited for (start, Explorer restart) */
static BOOL g_autostart;            /* started at logon (--autostart) */
static POINT g_dragOff;
static UINT g_wdpi;
static HFONT g_wfBody, g_wfHead, g_wfIcon;
static ULONGLONG g_wsig;            /* what was last drawn */
static int g_wlastw, g_wlasth;

static void MenuShow(int x, int y);

static int WS(int v)
{
    return MulDiv(v, (int)(g_wdpi ? g_wdpi : 96), 96);
}

/* The window of the desktop icons, SHELLDLL_DefView, in Progman or in the
 * WorkerW Explorer moves it into for some wallpaper modes; NULL while
 * Explorer has not made it. A child of it sits on the desktop: under every
 * application, and still there on Win+D, which hides top-level windows but
 * not the desktop's children. Not a child of Progman itself: from 24H2 on
 * Progman has no redirection surface (WS_EX_NOREDIRECTIONBITMAP) and a
 * child of it is never drawn, though it is there and takes clicks (26H2 on
 * the TaishanPi 4M); SHELLDLL_DefView is a layered window that is. */
static HWND DesktopHost(void)
{
    HWND progman = FindWindowW(L"Progman", NULL), w = NULL, dv = NULL;

    if (progman && (dv = FindWindowExW(progman, NULL, L"SHELLDLL_DefView", NULL)) != NULL)
        return dv;
    while ((w = FindWindowExW(NULL, w, L"WorkerW", NULL)) != NULL)
        if ((dv = FindWindowExW(w, NULL, L"SHELLDLL_DefView", NULL)) != NULL)
            break;
    if (!w)
        dv = NULL;
    return dv;
}

/* DesktopHost, logged when its answer changes. */
static HWND DesktopHostLogged(void)
{
    static HWND last = (HWND)(LONG_PTR)-1;
    HWND h = DesktopHost();
    wchar_t b[320];

    if (h != last) {
        Diag(L"desktop window: %ls", h ? DiagWnd(h, b, 320) : L"none (Explorer has not made SHELLDLL_DefView)");
        last = h;
    }
    return h;
}

static UINT DpiAt(POINT pt)
{
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    UINT dx = 96, dy = 96;

    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)))
        return 96;
    return dx;
}

static void WidgetFonts(void)
{
    if (g_wfBody) DeleteObject(g_wfBody);
    if (g_wfHead) DeleteObject(g_wfHead);
    if (g_wfIcon) DeleteObject(g_wfIcon);
    g_wfIcon = CreateFontW(-WS(11), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, IconFace());
    /* grey-scale antialiasing: ClearType's coloured fringes do not survive
     * being composited at a partial alpha */
    g_wfBody = CreateFontW(-WS(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_wfHead = CreateFontW(-WS(13), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

#define WPAD        10
#define WHEAD_H     20              /* the title line: the SoC and the expand button */
#define WROW_H      20
#define WLABEL_W    42
#define WSPARK_W    48

/* The default: the top right of the primary monitor's work area, 16 DIP in. */
static POINT WidgetDefaultPos(void)
{
    POINT z = { 0, 0 };
    MONITORINFO mi;
    UINT dpi;

    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromPoint(z, MONITOR_DEFAULTTOPRIMARY), &mi);
    dpi = DpiAt(z);
    z.x = mi.rcWork.right - MulDiv(16 + WIDGET_W, (int)dpi, 96);
    z.y = mi.rcWork.top + MulDiv(16, (int)dpi, 96);
    if (z.x < mi.rcWork.left)
        z.x = mi.rcWork.left;
    return z;
}

/* The saved place, if a monitor still shows it; else the default. Kept
 * whole inside that monitor's work area: a place saved on a wider or
 * rotated screen, or at another DPI, would leave most of it off screen. */
static POINT WidgetSavedPos(void)
{
    POINT p;
    RECT vs;
    MONITORINFO mi;
    UINT dpi;
    int w, h;

    if (!SettingHas(L"WidgetX") || !SettingHas(L"WidgetY"))
        return WidgetDefaultPos();
    p.x = (LONG)SettingGet(L"WidgetX", 0);
    p.y = (LONG)SettingGet(L"WidgetY", 0);
    vs.left = p.x;
    vs.top = p.y;
    vs.right = p.x + 40;
    vs.bottom = p.y + 20;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromRect(&vs, MONITOR_DEFAULTTONULL), &mi))
        return WidgetDefaultPos();
    dpi = DpiAt(p);
    w = MulDiv(WIDGET_W, (int)dpi, 96);
    h = MulDiv(WPAD * 2 + WHEAD_H + WROW_H * (g_nwrows ? g_nwrows : 5), (int)dpi, 96);
    if (p.x + w > mi.rcWork.right) p.x = mi.rcWork.right - w;
    if (p.y + h > mi.rcWork.bottom) p.y = mi.rcWork.bottom - h;
    if (p.x < mi.rcWork.left) p.x = mi.rcWork.left;
    if (p.y < mi.rcWork.top) p.y = mi.rcWork.top;
    return p;
}

static void WidgetScreenPos(POINT *p)
{
    RECT rc;

    GetWindowRect(g_widget, &rc);
    p->x = rc.left;
    p->y = rc.top;
}

/* Screen coordinates to the host's client coordinates (a child is placed in those). */
static void WidgetMoveTo(POINT scr, int w, int h, UINT flags)
{
    POINT c = scr;

    if (g_widgetHost)
        ScreenToClient(g_widgetHost, &c);
    if (!g_widgetDrag)
        Diag(L"SetWindowPos widget %p: %ls at %ld,%ld (client %ld,%ld)%ls", (void *)g_widget,
             (flags & SWP_NOZORDER) ? L"same z-order" :
             g_widgetHost ? L"HWND_TOP in the desktop" : (WidgetOnTop() ? L"HWND_TOPMOST" : L"HWND_BOTTOM"),
             scr.x, scr.y, c.x, c.y, (flags & SWP_NOSIZE) ? L"" : L", resized");
    SetWindowPos(g_widget, g_widgetHost ? HWND_TOP : (WidgetOnTop() ? HWND_TOPMOST : HWND_BOTTOM),
                 c.x, c.y, w, h, flags | SWP_NOACTIVATE);
}

static ULONGLONG Fnv(ULONGLONG h, const void *data, size_t n)
{
    const unsigned char *b = (const unsigned char *)data;

    while (n--) {
        h ^= *b++;
        h *= 1099511628211ull;
    }
    return h;
}

/* What the widget would show, as a number: when it is the same, nothing is drawn. */
static ULONGLONG WidgetSignature(int sparkH)
{
    ULONGLONG h = 1469598103934665603ull;
    int i, k;

    h = Fnv(h, &g_appsDark, sizeof(g_appsDark));
    h = Fnv(h, &g_wdpi, sizeof(g_wdpi));
    for (i = 0; i < g_nwrows; i++) {
        const Row *r = &g_wrows[i];
        h = Fnv(h, r->label, wcslen(r->label) * sizeof(wchar_t));
        h = Fnv(h, r->value, wcslen(r->value) * sizeof(wchar_t));
        h = Fnv(h, &r->warn, sizeof(r->warn));
        if (r->spark) {
            const Series *s = r->spark;
            for (k = 0; k < s->n; k++) {
                /* the graph at its pixel height */
                int px = (int)(s->v[(s->head - s->n + k + HIST) % HIST] * sparkH / 100.0 + 0.5);
                h = Fnv(h, &px, sizeof(px));
            }
            h = Fnv(h, &s->n, sizeof(s->n));
        }
    }
    return h;
}

static void WidgetPaint(BOOL force)
{
    int w, h, i, x, y, k, radius;
    BITMAPINFO bi;
    void *bits = NULL;
    HDC scr, dc;
    HBITMAP dib, old;
    COLORREF bgc, txt, dim, acc, warn, line;
    BYTE bgA;
    DWORD *px, bgpx;
    POINT pos, src = { 0, 0 };
    SIZE size;
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    RECT rc;
    ULONGLONG sig;
    UINT dpi;

    if (!g_widget)
        return;
    WidgetScreenPos(&pos);
    dpi = DpiAt(pos);
    if (dpi != g_wdpi) {
        g_wdpi = dpi;
        WidgetFonts();
        force = TRUE;
    }
    w = WS(WIDGET_W);
    h = WS(WPAD) * 2 + WS(WHEAD_H) + WS(WROW_H) * g_nwrows;
    sig = WidgetSignature(WS(WROW_H) - WS(6));
    if (!force && sig == g_wsig && w == g_wlastw && h == g_wlasth)
        return;                     /* nothing changed: no drawing at all */
    g_wsig = sig;
    g_wlastw = w;
    g_wlasth = h;

    if (g_appsDark) {
        bgc = RGB(0x20, 0x20, 0x20); bgA = 0xB8;
        txt = RGB(0xFF, 0xFF, 0xFF); dim = RGB(0xC8, 0xC8, 0xC8);
        acc = RGB(0x60, 0xCD, 0xFF); warn = RGB(0xFF, 0x99, 0xA4); line = RGB(0x50, 0x50, 0x50);
    } else {
        bgc = RGB(0xF3, 0xF3, 0xF3); bgA = 0xC8;
        txt = RGB(0x1A, 0x1A, 0x1A); dim = RGB(0x50, 0x50, 0x50);
        acc = RGB(0x00, 0x5F, 0xB8); warn = RGB(0xC4, 0x2B, 0x1C); line = RGB(0xC8, 0xC8, 0xC8);
    }

    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    scr = GetDC(NULL);
    dc = CreateCompatibleDC(scr);
    dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!dib || !bits) {
        DeleteDC(dc);
        ReleaseDC(NULL, scr);
        return;
    }
    old = (HBITMAP)SelectObject(dc, dib);
    {
        HBRUSH b = CreateSolidBrush(bgc);
        SetRect(&rc, 0, 0, w, h);
        FillRect(dc, &rc, b);
        DeleteObject(b);
    }
    SetBkMode(dc, TRANSPARENT);
    y = WS(WPAD);
    SelectObject(dc, g_wfHead);
    SetTextColor(dc, txt);
    SetRect(&rc, WS(WPAD), y, w - WS(WPAD), y + WS(WHEAD_H));
    DrawTextW(dc, g_soc, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SetRect(&g_wbtn, w - WS(WPAD) - WS(WHEAD_H), y - WS(4), w - WS(WPAD) + WS(4), y + WS(WHEAD_H));
    SelectObject(dc, g_wfIcon);
    SetTextColor(dc, dim);
    DrawTextW(dc, GLYPH_EXPAND, -1, &g_wbtn, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    y += WS(WHEAD_H);
    for (i = 0; i < g_nwrows; i++) {
        const Row *r = &g_wrows[i];
        int right = w - WS(WPAD);

        SelectObject(dc, g_wfHead);
        SetTextColor(dc, dim);
        SetRect(&rc, WS(WPAD), y, WS(WPAD) + WS(WLABEL_W), y + WS(WROW_H));
        DrawTextW(dc, r->label, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (r->spark) {
            const Series *s = r->spark;
            int x0 = right - WS(WSPARK_W), y0 = y + WS(3), y1 = y + WS(WROW_H) - WS(3);
            HPEN base = CreatePen(PS_SOLID, 1, line), pen = CreatePen(PS_SOLID, WS(1), acc);
            HPEN op = (HPEN)SelectObject(dc, base);
            POINT pt[HIST];

            MoveToEx(dc, x0, y1, NULL);
            LineTo(dc, right, y1);
            for (k = 0; k < s->n; k++) {
                double v = s->v[(s->head - s->n + k + HIST) % HIST];
                if (v < 0) v = 0;
                if (v > 100) v = 100;
                pt[k].x = x0 + MulDiv(HIST - s->n + k, WS(WSPARK_W), HIST - 1);
                pt[k].y = y1 - (int)((y1 - y0) * v / 100.0 + 0.5);
            }
            SelectObject(dc, pen);
            if (s->n > 1)
                Polyline(dc, pt, s->n);
            SelectObject(dc, op);
            DeleteObject(base);
            DeleteObject(pen);
            right = x0 - WS(6);
        }
        SelectObject(dc, g_wfBody);
        SetTextColor(dc, r->warn ? warn : txt);
        SetRect(&rc, WS(WPAD) + WS(WLABEL_W), y, right, y + WS(WROW_H));
        DrawTextW(dc, r->value, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        y += WS(WROW_H);
    }
    GdiFlush();

    /* Alpha: the background at bgA, everything drawn on it opaque, the
     * rounded corners cut out; premultiplied, as UpdateLayeredWindow wants. */
    px = (DWORD *)bits;
    bgpx = ((DWORD)GetRValue(bgc) << 16) | ((DWORD)GetGValue(bgc) << 8) | GetBValue(bgc);
    radius = WS(8);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            DWORD p = px[y * w + x] & 0x00FFFFFF, a = p == bgpx ? bgA : 255;
            int cx = x < radius ? radius - x : (x >= w - radius ? x - (w - radius - 1) : 0);
            int cy = y < radius ? radius - y : (y >= h - radius ? y - (h - radius - 1) : 0);
            if (cx && cy && cx * cx + cy * cy > radius * radius)
                a = 0;
            px[y * w + x] = (a << 24) |
                            ((((p >> 16) & 0xFF) * a / 255) << 16) |
                            ((((p >> 8) & 0xFF) * a / 255) << 8) |
                            ((p & 0xFF) * a / 255);
        }
    }
    size.cx = w;
    size.cy = h;
    UpdateLayeredWindow(g_widget, scr, NULL, &size, dc, &src, 0, &bf, ULW_ALPHA);
    SelectObject(dc, old);
    DeleteObject(dib);
    DeleteDC(dc);
    ReleaseDC(NULL, scr);
}

static void WidgetApplyClickThrough(void)
{
    LONG_PTR ex;

    if (!g_widget)
        return;
    ex = GetWindowLongPtrW(g_widget, GWL_EXSTYLE);
    ex = g_clickThrough ? (ex | WS_EX_TRANSPARENT) : (ex & ~(LONG_PTR)WS_EX_TRANSPARENT);
    SetWindowLongPtrW(g_widget, GWL_EXSTYLE, ex);
}

static void WidgetDestroy(const wchar_t *why)
{
    wchar_t b[320];

    if (g_widget) {
        HWND w = g_widget;
        Diag(L"destroy widget (%ls): %ls", why, DiagWnd(w, b, 320));
        g_widget = NULL;
        DestroyWindow(w);
    }
    g_widgetHost = NULL;
}

static const wchar_t *PlaceName(void)
{
    static const wchar_t *const n[] = { L"desktop", L"top", L"when opened" };
    return n[g_wplace >= WP_DESKTOP && g_wplace <= WP_DEMAND ? g_wplace : 0];
}

static void WidgetCreate(void)
{
    /* CreateWindowExW of a child of Explorer's desktop waits on Explorer,
     * and the thread handles sent messages meanwhile: Explorer's
     * TaskbarCreated at logon came in there and its WidgetCreate made a
     * second widget, which the outer call then lost (never painted again). */
    static BOOL creating;
    POINT pos;
    HWND host;
    wchar_t b[320];
    const wchar_t *kind;

    if (g_widget || creating)
        return;
    creating = TRUE;
    pos = WidgetSavedPos();
    host = WidgetOnTop() ? NULL : DesktopHostLogged();
    /* at logon, or when Explorer restarts, it may not have made the desktop
     * yet: wait for it (WidgetTick tries every second) rather than show the
     * fallback */
    if (!WidgetOnTop() && !host && GetTickCount64() - g_hostWait < 60000) {
        creating = FALSE;
        return;
    }
    kind = WidgetOnTop() ? L"topmost window" : L"child of the desktop";
    if (WidgetOnTop())  /* always on top, or opened: a topmost top-level window */
        g_widget = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                                   WIDGET_CLASS, APP_NAME, WS_POPUP, pos.x, pos.y, 1, 1, NULL, NULL,
                                   GetModuleHandleW(NULL), NULL);
    else if (host && host != g_childFailed) {
        /* a child of the desktop's icon window (see DesktopHost); a layered
         * child needs the Windows 8+ entry in the manifest, which it has */
        POINT c = pos;
        ScreenToClient(host, &c);
        g_widget = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE, WIDGET_CLASS, APP_NAME,
                                   WS_CHILD | WS_CLIPSIBLINGS, c.x, c.y, 1, 1, host, NULL,
                                   GetModuleHandleW(NULL), NULL);
        if (g_widget) {
            g_widgetHost = host;
        } else {
            Diag(L"create: the desktop window %p refused a child (error %lu)", (void *)host, GetLastError());
            g_childFailed = host;
        }
    }
    if (!g_widget && !WidgetOnTop())
        kind = L"bottom-most window (no desktop window)";
    if (!g_widget)      /* no desktop window: a bottom-most top-level window (Win+D hides it) */
        g_widget = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, WIDGET_CLASS, APP_NAME,
                                   WS_POPUP, pos.x, pos.y, 1, 1, NULL, NULL, GetModuleHandleW(NULL), NULL);
    creating = FALSE;
    if (!g_widget) {
        Diag(L"create: failed (error %lu)", GetLastError());
        return;
    }
    WidgetApplyClickThrough();
    g_wdpi = 0;
    g_wsig = 0;
    WidgetMoveTo(pos, 1, 1, 0);
    WidgetPaint(TRUE);
    ShowWindow(g_widget, SW_SHOWNOACTIVATE);
    Diag(L"create widget, place %ls%ls, %ls: %ls", PlaceName(), g_widgetRaised ? L" (raised)" : L"", kind,
         DiagWnd(g_widget, b, 320));
}

/* At its saved place, kept on screen (WidgetSavedPos): after a display
 * change the old place may be on no monitor, and a child of the desktop
 * keeps its place relative to SHELLDLL_DefView, whose origin can move. */
static void WidgetReplace(const wchar_t *why)
{
    POINT want, cur;

    if (!g_widget || g_widgetDrag)
        return;
    want = WidgetSavedPos();
    WidgetScreenPos(&cur);
    if (cur.x == want.x && cur.y == want.y)
        return;
    Diag(L"move widget (%ls): %ld,%ld -> %ld,%ld", why, cur.x, cur.y, want.x, want.y);
    WidgetMoveTo(want, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    WidgetPaint(TRUE);
}

static BOOL ForegroundOurs(void)
{
    DWORD pid = 0;

    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

/*
 * The self-check, every 5 s: is each view where its settings say? A
 * widget that should not be there, one that is hidden, has lost its
 * parent, has the wrong topmost state for its place, is off every monitor
 * or is drawn for another DPI is put right, and the log says so. The state
 * is logged when it changes and once a minute.
 */
static int g_popupStray;
static ULONGLONG g_replaceUntil;    /* re-place the widget each second until then (display change) */

static void ViewsCheck(void)
{
    static wchar_t last[320];
    static ULONGLONG lastAt;
    wchar_t b[320];
    RECT rc;
    MONITORINFO mi;
    HMONITOR mon;
    BOOL top;
    POINT pos;

    g_diag = SettingGet(L"DiagLog", 0) != 0;
    if (g_widgetDrag)
        return;
    if (IsWindowVisible(g_hwnd) && !ForegroundOurs()) {
        if (++g_popupStray >= 2) {
            Diag(L"repair: the popup is shown but not active for 10 s: hidden");
            PopupHide();
            g_popupStray = 0;
        }
    } else {
        g_popupStray = 0;
    }
    if (g_widget && !IsWindow(g_widget)) {
        Diag(L"repair: the widget %p is gone", (void *)g_widget);
        g_widget = NULL;
        g_widgetHost = NULL;
    }
    if (g_widget && !WidgetWanted()) {
        WidgetDestroy(L"repair: not wanted in this place");
        return;
    }
    if (!g_widget)
        goto state;
    if (WidgetOnTop() && g_widgetHost) {
        WidgetDestroy(L"repair: a child of the desktop where a topmost window belongs");
        WidgetCreate();
        return;
    }
    if (g_widgetHost && (!IsWindow(g_widgetHost) || GetAncestor(g_widget, GA_PARENT) != g_widgetHost)) {
        WidgetDestroy(L"repair: its desktop window is gone or is not its parent");
        WidgetCreate();
        return;
    }
    if (!g_widgetHost) {
        top = (GetWindowLongPtrW(g_widget, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        if (top != WidgetOnTop()) {
            Diag(L"repair: topmost=%d in place %ls%ls: set to %d", top, PlaceName(),
                 g_widgetRaised ? L" (raised)" : L"", WidgetOnTop());
            SetWindowPos(g_widget, WidgetOnTop() ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            if (!WidgetOnTop())
                SetWindowPos(g_widget, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
    if (!IsWindowVisible(g_widget)) {
        Diag(L"repair: the widget is hidden: shown");
        ShowWindow(g_widget, SW_SHOWNOACTIVATE);
    }
    GetWindowRect(g_widget, &rc);
    mon = MonitorFromRect(&rc, MONITOR_DEFAULTTONULL);
    mi.cbSize = sizeof(mi);
    if (!mon || !GetMonitorInfoW(mon, &mi) || rc.left < mi.rcMonitor.left || rc.top < mi.rcMonitor.top ||
        rc.right > mi.rcMonitor.right || rc.bottom > mi.rcMonitor.bottom) {
        Diag(L"repair: the widget is not whole on a monitor: %ls", DiagWnd(g_widget, b, 320));
        WidgetReplace(L"self-check");
        GetWindowRect(g_widget, &rc);
    }
    pos.x = rc.left;
    pos.y = rc.top;
    if (rc.right - rc.left != MulDiv(WIDGET_W, (int)DpiAt(pos), 96)) {
        Diag(L"repair: the widget is %ld wide, not drawn for %u DPI: redrawn", rc.right - rc.left, DpiAt(pos));
        WidgetPaint(TRUE);
    }
state:
    if (!g_diag)
        return;
    swprintf(b, 320, L"place %ls%ls compact=%d popup=%d widget %ls", PlaceName(), g_widgetRaised ? L" (raised)" : L"",
             g_viewCompact, IsWindowVisible(g_hwnd) != 0, g_widget ? L"" : L"(none)");
    if (g_widget) {
        size_t k = wcslen(b);
        DiagWnd(g_widget, b + k, (int)(320 - k));
    }
    if (wcscmp(b, last) || GetTickCount64() - lastAt >= 60000) {
        Diag(L"check: %ls", b);
        wcscpy_s(last, 320, b);
        lastAt = GetTickCount64();
    }
}

/* Each second: draw if something changed; every few seconds, check the
 * host is still the desktop's (Explorer restarted, or moved the icons into
 * another window) and that nothing of the desktop's own covers the widget. */
static void WidgetTick(void)
{
    HWND host;

    if (g_replaceUntil) {
        if (GetTickCount64() < g_replaceUntil)
            WidgetReplace(L"display change");
        else
            g_replaceUntil = 0;
    }
    if (g_tick % 5 == 0)
        ViewsCheck();
    if (!WidgetWanted())
        return;
    if (!g_widget) {
        WidgetCreate();
        return;
    }
    if (g_tick % 5 == 0 && !g_widgetDrag) {
        host = DesktopHostLogged();
        if (g_widgetHost ? (!IsWindow(g_widgetHost) || host != g_widgetHost)
                         : (!WidgetOnTop() && host != NULL && host != g_childFailed)) {
            WidgetDestroy(g_widgetHost ? L"the desktop window changed" : L"a desktop window is there now");
            WidgetCreate();
            return;
        }
    }
    if (g_widgetHost && !g_widgetDrag && GetWindow(g_widget, GW_HWNDPREV)) {
        wchar_t b[320];
        Diag(L"z-order: %ls is above the widget in the desktop window: widget raised",
             DiagWnd(GetWindow(g_widget, GW_HWNDPREV), b, 320));
        SetWindowPos(g_widget, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    WidgetPaint(FALSE);
}

/* Make the widget what WidgetPlace and g_widgetRaised say now. */
static void WidgetApply(const wchar_t *why)
{
    WidgetDestroy(why);
    if (WidgetWanted())
        WidgetCreate();
}

static void WidgetPlaceSet(int place)
{
    g_wplace = place;
    g_widgetRaised = FALSE;
    SettingSet(L"WidgetPlace", (DWORD)place);
    SettingSet(L"Widget", place != WP_DEMAND);     /* what older versions read */
    WidgetApply(L"place chosen in the menu");
}

static void PopupShow(void);
static void PopupHide(void);

/* The expand button of the compact view. */
static void ViewExpand(void)
{
    g_viewCompact = FALSE;
    SettingSet(L"CompactView", 0);
    if (g_widgetRaised) {
        g_widgetRaised = FALSE;
        WidgetApply(L"expanded to the popup");
    }
    PopupShow();
}

/* The collapse button of the expanded view: the compact view, on top. */
static void ViewCollapse(void)
{
    g_viewCompact = TRUE;
    SettingSet(L"CompactView", 1);
    PopupHide();
    if (g_wplace != WP_TOP && !g_widgetRaised) {
        g_widgetRaised = TRUE;
        g_viewOpened = GetTickCount64();
        WidgetApply(L"collapsed from the popup: raised");
    }
}

/* A tray click or Ctrl+Alt+R: open or close the view used last. A compact
 * view that is always on top is in sight already: the expanded one then. */
static void ViewToggle(void)
{
    if (!g_viewCompact || g_wplace == WP_TOP) {
        /* a click on the icon while the popup was open first hid it
         * (deactivation); do not open it again at once */
        if (IsWindowVisible(g_hwnd))
            PopupHide();
        else if (GetTickCount64() - g_hiddenAt > 300)
            PopupShow();
        return;
    }
    g_widgetRaised = !g_widgetRaised;
    g_viewOpened = GetTickCount64();
    WidgetApply(g_widgetRaised ? L"tray or hotkey: raised" : L"tray or hotkey: put back");
}

/* An opened view is put away when another application comes to the front,
 * as a flyout is: the popup hides, a raised compact view goes back to the
 * desktop or closes. The popup also hides on WM_ACTIVATE, but only once it
 * was active: when Windows refused it the foreground (SetForegroundWindow
 * is not always allowed) it stayed on top, topmost, until clicked. A compact
 * view raised from the tray or by collapsing the popup stayed topmost while
 * "on the desktop" was chosen until the next tray click. The taskbar and
 * its flyouts do not count: the click that opens a view goes there first. */
static BOOL ForegroundIgnored(HWND h)
{
    static const wchar_t *const shell[] = {
        L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"NotifyIconOverflowWindow",
        L"TopLevelWindowForOverflowXamlIsland", L"XamlExplorerHostIslandWindow",
    };
    wchar_t cls[64];
    DWORD pid = 0;
    size_t i;

    if (!h)
        return TRUE;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId())
        return TRUE;
    if (!GetClassNameW(h, cls, 64))
        return FALSE;
    for (i = 0; i < sizeof(shell) / sizeof(shell[0]); i++)
        if (!wcscmp(cls, shell[i]))
            return TRUE;
    return FALSE;
}

static void CALLBACK ForegroundChanged(HWINEVENTHOOK hook, DWORD ev, HWND h, LONG obj, LONG child,
                                       DWORD thread, DWORD ms)
{
    (void)hook; (void)ev; (void)obj; (void)child; (void)thread; (void)ms;
    if (ForegroundIgnored(h) || GetTickCount64() - g_viewOpened < 500)
        return;
    if (IsWindowVisible(g_hwnd) || g_widgetRaised) {
        wchar_t b[320];
        Diag(L"foreground: %ls", DiagWnd(h, b, 320));
    }
    if (IsWindowVisible(g_hwnd))
        PopupHide();
    if (g_widgetRaised && !g_widgetDrag && g_wplace != WP_TOP) {
        g_widgetRaised = FALSE;
        WidgetApply(L"another application came to the front: put back");
    }
}

static LRESULT CALLBACK WidgetProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    POINT p;

    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
        p.x = GET_X_LPARAM(lp);
        p.y = GET_Y_LPARAM(lp);
        if (PtInRect(&g_wbtn, p)) {     /* the expand button */
            g_wbtnDown = TRUE;
            SetCapture(hwnd);
            return 0;
        }
        GetCursorPos(&p);
        WidgetScreenPos(&g_dragOff);
        g_dragOff.x = p.x - g_dragOff.x;
        g_dragOff.y = p.y - g_dragOff.y;
        g_widgetDrag = TRUE;
        SetCapture(hwnd);
        return 0;
    case WM_MOUSEMOVE:
        if (g_widgetDrag) {
            GetCursorPos(&p);
            p.x -= g_dragOff.x;
            p.y -= g_dragOff.y;
            WidgetMoveTo(p, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (g_wbtnDown) {
            g_wbtnDown = FALSE;
            if (msg == WM_LBUTTONUP) {
                ReleaseCapture();
                p.x = GET_X_LPARAM(lp);
                p.y = GET_Y_LPARAM(lp);
                if (PtInRect(&g_wbtn, p))
                    ViewExpand();
            }
            return 0;
        }
        if (g_widgetDrag) {
            g_widgetDrag = FALSE;
            if (msg == WM_LBUTTONUP)
                ReleaseCapture();
            WidgetScreenPos(&p);
            SettingSet(L"WidgetX", (DWORD)p.x);
            SettingSet(L"WidgetY", (DWORD)p.y);
            Diag(L"widget dragged to %ld,%ld (saved)", p.x, p.y);
            WidgetPaint(FALSE);     /* another monitor's DPI */
        }
        return 0;
    case WM_RBUTTONUP:
        GetCursorPos(&p);
        MenuShow(p.x, p.y);
        return 0;
    case WM_DESTROY:
        /* also when Explorer goes away and takes its children with it;
         * WidgetTick makes a new one */
        if (hwnd == g_widget) {
            Diag(L"widget %p destroyed from outside (its desktop window went away)", (void *)hwnd);
            g_widget = NULL;
            g_widgetHost = NULL;
        }
        return 0;
    case WM_DPICHANGED:
        Diag(L"widget WM_DPICHANGED %u", HIWORD(wp));
        WidgetPaint(TRUE);
        return 0;
    default:
        (void)lp;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

/* A performance mode was chosen, in the popup or the tray menu. */
static void ModeChoose(int mode)
{
    PerfUiChoose(g_hwnd, WM_PERFMODE, mode);
    if (!g_warm)
        BuildRows();                /* says that it waits for Windows' question */
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static BOOL g_audioSwitch;          /* AutoSwitchHeadphones */
static HWINEVENTHOOK g_fgHook;

static void MenuShow(int x, int y)
{
    HMENU m = CreatePopupMenu();
    UINT cmd;

    AppendMenuW(m, MF_STRING, IDM_SHOW, g_hotkey ? L"Show\tCtrl+Alt+R" : L"Show");
    AppendMenuW(m, MF_STRING | (g_viewCompact ? MF_CHECKED : 0), IDM_VIEWCOMPACT, L"Open the compact view");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_PLACE_DESKTOP, L"Compact view on the desktop");
    AppendMenuW(m, MF_STRING, IDM_PLACE_TOP, L"Compact view always on top");
    AppendMenuW(m, MF_STRING, IDM_PLACE_DEMAND, L"Compact view only when opened");
    CheckMenuRadioItem(m, IDM_PLACE_DESKTOP, IDM_PLACE_DEMAND, IDM_PLACE_DESKTOP + (UINT)g_wplace, MF_BYCOMMAND);
    AppendMenuW(m, MF_STRING | (g_clickThrough ? MF_CHECKED : 0) | (WidgetWanted() ? 0 : MF_GRAYED), IDM_CLICKTHRU,
                L"Compact view click-through");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    if (PerfUiShown()) {
        HMENU pm = CreatePopupMenu();
        int i;

        PerfUiRefresh();
        for (i = 0; i < PM_MODES; i++)
            AppendMenuW(pm, MF_STRING, IDM_PERF + (UINT)i, PerfUiName(i));
        CheckMenuRadioItem(pm, IDM_PERF, IDM_PERF + PM_MODES - 1, IDM_PERF + (UINT)PerfUiMode(), MF_BYCOMMAND);
        /* destroyed with m */
        AppendMenuW(m, MF_POPUP | (PerfUiBusy() ? MF_GRAYED : 0), (UINT_PTR)pm, PerfUiTitle());
    }
    /* greyed where setting the default device cannot work (audioswitch.cpp) */
    AppendMenuW(m, MF_STRING | (g_audioSwitch ? MF_CHECKED : 0) | (AudioSwitchAvailable() ? 0 : MF_GRAYED),
                IDM_AUDIOSWITCH, L"\u81ea\u52a8\u5207\u6362\u8033\u673a");
    if (AutostartMachine())
        AppendMenuW(m, MF_STRING | MF_CHECKED | MF_GRAYED, IDM_AUTOSTART, L"Start with Windows (all users, installed)");
    else
        AppendMenuW(m, MF_STRING | (AutostartGet() ? MF_CHECKED : 0), IDM_AUTOSTART, L"Start with Windows");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"Exit");
    SetMenuDefaultItem(m, IDM_SHOW, FALSE);
    SetForegroundWindow(g_hwnd);
    cmd = (UINT)TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RIGHTALIGN,
                                 x, y, g_hwnd, NULL);
    DestroyMenu(m);
    PostMessageW(g_hwnd, WM_NULL, 0, 0);
    switch (cmd) {
    case IDM_SHOW:
        if (!g_viewCompact || g_wplace == WP_TOP)
            PopupShow();
        else if (!g_widgetRaised)
            ViewToggle();
        break;
    case IDM_VIEWCOMPACT:
        g_viewCompact = !g_viewCompact;
        SettingSet(L"CompactView", g_viewCompact ? 1 : 0);
        break;
    case IDM_PLACE_DESKTOP:
    case IDM_PLACE_TOP:
    case IDM_PLACE_DEMAND:
        WidgetPlaceSet((int)(cmd - IDM_PLACE_DESKTOP));
        break;
    case IDM_PERF + PM_OFF:
    case IDM_PERF + PM_PERFORMANCE:
    case IDM_PERF + PM_BALANCED:
    case IDM_PERF + PM_QUIET:
        ModeChoose((int)cmd - IDM_PERF);
        break;
    case IDM_AUTOSTART:
        AutostartSet(!AutostartGet());
        break;
    case IDM_CLICKTHRU:
        g_clickThrough = !g_clickThrough;
        SettingSet(L"WidgetClickThrough", g_clickThrough ? 1 : 0);
        WidgetApplyClickThrough();
        break;
    case IDM_AUDIOSWITCH:
        g_audioSwitch = !g_audioSwitch;
        SettingSet(L"AutoSwitchHeadphones", g_audioSwitch ? 1 : 0);
        AudioSwitchSetEnabled(g_audioSwitch);
        break;
    case IDM_EXIT:
        DestroyWindow(g_hwnd);
        break;
    default:
        break;
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_msgTaskbarCreated && msg != 0) {
        g_trayAdded = FALSE;        /* explorer restarted */
        Diag(L"TaskbarCreated: Explorer (re)started");
        TrayUpdate(TRUE);
        g_hostWait = GetTickCount64();
        g_childFailed = NULL;
        if (WidgetWanted()) {       /* its desktop went with it */
            WidgetDestroy(L"Explorer restarted (TaskbarCreated)");
            WidgetCreate();
        }
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        if (wp == TIMER_SAMPLE) {
            ULONGLONG up = GetTickCount64() - g_startTick;

            /* started at logon: the first minute is the busiest of the
             * session, so the first PDH open waits a few seconds, and the
             * process runs in background mode (CPU, I/O and memory
             * priority) for the minute */
            if (g_autostart && up >= 60000) {
                SetPriorityClass(GetCurrentProcess(), PROCESS_MODE_BACKGROUND_END);
                g_autostart = FALSE;
            }
            if (g_warm && g_autostart && up < 5000) {
                TrayUpdate(FALSE);
                WidgetTick();
                return 0;
            }
            Sample();
            TrayUpdate(FALSE);
            WidgetTick();
            if (IsWindowVisible(hwnd)) {
                RECT rc;
                int h = Layout(NULL, S(POPUP_W));
                GetWindowRect(hwnd, &rc);
                if (rc.bottom - rc.top != h)    /* a zone or an NPU core came or went */
                    SetWindowPos(hwnd, NULL, rc.left, g_popupPlaced ? rc.top : rc.bottom - h,
                                 S(POPUP_W), h, SWP_NOZORDER | SWP_NOACTIVATE);
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    case WM_TRAY:
        switch (LOWORD(lp)) {
        case NIN_SELECT:            /* NOTIFYICON_VERSION_4: the click, once */
        case NIN_KEYSELECT:
            ViewToggle();
            break;
        case WM_CONTEXTMENU:
            MenuShow(GET_X_LPARAM(wp), GET_Y_LPARAM(wp));
            break;
        default:
            break;
        }
        return 0;
    case WM_SHOWPOPUP:
        PopupShow();
        return 0;
    case WM_HOTKEY:
        if (wp == HOTKEY_ID)
            ViewToggle();
        return 0;
    case WM_LBUTTONUP: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (PtInRect(&g_pbtn, pt))      /* the collapse button */
            ViewCollapse();
        else if (ModeAt(pt) >= 0)
            ModeChoose(ModeAt(pt));
        return 0;
    }
    case WM_PERFMODE:
        /* Windows' question took the foreground and the popup hid: show it
         * again, with what came of it */
        PerfUiDone(wp, lp);
        if (!g_warm)
            BuildRows();
        PopupShow();
        return 0;
    case WM_AUDIOSWITCH:
        AudioSwitchPoll();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE)
            PopupHide();
        return 0;
    case WM_NCHITTEST: {
        /* the whole popup is its title bar: drag it anywhere, but the
         * collapse button and the performance modes are buttons */
        LRESULT r = DefWindowProcW(hwnd, msg, wp, lp);
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        if (r == HTCLIENT && (PtInRect(&g_pbtn, pt) || ModeAt(pt) >= 0))
            return HTCLIENT;
        return r == HTCLIENT ? HTCAPTION : r;
    }
    case WM_EXITSIZEMOVE: {
        RECT rc;
        GetWindowRect(hwnd, &rc);
        SettingSet(L"PopupX", (DWORD)rc.left);
        SettingSet(L"PopupY", (DWORD)rc.top);
        g_popupPlaced = TRUE;
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE)
            PopupHide();
        return 0;
    case WM_DISPLAYCHANGE:
        /* a mode change, or a monitor came or went (HDMI hot-plug): the
         * saved place may be on no monitor now, the DPI may differ, and
         * Explorer may make its desktop windows again (WidgetTick) */
        Diag(L"WM_DISPLAYCHANGE %ux%u %u bpp", LOWORD(lp), HIWORD(lp), (UINT)wp);
        DiagMonitors();
        PopupHide();
        g_replaceUntil = GetTickCount64() + 6000;
        return 0;
    case WM_SETTINGCHANGE:
        if (wp == SPI_SETWORKAREA) {    /* the taskbar moved or changed size */
            Diag(L"WM_SETTINGCHANGE SPI_SETWORKAREA");
            g_replaceUntil = GetTickCount64() + 3000;
        } else if (lp) {
            Diag(L"WM_SETTINGCHANGE %ls", (const wchar_t *)lp);
        }
        if (lp && !wcscmp((const wchar_t *)lp, L"ImmersiveColorSet")) {
            ThemeRead();
            PopupApplyFrame();
            TrayUpdate(FALSE);
            WidgetPaint(TRUE);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_DPICHANGED:
        Diag(L"popup WM_DPICHANGED %u", HIWORD(wp));
        g_dpi = HIWORD(wp);
        FontsMake();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps), mem;
        RECT rc;
        HBITMAP bmp, old;
        HBRUSH bg;

        GetClientRect(hwnd, &rc);
        mem = CreateCompatibleDC(dc);
        bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        old = (HBITMAP)SelectObject(mem, bmp);
        bg = CreateSolidBrush(g_pal.bg);
        FillRect(mem, &rc, bg);
        DeleteObject(bg);
        Layout(mem, rc.right);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        if (g_fgHook)
            UnhookWinEvent(g_fgHook);
        AudioSwitchStop();
        KillTimer(hwnd, TIMER_SAMPLE);
        WidgetDestroy(L"exit");
        TrayRemove();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

/* ------------------------------------------------------------ --once */

static void Out(const wchar_t *s)
{
    static HANDLE h = NULL;
    static BOOL console;
    DWORD mode, n;
    char buf[1024];
    int len;

    if (!h) {
        h = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!h || h == INVALID_HANDLE_VALUE) {
            if (AttachConsole(ATTACH_PARENT_PROCESS))
                h = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        }
        console = h && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode);
    }
    if (!h || h == INVALID_HANDLE_VALUE)
        return;
    if (console) {
        WriteConsoleW(h, s, (DWORD)wcslen(s), &n, NULL);
    } else {
        len = WideCharToMultiByte(CP_UTF8, 0, s, -1, buf, sizeof(buf), NULL, NULL);
        if (len > 1)
            WriteFile(h, buf, (DWORD)(len - 1), &n, NULL);
    }
}

static int RunOnce(void)
{
    wchar_t line[256];
    int i;

    Sample();
    Sleep(SAMPLE_MS);
    Sample();
    swprintf(line, 256, L"%ls on %ls\r\n\r\n", APP_NAME, g_soc);
    Out(line);
    for (i = 0; i < g_nrows; i++) {
        const Row *r = &g_rows[i];
        if (r->kind == R_HEAD)
            swprintf(line, 256, L"%ls%ls\r\n", i ? L"\r\n" : L"", r->label);
        else if (r->kind == R_NOTE)
            swprintf(line, 256, L"  (%ls)\r\n", r->value);
        else
            swprintf(line, 256, L"  %-22ls %ls\r\n", r->label, r->value);
        Out(line);
    }
    Out(L"\r\ncounters:\r\n");
    for (i = 0; i < C_COUNT; i++) {
        swprintf(line, 256, L"  %-8ls %ls\r\n", g_ctr[i].ok ? L"found" : L"absent", g_ctr[i].paths[0]);
        Out(line);
    }
    {
        /* reports only: --once never changes the default device */
        wchar_t sw[512];
        AudioSwitchDescribe(SettingGet(L"AutoSwitchHeadphones", 1) != 0, sw, 512);
        Out(L"\r\n");
        Out(sw);
        Out(L"\r\n");
    }
    return 0;
}

/* ------------------------------------------------------------ --shot */

/*
 * --shot <file.bmp> <mode 0..3> [zh] [dark] [restart] [lost]
 * draws the popup at 200 % into a file, with this machine's numbers and a
 * made-up performance mode state, for CI. It opens no window.
 */
static int Shot(int argc, wchar_t **argv)
{
    BITMAPFILEHEADER fh;
    BITMAPINFO bi;
    HDC dc;
    HBITMAP bmp, old;
    HBRUSH bg;
    HANDLE f;
    void *bits = NULL;
    BOOL zh = FALSE, lost = FALSE, dark = FALSE, ok;
    unsigned restart = 0;
    RECT rc;
    DWORD n;
    int i, w, h, mode = _wtoi(argv[3]);

    if (mode < 0 || mode >= PM_MODES)
        return 1;
    for (i = 4; i < argc; i++) {
        zh |= !wcscmp(argv[i], L"zh");
        dark |= !wcscmp(argv[i], L"dark");
        lost |= !wcscmp(argv[i], L"lost");
        if (!wcscmp(argv[i], L"restart"))
            restart = (1u << PM_GPU) | (1u << PM_FAN);
    }
    PerfUiDemo(mode, zh, restart, lost);
    PaletteSet(dark);
    Sample();
    Sleep(SAMPLE_MS);
    Sample();
    g_dpi = 192;
    FontsMake();
    w = S(POPUP_W);
    h = Layout(NULL, w);
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    dc = CreateCompatibleDC(NULL);
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits)
        return 1;
    old = (HBITMAP)SelectObject(dc, bmp);
    SetRect(&rc, 0, 0, w, h);
    bg = CreateSolidBrush(g_pal.bg);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    Layout(dc, w);
    GdiFlush();
    memset(&fh, 0, sizeof(fh));
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(bi.bmiHeader);
    fh.bfSize = fh.bfOffBits + (DWORD)(w * h * 4);
    f = CreateFileW(argv[2], GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok = f != INVALID_HANDLE_VALUE && WriteFile(f, &fh, sizeof(fh), &n, NULL) &&
         WriteFile(f, &bi.bmiHeader, sizeof(bi.bmiHeader), &n, NULL) && WriteFile(f, bits, (DWORD)(w * h * 4), &n, NULL);
    if (f != INVALID_HANDLE_VALUE)
        CloseHandle(f);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    return ok ? 0 : 1;
}

/* ------------------------------------------------------------ main */

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show)
{
    WNDCLASSEXW wc;
    HANDLE mutex;
    MSG m;

    (void)prev;
    (void)show;

    g_startTick = GetTickCount64();
    g_hostWait = g_startTick;
    SocInit();
    ClustersInit();
    ThemeRead();

    PerfUiInit(!wcsncmp(g_soc, L"RK35", 4));

    {
        int argc = 0;
        wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);

        if (argv && argc >= 4 && !wcscmp(argv[1], L"--shot"))
            return Shot(argc, argv);
        LocalFree(argv);
    }
    if (cmd && wcsstr(cmd, L"--once"))
        return RunOnce();

    mutex = CreateMutexW(NULL, TRUE, APP_MUTEX);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(APP_CLASS, NULL);
        /* started again at logon (HKLM and HKCU Run both set): stay quiet */
        if (other && !(cmd && wcsstr(cmd, L"--autostart"))) {
            DWORD pid = 0;
            /* this process may take the foreground (just started by the
             * user); the running one may not unless given it, and a popup
             * that is never active never hides */
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(other, WM_SHOWPOPUP, 0, 0);
        }
        return 0;
    }

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = APP_CLASS;
    wc.style = CS_DROPSHADOW;
    if (!RegisterClassExW(&wc))
        return 1;
    wc.lpfnWndProc = WidgetProc;
    wc.lpszClassName = WIDGET_CLASS;
    wc.style = 0;
    if (!RegisterClassExW(&wc))
        return 1;
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, APP_CLASS, APP_NAME, WS_POPUP,
                             0, 0, 1, 1, NULL, NULL, inst, NULL);
    if (!g_hwnd)
        return 1;
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_dpi = GetDpiForWindow(g_hwnd);
    FontsMake();

    g_autostart = cmd && wcsstr(cmd, L"--autostart") != NULL;
    if (g_autostart) {
        SetPriorityClass(GetCurrentProcess(), PROCESS_MODE_BACKGROUND_BEGIN);
        BuildWarmRows();
    } else {
        Sample();
    }
    TrayUpdate(TRUE);
    g_clickThrough = SettingGet(L"WidgetClickThrough", 0) != 0;
    /* WidgetPlace, else the older Widget on/off (the installer sets
     * Widget = 1 in HKLM): on the desktop, or only when opened */
    g_wplace = SettingHas(L"WidgetPlace") ? (int)SettingGet(L"WidgetPlace", 0)
                                          : (SettingGet(L"Widget", 0) ? WP_DESKTOP : WP_DEMAND);
    if (g_wplace < WP_DESKTOP || g_wplace > WP_DEMAND)
        g_wplace = WP_DESKTOP;
    g_viewCompact = SettingGet(L"CompactView", 0) != 0;
    g_diag = SettingGet(L"DiagLog", 0) != 0;
    Diag(L"start%ls: place %ls, compact=%d, click-through=%d, saved place %ls%ld,%ld", g_autostart ? L" (logon)" : L"",
         PlaceName(), g_viewCompact, g_clickThrough, SettingHas(L"WidgetX") ? L"" : L"(none) ",
         (long)SettingGet(L"WidgetX", 0), (long)SettingGet(L"WidgetY", 0));
    DiagMonitors();
    if (WidgetWanted())
        WidgetCreate();
    g_fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL, ForegroundChanged, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    g_hotkey = RegisterHotKey(g_hwnd, HOTKEY_ID, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'R');
    SetTimer(g_hwnd, TIMER_SAMPLE, SAMPLE_MS, NULL);
    g_audioSwitch = SettingGet(L"AutoSwitchHeadphones", 1) != 0;
    AudioSwitchStart(g_hwnd, WM_AUDIOSWITCH, g_audioSwitch);

    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (g_query)
        PdhCloseQuery(g_query);
    if (mutex)
        CloseHandle(mutex);
    return 0;
}
