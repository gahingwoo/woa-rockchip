/*
 * rk-perfmode: save, set and restore (see perfmode.h).
 *
 * Every mode starts from the old values, so modes do not add up, and the
 * old values are on the disk before the first write. A part that cannot be
 * set is put back on its own; the others stay set.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <string.h>

#include "perfmode.h"

#define K PM_KEEP

/* The presets of tools/perf-sched/perf-preset.ps1 (CI compares the two:
 * tests/compare-presets.ps1). Only for mains power, as there. */
static const PmItem CpuItems[] = {
    { L"PROCTHROTTLEMIN",         L"893dee8e-2bef-41e0-89c6-b55d0929964c", { 100, K,   5 } },
    { L"PROCTHROTTLEMIN1",        L"893dee8e-2bef-41e0-89c6-b55d0929964d", { 100, K,   5 } },
    { L"PROCTHROTTLEMAX",         L"bc5038f7-23e0-4960-96da-33abaf5935ec", { 100, K,   78 } },
    { L"PROCTHROTTLEMAX1",        L"bc5038f7-23e0-4960-96da-33abaf5935ed", { 100, K,   75 } },
    { L"CPMINCORES",              L"0cc5b647-c1df-4637-891a-dec35c318583", { 100, K,   K } },
    { L"CPMINCORES1",             L"0cc5b647-c1df-4637-891a-dec35c318584", { 100, K,   K } },
    { L"HETEROCLASS1INITIALPERF", L"1facfc65-a930-4bc5-9f38-504ec097bbc0", { 100, 100, K } },
    { L"HETEROCLASS0FLOORPERF",   L"fddc842b-8364-4edc-94cf-c17f60de1c80", { 100, K,   K } },
    { L"SCHEDPOLICY",             L"93b8b6dc-0698-4d1c-9ee4-0644e900c85d", { 2,   K,   K } },
    { L"SHORTSCHEDPOLICY",        L"bae08b81-2d5e-4688-ad6a-13243356654b", { 2,   K,   K } },
    { L"SYSCOOLPOL",              L"94d3a615-a899-4ac5-ae2b-e4d8f634367f", { 1,   K,   0 } },
    { L"PERFINCPOL",              L"465e1f50-b610-473a-ab58-00d1077dc418", { K,   2,   K } },
    { L"PERFINCPOL1",             L"465e1f50-b610-473a-ab58-00d1077dc419", { K,   2,   K } },
    { L"PERFINCTHRESHOLD",        L"06cadf0e-64ed-448a-8927-ce7bf90eb35d", { K,   30,  K } },
    { L"PERFINCTHRESHOLD1",       L"06cadf0e-64ed-448a-8927-ce7bf90eb35e", { K,   30,  K } },
    { L"PERFDECTHRESHOLD",        L"12a0ab44-fe28-4fa9-b3bd-4b64f44960a6", { K,   10,  K } },
    { L"PERFDECTHRESHOLD1",       L"12a0ab44-fe28-4fa9-b3bd-4b64f44960a7", { K,   10,  K } },
    { L"PERFINCTIME",             L"984cf492-3bed-4488-a8f9-4286c97bf5aa", { K,   1,   K } },
    { L"PERFINCTIME1",            L"984cf492-3bed-4488-a8f9-4286c97bf5ab", { K,   1,   K } },
};

/* maliwddm, read when the adapter starts (wddm-mali docs/SETTINGS.md) */
static const PmItem GpuItems[] = {
    { L"GpuDvfs",       NULL, { 1, 1, 1 } },
    { L"GpuDvfsPreset", NULL, { 1, 2, 3 } },
};

/* The firmware's Fan Mode (ACPI_FAN_MODE_* in its VarStoreData.h: 0 always
 * on, 1 balanced, 2 performance, 3 quiet, 4 off), read at power-on. */
static const PmItem FanItems[] = {
    { L"AcpiFanControl", NULL, { 2, 1, 3 } },
};

#undef K
#define N(a) (int)(sizeof(a) / sizeof((a)[0]))

const PmPartInfo PmParts[PM_PARTS] = {
    { L"Cpu", CpuItems, N(CpuItems), 0 },
    { L"Gpu", GpuItems, N(GpuItems), 1 },
    { L"Fan", FanItems, N(FanItems), 1 },
};

