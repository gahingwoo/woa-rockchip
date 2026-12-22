/*
 * The save, set and restore logic of rk-perfmode against a made-up machine:
 *
 *   cc -std=c11 -Wall -Wextra -Werror -I.. -o t perfmode-test.c ../perfmode.c && ./t
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "perfmode.h"

#define PLANS 2

typedef struct {
    int here[PM_PARTS];
    int plan;                               /* the active one */
    int planGone[PLANS];
    PmVal cpu[PLANS][PM_MAX_ITEMS];
    PmVal gpu[PM_MAX_ITEMS];
    PmVal fan, fanFlash;                    /* now, and what the firmware will start with */
    int fanVolatile;                        /* the firmware forgets what Windows writes */
    int conflict;
    uint32_t refused;
    int failPart, failItem;                 /* write error there; -1: none */
    int failRestore;                        /* also when the old value is written */
    int failSave;                           /* the nth save from now fails, 0: none */
    int dropWrite;                          /* writes to failPart are lost, without an error */
    int writes, commits[PM_PARTS], saves;
    int unsavedWrite;                       /* a write before its old values were saved */
    PmState disk;
} Fake;

static int g_bad, g_checks;

#define CHECK(c) do { g_checks++; if (!(c)) { g_bad++; printf("%s:%d: %s\n", __func__, __LINE__, #c); } } while (0)

static PmVal *Slot(Fake *f, int part, const wchar_t *target, int item)
{
    if (part == PM_CPU)
        return &f->cpu[target[4] - L'0'][item];
    return part == PM_GPU ? &f->gpu[item] : &f->fan;
}

static int Find(void *ctx, int part, wchar_t *target, size_t cch)
{
    Fake *f = ctx;

    if (!f->here[part])
        return 0;
    if (part == PM_CPU)
        swprintf(target, cch, L"plan%d", f->plan);
    else
        swprintf(target, cch, L"%ls", PmParts[part].name);
    return 1;
}

static int Gone(void *ctx, int part, const wchar_t *target)
{
    Fake *f = ctx;
    return part == PM_CPU && f->planGone[target[4] - L'0'];
}

static uint32_t Read(void *ctx, int part, const wchar_t *target, int item, PmVal *v)
{
    *v = *Slot(ctx, part, target, item);
    return 0;
}

static uint32_t Write(void *ctx, int part, const wchar_t *target, int item, const PmVal *v)
{
    Fake *f = ctx;
    PmPart *d = &f->disk.part[part];

    f->writes++;
    if (!d->saved || wcscmp(d->target, target))
        f->unsavedWrite = 1;
    if (part == f->failPart && item == f->failItem &&
        (f->failRestore || v->v != d->old[item].v || v->has != d->old[item].has)) {
        if (f->dropWrite)
            return 0;
        return 5;
    }
    *Slot(f, part, target, item) = *v;
    if (part == PM_FAN && !f->fanVolatile)
        f->fanFlash = *v;
    return 0;
}

static uint32_t Commit(void *ctx, int part, const wchar_t *target)
{
    (void)target;
    ((Fake *)ctx)->commits[part]++;
    return 0;
}

static int Conflict(void *ctx, int part) { return part == PM_CPU && ((Fake *)ctx)->conflict; }

static uint32_t Refused(void *ctx, int part, const wchar_t *target)
{
    (void)target;
    return part == PM_GPU ? ((Fake *)ctx)->refused : 0;
}

static uint32_t Save(void *ctx, const PmState *s)
{
    Fake *f = ctx;

    f->saves++;
    if (f->failSave && --f->failSave == 0)
        return 112;
    f->disk = *s;
    return 0;
}

static PmOps Ops(Fake *f)
{
    PmOps o = { f, Find, Gone, Read, Write, Commit, Conflict, Refused, Save };
    return o;
}

/* A board with everything: GpuDvfs not there, one power setting missing. */
static void Board(Fake *f)
{
    int i, p;

    memset(f, 0, sizeof(*f));
    f->failPart = -1;
    for (p = 0; p < PM_PARTS; p++)
        f->here[p] = 1;
    for (p = 0; p < PLANS; p++)
        for (i = 0; i < PmParts[PM_CPU].n; i++) {
            f->cpu[p][i].has = i != 8;
            f->cpu[p][i].v = i == 8 ? 0 : (uint32_t)(40 + i + 20 * p);
        }
    f->gpu[1].has = 1;
    f->gpu[1].v = 0;
    f->fan.has = f->fanFlash.has = 1;       /* 0: always on */
}

