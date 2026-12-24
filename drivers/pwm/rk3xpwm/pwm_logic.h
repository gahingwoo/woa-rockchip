/*
 * pwm_logic.h - arithmetic of the Rockchip PWMv4 driver, no OS headers
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef RKPWM_LOGIC_H
#define RKPWM_LOGIC_H

#include <stdint.h>

#define RKPWM_PS_PER_SEC   1000000000000ULL
#define RKPWM_MIN_CYCLES   2U            /* shortest period that still has a duty step */
#define RKPWM_MAX_CYCLES   0xFFFFFFFFU   /* PERIOD is a plain 32 bit register */

/* Period of 'cycles' clock cycles in picoseconds, rounded to nearest. 0 if hz is 0. */
uint64_t RkPwmCyclesToPs(uint32_t hz, uint32_t cycles);

/* Shortest and longest period the clock allows, in picoseconds. */
uint64_t RkPwmMinPeriodPs(uint32_t hz);
uint64_t RkPwmMaxPeriodPs(uint32_t hz);

/*
 * Picoseconds to whole clock cycles, rounded to nearest and clamped to
 * [RKPWM_MIN_CYCLES, RKPWM_MAX_CYCLES].  Returns 0 if hz is 0 or ps is 0.
 */
uint32_t RkPwmPsToCycles(uint32_t hz, uint64_t ps);

/* Duty fraction (x / UINT64_MAX) of a period, in cycles, rounded to nearest. */
uint32_t RkPwmPercentToDuty(uint32_t periodCycles, uint64_t percentage);

/* The reverse: duty cycles of a period as a fraction of UINT64_MAX. */
uint64_t RkPwmDutyToPercent(uint32_t periodCycles, uint32_t dutyCycles);

#endif