const wchar_t *const PmModeNames[PM_MODES] = { L"off", L"performance", L"balanced", L"quiet" };

int PmParseMode(const wchar_t *word)
{
    int i;

    for (i = 0; i < PM_MODES; i++)
        if (word && !wcscmp(word, PmModeNames[i]))
            return i;
    return -1;
}

PmVal PmWant(int part, int item, int mode, const PmVal *old)
{
    PmVal v = *old;
    int set;

    /* a power setting this Windows does not have cannot be made */
    if (mode <= PM_OFF || mode >= PM_MODES || (part == PM_CPU && !old->has))
        return v;
    set = PmParts[part].items[item].set[mode - 1];
    if (set != PM_KEEP) {
        v.has = 1;
        v.v = (uint32_t)set;
    }
    return v;
}

static int Same(const PmVal *a, const PmVal *b)
{
    return a->has == b->has && (!a->has || a->v == b->v);
}

static uint32_t ReadAll(const PmOps *ops, int p, const wchar_t *target, PmVal *v)
{
    uint32_t e;
    int i;

    for (i = 0; i < PmParts[p].n; i++) {
        memset(&v[i], 0, sizeof(v[i]));
        if ((e = ops->read(ops->ctx, p, target, i, &v[i])) != 0)
            return e;
    }
    return 0;
}

/* Brings the part to what mode says (PM_OFF: the old values), writes only
 * what differs and reads it back. Goes on after an error; returns the first. */
static uint32_t WritePart(const PmOps *ops, PmPart *t, int p, int mode)
{
    uint32_t first = 0, e;
    int i, wrote = 0;

    for (i = 0; i < PmParts[p].n; i++) {
        PmVal want = PmWant(p, i, mode, &t->old[i]), now = { 0, 0 };

        e = ops->read(ops->ctx, p, t->target, i, &now);
        if (!e && Same(&now, &want))
            continue;
        wrote = 1;
        e = ops->write(ops->ctx, p, t->target, i, &want);
        if (!e)
            e = ops->read(ops->ctx, p, t->target, i, &now);
        if (!e && !Same(&now, &want))
            e = 13;     /* ERROR_INVALID_DATA: it did not read back */
        if (e && !first)
            first = e;
    }
    if (wrote) {
        e = ops->commit(ops->ctx, p, t->target);
        if (e && !first)
            first = e;
    }
    return first;
}

static void SetStatus(PmPart *t, int status, uint32_t error)
{
    t->status = status;
    t->error = error;
}

/* Does the value differ from what this start of Windows began with? */
static int NeedsRestart(const PmOps *ops, const PmPart *t, int p, const wchar_t *target)
{
    PmVal now[PM_MAX_ITEMS];
    int i;

    if (!PmParts[p].atStart || !t->bootKnown || ReadAll(ops, p, target, now))
        return 0;
    for (i = 0; i < PmParts[p].n; i++)
        if (!Same(&now[i], &t->boot[i]))
            return 1;
    return 0;
}

static void Restarts(const PmOps *ops, PmState *s)
{
    wchar_t target[PM_TARGET_CCH];
    int p;

    s->restart = 0;
    for (p = 0; p < PM_PARTS; p++)
        if (ops->find(ops->ctx, p, target, PM_TARGET_CCH) && NeedsRestart(ops, &s->part[p], p, target))
            s->restart |= 1u << p;
}

/* The fan mode is kept by the firmware, and not every firmware keeps what
 * Windows writes: only after a restart is it known. */
static void FanVerdict(const PmOps *ops, PmState *s, PmPart *t, const wchar_t *target)
{
    PmVal now, want;

    if (!t->saved || ops->read(ops->ctx, PM_FAN, target, 0, &now))
        return;
    if (s->mode != PM_OFF) {
        want = PmWant(PM_FAN, 0, s->mode, &t->old[0]);
        SetStatus(t, Same(&now, &want) ? PM_ST_OK : PM_ST_LOST, 0);
        return;
    }
    want = PmWant(PM_FAN, 0, s->lastMode, &t->old[0]);
    if (!Same(&now, &t->old[0]) && Same(&now, &want)) {
        SetStatus(t, PM_ST_LOST, 0);        /* still the mode's: not put back */
        return;
    }
    t->saved = 0;       /* put back, or chosen anew in the firmware's setup */
    SetStatus(t, PM_ST_NONE, 0);
}

