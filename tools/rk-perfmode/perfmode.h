/*
 * rk-perfmode: one performance mode for the CPU, the GPU and the fan.
 *
 * What a mode sets, how the old values are kept and put back, and what the
 * registry record under HKLM\SOFTWARE\RK3576\PerfMode looks like. The logic
 * (perfmode.c) has no Windows call in it: it reaches the machine through
 * PmOps, so tests/perfmode-test.c runs it on any host.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef RK_PERFMODE_H
#define RK_PERFMODE_H

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

/* The numbers are stored (Mode, LastMode): do not reorder. */
enum { PM_OFF, PM_PERFORMANCE, PM_BALANCED, PM_QUIET, PM_MODES };

enum { PM_CPU, PM_GPU, PM_FAN, PM_PARTS };

/* A part's Status. Stored: do not reorder. */
enum {
    PM_ST_NONE,         /* not set by a mode */
    PM_ST_OK,           /* set as the mode says (GPU and fan: read at the next start) */
    PM_ST_FAILED,       /* not set, or not put back: Error is the Windows error */
    PM_ST_LOST,         /* the fan: after a restart the firmware has another value */
    PM_ST_REFUSED,      /* the GPU: the driver kept its fixed clock: Error is its GpuDvfsOff */
    PM_ST_CONFLICT,     /* the CPU: tools/perf-sched/perf-preset.ps1 has a preset applied */
    PM_ST_COUNT
};

#define PM_MAX_ITEMS    24
#define PM_TARGET_CCH   200

#define PM_KEEP         (-1)    /* this mode leaves the old value */

typedef struct {
    const wchar_t *name;        /* also the value's name in the record */
    const wchar_t *guid;        /* CPU: the power setting */
    int set[PM_MODES - 1];      /* performance, balanced, quiet */
} PmItem;

typedef struct {
    const wchar_t *name;        /* the record's subkey */
    const PmItem *items;
    int n;
    int atStart;                /* read only at the next start: a change needs a restart */
} PmPartInfo;

extern const PmPartInfo PmParts[PM_PARTS];
extern const wchar_t *const PmModeNames[PM_MODES];      /* the command line's words */

typedef struct {
    int has;                    /* 0: there is no such value */
    uint32_t v;
} PmVal;

typedef struct {
    int here;                   /* this machine and driver have it */
    int saved;                  /* old[] and target are valid */
    wchar_t target[PM_TARGET_CCH];  /* CPU: the plan, GPU: the device, fan: the variable's GUID */
    PmVal old[PM_MAX_ITEMS];
    int status;
    uint32_t error;
    int bootKnown;              /* boot[] is what this start of Windows began with */
    PmVal boot[PM_MAX_ITEMS];
} PmPart;

typedef struct {
    int mode;
    int lastMode;               /* the last one that was not PM_OFF */
    int checked;                /* PmCheck has run since Windows started */
    unsigned restart;           /* bit per part: set, but in use only after a restart */
    PmPart part[PM_PARTS];
} PmState;

/* Functions that return uint32_t return 0 or a Windows error. */
typedef struct {
    void *ctx;
    /* the part's target now; 0: this machine or driver does not have it */
    int (*find)(void *ctx, int part, wchar_t *target, size_t cch);
    /* a saved target that does not exist any more (a deleted power plan) */
    int (*gone)(void *ctx, int part, const wchar_t *target);
    uint32_t (*read)(void *ctx, int part, const wchar_t *target, int item, PmVal *v);
    /* v->has 0 deletes the value */
    uint32_t (*write)(void *ctx, int part, const wchar_t *target, int item, const PmVal *v);
    /* after the last write */
    uint32_t (*commit)(void *ctx, int part, const wchar_t *target);
    int (*conflict)(void *ctx, int part);
    /* the GPU driver's reason not to follow the setting it started with, 0: none */
    uint32_t (*refused)(void *ctx, int part, const wchar_t *target);
    /* the whole state, on the disk when it returns 0 */
    uint32_t (*save)(void *ctx, const PmState *s);
} PmOps;

/* Looks at what is here and, the first time after a start, whether the last
 * change arrived. Changes no setting. */
void PmCheck(const PmOps *ops, PmState *s);

/* Sets a mode, or puts everything back (PM_OFF). Runs PmCheck first.
 * Returns the number of parts that could not be set or put back; -1 when the
 * state could not be saved at the end. */
int PmApply(const PmOps *ops, PmState *s, int mode);

/* PM_OFF..PM_QUIET, or -1: exactly one of the words, nothing else. */
int PmParseMode(const wchar_t *word);

/* What an item should be in a mode, from its old value. */
PmVal PmWant(int part, int item, int mode, const PmVal *old);

#endif
