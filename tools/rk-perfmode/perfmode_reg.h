/*
 * The record of rk-perfmode.exe, HKLM\SOFTWARE\RK3576\PerfMode: written only
 * by that program, read by rk-monitor.
 *
 *   Mode, LastMode                 PM_OFF..PM_QUIET (perfmode.h)
 *   Cpu, Gpu, Fan\Here             1: this board and driver have it
 *                 Status, Error    PM_ST_*
 *                 Saved, Target    1: Old holds the values from before
 *                 Old\<name>       those values; one that is not there did not
 *                                  exist
 *   Boot (volatile)                the values Windows started with, Restart: a
 *                                  bit per part that waits for a restart
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef RK_PERFMODE_REG_H
#define RK_PERFMODE_REG_H

#define PM_REG_KEY      L"SOFTWARE\\RK3576\\PerfMode"
#define PM_REG_MODE     L"Mode"
#define PM_REG_LASTMODE L"LastMode"
#define PM_REG_HERE     L"Here"
#define PM_REG_STATUS   L"Status"
#define PM_REG_ERROR    L"Error"
#define PM_REG_SAVED    L"Saved"
#define PM_REG_TARGET   L"Target"
#define PM_REG_OLD      L"Old"
#define PM_REG_BOOT     L"Boot"
#define PM_REG_RESTART  L"Restart"

#endif