void PmCheck(const PmOps *ops, PmState *s)
{
    wchar_t target[PM_TARGET_CCH];
    int p, first = !s->checked;

    for (p = 0; p < PM_PARTS; p++) {
        PmPart *t = &s->part[p];

        t->here = ops->find(ops->ctx, p, target, PM_TARGET_CCH) != 0;
        if (!t->here)
            continue;
        if (first && p == PM_FAN)
            FanVerdict(ops, s, t, target);
        if (first && p == PM_GPU && s->mode != PM_OFF && t->saved &&
            (t->status == PM_ST_OK || t->status == PM_ST_REFUSED)) {
            uint32_t why = ops->refused(ops->ctx, p, target);
            SetStatus(t, why ? PM_ST_REFUSED : PM_ST_OK, why);
        }
        if (PmParts[p].atStart && !t->bootKnown)
            t->bootKnown = !ReadAll(ops, p, target, t->boot);
    }
    s->checked = 1;
    Restarts(ops, s);
}

/* Puts a part's old values back; TRUE when nothing is left to do. */
static int Restore(const PmOps *ops, PmState *s, int p)
{
    PmPart *t = &s->part[p];
    uint32_t e;

    if (!t->saved) {
        SetStatus(t, PM_ST_NONE, 0);
        return 1;
    }
    if (!ops->gone(ops->ctx, p, t->target)) {
        e = WritePart(ops, t, p, PM_OFF);
        if (e) {
            SetStatus(t, PM_ST_FAILED, e);
            return 0;
        }
    }
    SetStatus(t, PM_ST_NONE, 0);
    /* the fan's stay until the next start shows that the firmware kept them */
    if (p != PM_FAN || !NeedsRestart(ops, t, p, t->target))
        t->saved = 0;
    return 1;
}

static int SetPart(const PmOps *ops, PmState *s, int p, int mode)
{
    PmPart *t = &s->part[p];
    wchar_t target[PM_TARGET_CCH];
    uint32_t e;

    if (ops->conflict(ops->ctx, p)) {
        SetStatus(t, PM_ST_CONFLICT, 0);
        return 0;
    }
    t->here = ops->find(ops->ctx, p, target, PM_TARGET_CCH) != 0;
    if (t->saved && (!t->here || wcscmp(target, t->target))) {
        /* another power plan is active now, or the driver went back to one
         * without presets: the old target gets its values first */
        if (!Restore(ops, s, p))
            return 0;
        t->saved = 0;
        if ((e = ops->save(ops->ctx, s)) != 0) {
            SetStatus(t, PM_ST_FAILED, e);
            return 0;
        }
    }
    if (!t->here) {
        SetStatus(t, PM_ST_NONE, 0);
        return 1;
    }
    if (!t->saved) {
        e = ReadAll(ops, p, target, t->old);
        if (!e) {
            wcscpy(t->target, target);
            t->saved = 1;
            e = ops->save(ops->ctx, s);
        }
        if (e) {
            t->saved = 0;
            SetStatus(t, PM_ST_FAILED, e);
            return 0;
        }
    }
    e = WritePart(ops, t, p, mode);
    if (e) {
        if (!WritePart(ops, t, p, PM_OFF))
            t->saved = 0;
        SetStatus(t, PM_ST_FAILED, e);
        return 0;
    }
    SetStatus(t, PM_ST_OK, 0);
    return 1;
}

int PmApply(const PmOps *ops, PmState *s, int mode)
{
    int p, bad = 0;

    PmCheck(ops, s);
    if (mode != PM_OFF) {
        /* on the disk before the first change, so that an interrupted run
         * does not look like "as installed" */
        s->mode = s->lastMode = mode;
        if (ops->save(ops->ctx, s))
            return -1;
    }
    for (p = 0; p < PM_PARTS; p++)
        if (!(mode == PM_OFF ? Restore(ops, s, p) : SetPart(ops, s, p, mode)))
            bad++;
    s->mode = mode;
    Restarts(ops, s);
    return ops->save(ops->ctx, s) ? -1 : bad;
}