/* One run of the program: it starts from what is on the disk. */
static int Run(Fake *f, int mode)
{
    PmOps o = Ops(f);
    PmState s = f->disk;

    return PmApply(&o, &s, mode);
}

static void RunCheck(Fake *f)
{
    PmOps o = Ops(f);
    PmState s = f->disk;

    PmCheck(&o, &s);
    Save(f, &s);
}

/* Windows restarts: the volatile part of the record goes, the fan mode is
 * what the firmware kept. */
static void Restart(Fake *f)
{
    int p;

    f->disk.checked = 0;
    f->disk.restart = 0;
    for (p = 0; p < PM_PARTS; p++) {
        f->disk.part[p].bootKnown = 0;
        memset(f->disk.part[p].boot, 0, sizeof(f->disk.part[p].boot));
    }
    f->fan = f->fanFlash;
    RunCheck(f);
}

static int SameValues(const Fake *a, const Fake *b)
{
    return !memcmp(a->cpu, b->cpu, sizeof(a->cpu)) && !memcmp(a->gpu, b->gpu, sizeof(a->gpu)) &&
           !memcmp(&a->fan, &b->fan, sizeof(a->fan)) && !memcmp(&a->fanFlash, &b->fanFlash, sizeof(a->fanFlash));
}

static int Item(int part, const wchar_t *name)
{
    int i;

    for (i = 0; i < PmParts[part].n; i++)
        if (!wcscmp(PmParts[part].items[i].name, name))
            return i;
    printf("no item %ls\n", name);
    exit(2);
}

static void TestWords(void)
{
    CHECK(PmParseMode(L"off") == PM_OFF);
    CHECK(PmParseMode(L"performance") == PM_PERFORMANCE);
    CHECK(PmParseMode(L"balanced") == PM_BALANCED);
    CHECK(PmParseMode(L"quiet") == PM_QUIET);
    CHECK(PmParseMode(L"") == -1);
    CHECK(PmParseMode(NULL) == -1);
    CHECK(PmParseMode(L"Quiet") == -1);
    CHECK(PmParseMode(L"quiet ") == -1);
    CHECK(PmParseMode(L"quiet & calc") == -1);
    CHECK(PmParseMode(L"3") == -1);
}

static void TestTables(void)
{
    int p, i, j, m;

    for (p = 0; p < PM_PARTS; p++) {
        CHECK(PmParts[p].n <= PM_MAX_ITEMS);
        for (i = 0; i < PmParts[p].n; i++) {
            int used = 0;
            for (m = 0; m < PM_MODES - 1; m++)
                used |= PmParts[p].items[i].set[m] != PM_KEEP;
            CHECK(used);
            CHECK((p == PM_CPU) == (PmParts[p].items[i].guid != NULL));
            for (j = 0; j < i; j++) {
                CHECK(wcscmp(PmParts[p].items[i].name, PmParts[p].items[j].name));
                CHECK(p != PM_CPU || wcscmp(PmParts[p].items[i].guid, PmParts[p].items[j].guid));
            }
        }
    }
    /* the firmware's own numbers for its Fan Mode */
    CHECK(PmParts[PM_FAN].items[0].set[PM_PERFORMANCE - 1] == 2);
    CHECK(PmParts[PM_FAN].items[0].set[PM_BALANCED - 1] == 1);
    CHECK(PmParts[PM_FAN].items[0].set[PM_QUIET - 1] == 3);
}

