/*
 * rk-monitor: the performance mode choice. See perfui.c.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef RKMON_PERFUI_H
#define RKMON_PERFUI_H

#include <windows.h>

#include "../rk-perfmode/perfmode.h"

typedef enum { PERF_NOTE_PLAIN, PERF_NOTE_RESTART, PERF_NOTE_WARN } PerfNoteKind;

typedef struct {
    PerfNoteKind kind;
    wchar_t text[112];
} PerfNote;

#define PERF_NOTES 6

/* rockchip: the processor's name is a Rockchip SoC's. */
void PerfUiInit(BOOL rockchip);

/* Whether to offer it: such a board, with rk-perfmode.exe next to this exe. */
BOOL PerfUiShown(void);

/* Reads what rk-perfmode.exe recorded. */
void PerfUiRefresh(void);

int PerfUiMode(void);                       /* PM_OFF..PM_QUIET */
BOOL PerfUiBusy(void);
const wchar_t *PerfUiTitle(void);
const wchar_t *PerfUiName(int mode);
const wchar_t *PerfUiAppliesLabel(void);
BOOL PerfUiApplies(wchar_t *out, size_t cap);   /* "CPU, GPU, fan"; FALSE: not known yet */
int PerfUiNotes(PerfNote *out, int max);

/* Starts rk-perfmode.exe, which Windows asks the user about, and returns at
 * once. msg is posted to hwnd when it is over; the window procedure then
 * calls PerfUiDone. */
void PerfUiChoose(HWND hwnd, UINT msg, int mode);
void PerfUiDone(WPARAM wp, LPARAM lp);

/* A made-up state, for --shot. */
void PerfUiDemo(int mode, BOOL chinese, unsigned restart, BOOL fanLost);

#endif