/* Every way through three modes and back leaves every value as it was. */
static void TestRoundTrips(void)
{
    int a, b, c, boots;

    for (a = 0; a < PM_MODES; a++)
        for (b = 0; b < PM_MODES; b++)
            for (c = 0; c < PM_MODES; c++)
                for (boots = 0; boots < 8; boots++) {
                    Fake f, was;
                    int seq[3], i;

                    seq[0] = a; seq[1] = b; seq[2] = c;
                    Board(&f);
                    was = f;
                    for (i = 0; i < 3; i++) {
                        CHECK(Run(&f, seq[i]) == 0);
                        CHECK(f.disk.mode == seq[i]);
                        if (boots & (1 << i))
                            Restart(&f);
                    }
                    CHECK(Run(&f, PM_OFF) == 0);
                    CHECK(SameValues(&f, &was));
                    CHECK(!f.unsavedWrite);
                    CHECK(!f.disk.part[PM_CPU].saved && !f.disk.part[PM_GPU].saved);
                    Restart(&f);
                    CHECK(SameValues(&f, &was));
                    CHECK(!f.disk.part[PM_FAN].saved);
                    CHECK(f.disk.restart == 0);
                }
}

static void TestValues(void)
{
    Fake f;
    PmVal *c = f.cpu[0];

    Board(&f);
    CHECK(Run(&f, PM_PERFORMANCE) == 0);
    CHECK(c[Item(PM_CPU, L"PROCTHROTTLEMIN")].v == 100);
    CHECK(!c[Item(PM_CPU, L"SCHEDPOLICY")].has);        /* not in this Windows: not made */
    CHECK(c[Item(PM_CPU, L"PERFINCPOL")].v == f.disk.part[PM_CPU].old[Item(PM_CPU, L"PERFINCPOL")].v);
    CHECK(f.gpu[0].has && f.gpu[0].v == 1 && f.gpu[1].v == 1);
    CHECK(f.fan.v == 2);
    /* the next mode starts from the old values, not from performance */
    CHECK(Run(&f, PM_BALANCED) == 0);
    CHECK(c[Item(PM_CPU, L"PROCTHROTTLEMIN")].v == 40);
    CHECK(c[Item(PM_CPU, L"PERFINCPOL")].v == 2);
    CHECK(f.gpu[1].v == 2 && f.fan.v == 1);
    CHECK(Run(&f, PM_QUIET) == 0);
    CHECK(c[Item(PM_CPU, L"PROCTHROTTLEMAX")].v == 78);
    CHECK(f.gpu[1].v == 3 && f.fan.v == 3);
    /* only the active plan */
    CHECK(f.cpu[1][Item(PM_CPU, L"PROCTHROTTLEMAX")].v == 62);
}

static void TestRestartFlag(void)
{
    Fake f;

    Board(&f);
    CHECK(Run(&f, PM_OFF) == 0);
    CHECK(f.writes == 0 && f.disk.restart == 0);
    CHECK(Run(&f, PM_QUIET) == 0);
    CHECK(f.disk.restart == ((1u << PM_GPU) | (1u << PM_FAN)));
    /* back before the restart: nothing waits any more */
    CHECK(Run(&f, PM_OFF) == 0);
    CHECK(f.disk.restart == 0);
    CHECK(!f.disk.part[PM_FAN].saved);
    CHECK(Run(&f, PM_QUIET) == 0);
    Restart(&f);
    CHECK(f.disk.restart == 0 && f.disk.mode == PM_QUIET);
    CHECK(f.disk.part[PM_GPU].status == PM_ST_OK && f.disk.part[PM_FAN].status == PM_ST_OK);
    /* the same mode again writes nothing */
    f.writes = f.commits[PM_CPU] = 0;
    CHECK(Run(&f, PM_QUIET) == 0);
    CHECK(f.writes == 0 && f.commits[PM_CPU] == 0);
    CHECK(Run(&f, PM_OFF) == 0);
    CHECK(f.disk.restart == ((1u << PM_GPU) | (1u << PM_FAN)));
}

/* No fan mode in the firmware, an older maliwddm: only the CPU, no error. */
static void TestMissing(void)
{
    Fake f, was;

    Board(&f);
    f.here[PM_GPU] = f.here[PM_FAN] = 0;
    was = f;
    CHECK(Run(&f, PM_QUIET) == 0);
    CHECK(f.disk.part[PM_CPU].here && !f.disk.part[PM_GPU].here && !f.disk.part[PM_FAN].here);
    CHECK(f.disk.part[PM_GPU].status == PM_ST_NONE && f.disk.restart == 0);
    CHECK(!memcmp(f.gpu, was.gpu, sizeof(f.gpu)) && f.fan.v == 0);
    CHECK(Run(&f, PM_OFF) == 0);
    CHECK(SameValues(&f, &was));

    /* the driver goes back to an older one while a mode is on */
    Board(&f);
    was = f;
    CHECK(Run(&f, PM_QUIET) == 0);
    f.here[PM_GPU] = 0;
    CHECK(Run(&f, PM_BALANCED) == 0);
    CHECK(!memcmp(f.gpu, was.gpu, sizeof(f.gpu)));
    CHECK(!f.disk.part[PM_GPU].saved);
    CHECK(Run(&f, PM_OFF) == 0);
    CHECK(SameValues(&f, &was));
}

static void TestOtherPlan(void)
{
    Fake f, was;

    Board(&f);
    was = f;
    CHECK(Run(&f, PM_PERFORMANCE) == 0);
    f.plan = 1;
    CHECK(Run(&f, PM_QUIET) == 0);
    CHECK(!memcmp(f.cpu[0], was.cpu[0], sizeof(f.cpu[0])));
    CHECK(f.cpu[1][Item(PM_CPU, L"PROCTHROTTLEMAX")].v == 78);
    CHECK(!f.unsavedWrite);
    f.plan = 0;                             /* off reaches the plan that has the mode */
    CHECK(Run(&f, PM_OFF) == 0);
    f.plan = was.plan;
    CHECK(SameValues(&f, &was));

    /* the plan with the mode was deleted */
    Board(&f);
    CHECK(Run(&f, PM_PERFORMANCE) == 0);
    f.plan = 1;
    f.planGone[0] = 1;
    CHECK(Run(&f, PM_OFF) == 0);
    CHECK(!f.disk.part[PM_CPU].saved && !memcmp(f.cpu[1], was.cpu[1], sizeof(f.cpu[1])));
}

/* One part fails: it goes back to its old values, the others are set. */
static void TestFailures(void)
{
    Fake f, was;
    int p, drop;

    for (p = 0; p < PM_PARTS; p++)
        for (drop = 0; drop < 2; drop++) {
            Board(&f);
            was = f;
            f.failPart = p;
            f.failItem = PmParts[p].n > 1 ? 1 : 0;
            f.dropWrite = drop;
            CHECK(Run(&f, PM_PERFORMANCE) == 1);
            CHECK(f.disk.part[p].status == PM_ST_FAILED);
            CHECK(f.disk.part[p].error == (drop ? 13u : 5u));
            CHECK(!f.disk.part[p].saved);
            CHECK(f.disk.part[(p + 1) % PM_PARTS].status == PM_ST_OK);
            if (p == PM_CPU)
                CHECK(!memcmp(f.cpu, was.cpu, sizeof(f.cpu)));
            if (p == PM_GPU)
                CHECK(!memcmp(f.gpu, was.gpu, sizeof(f.gpu)));
            f.failPart = -1;
            CHECK(Run(&f, PM_OFF) == 0);
            CHECK(SameValues(&f, &was));
            CHECK(f.disk.part[p].status == PM_ST_NONE);
        }

    /* putting back fails: the old values are kept for another try */
    Board(&f);
    was = f;
    CHECK(Run(&f, PM_PERFORMANCE) == 0);
    f.failPart = PM_CPU;
    f.failItem = 0;
    f.failRestore = 1;
    CHECK(Run(&f, PM_OFF) == 1);
    CHECK(f.disk.mode == PM_OFF && f.disk.part[PM_CPU].saved && f.disk.part[PM_CPU].status == PM_ST_FAILED);
    f.failPart = -1;
    CHECK(Run(&f, PM_OFF) == 0);
    CHECK(SameValues(&f, &was));
}

/* The record cannot be written: no setting is changed without its old value
 * on the disk. */
static void TestSaveFails(void)
{
    Fake f, was;
    int n;

    Board(&f);
    was = f;
    f.failSave = 1;
    CHECK(Run(&f, PM_QUIET) == -1);
    CHECK(SameValues(&f, &was) && f.writes == 0);
    for (n = 2; n <= 4; n++) {              /* the part's own old values */
        Board(&f);
        f.failSave = n;
        CHECK(Run(&f, PM_QUIET) == 1);
        CHECK(f.disk.part[n - 2].status == PM_ST_FAILED && f.disk.part[n - 2].error == 112);
        CHECK(!f.unsavedWrite);
        CHECK(Run(&f, PM_OFF) == 0);
        CHECK(SameValues(&f, &was));
    }
    /* the last save fails, as when the power goes: off still works */
    Board(&f);
    f.failSave = 5;
    CHECK(Run(&f, PM_QUIET) == -1);
    CHECK(f.disk.mode == PM_QUIET);
    CHECK(Run(&f, PM_OFF) == 0);
    CHECK(SameValues(&f, &was));
}

/* A firmware that forgets what Windows writes (RK3576). */
static void TestFanLost(void)
{
    Fake f, was;

    Board(&f);
    f.fanVolatile = 1;
    was = f;
    CHECK(Run(&f, PM_QUIET) == 0);
    CHECK(f.disk.part[PM_FAN].status == PM_ST_OK && (f.disk.restart & (1u << PM_FAN)));
    Restart(&f);
    CHECK(f.disk.part[PM_FAN].status == PM_ST_LOST && f.disk.restart == 0);
    /* the user picks it in the firmware's setup */
    f.fanFlash.v = 3;
    Restart(&f);
    CHECK(f.disk.part[PM_FAN].status == PM_ST_OK);
    /* off cannot put it back for good: it says so at the next start, and keeps the old value */
    CHECK(Run(&f, PM_OFF) == 0);
    CHECK(f.disk.part[PM_FAN].saved);
    Restart(&f);
    CHECK(f.disk.part[PM_FAN].status == PM_ST_LOST && f.disk.part[PM_FAN].old[0].v == 0);
    f.fanFlash.v = 0;
    Restart(&f);
    CHECK(f.disk.part[PM_FAN].status == PM_ST_NONE && !f.disk.part[PM_FAN].saved);
    CHECK(SameValues(&f, &was));

    /* off, and before it is confirmed the user picks a third one: that is the user's */
    Board(&f);
    CHECK(Run(&f, PM_QUIET) == 0);
    Restart(&f);
    CHECK(Run(&f, PM_OFF) == 0);
    f.fanFlash.v = 4;
    Restart(&f);
    CHECK(!f.disk.part[PM_FAN].saved && f.fan.v == 4);
    CHECK(Run(&f, PM_QUIET) == 0 && Run(&f, PM_OFF) == 0);
    CHECK(f.fan.v == 4);
}

static void TestRefused(void)
{
    Fake f;

    Board(&f);
    CHECK(Run(&f, PM_QUIET) == 0);
    f.refused = 10;
    Restart(&f);
    CHECK(f.disk.part[PM_GPU].status == PM_ST_REFUSED && f.disk.part[PM_GPU].error == 10);
    f.refused = 0;
    Restart(&f);
    CHECK(f.disk.part[PM_GPU].status == PM_ST_OK && f.disk.part[PM_GPU].error == 0);
    /* with no mode, GpuDvfsOff 1 (the setting is off) is as it should be */
    CHECK(Run(&f, PM_OFF) == 0);
    f.refused = 1;
    Restart(&f);
    CHECK(f.disk.part[PM_GPU].status == PM_ST_NONE);
}

static void TestConflict(void)
{
    Fake f, was;

    Board(&f);
    f.conflict = 1;
    was = f;
    CHECK(Run(&f, PM_QUIET) == 1);
    CHECK(f.disk.part[PM_CPU].status == PM_ST_CONFLICT && !memcmp(f.cpu, was.cpu, sizeof(f.cpu)));
    CHECK(f.gpu[1].v == 3);
    f.conflict = 0;
    CHECK(Run(&f, PM_QUIET) == 0 && f.disk.part[PM_CPU].status == PM_ST_OK);
}

int main(void)
{
    TestWords();
    TestTables();
    TestRoundTrips();
    TestValues();
    TestRestartFlag();
    TestMissing();
    TestOtherPlan();
    TestFailures();
    TestSaveFails();
    TestFanLost();
    TestRefused();
    TestConflict();
    printf("%d checks, %d failed\n", g_checks, g_bad);
    return g_bad != 0;
}
