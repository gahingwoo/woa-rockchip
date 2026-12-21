/*
 * tsadc_logic.h - the decisions of rktsadc, free of WDK headers so that
 * test/tsadc_logic_test.c can check them on any host.
 *
 * Times are 100 ns units (KeQuerySystemTime), temperatures tenths of a
 * kelvin, as in IOCTL_THERMAL_READ_TEMPERATURE (Microsoft Learn,
 * "Thermal management in Windows", temperature sensor driver).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef TSADC_LOGIC_H
#define TSADC_LOGIC_H

/* THERMAL_WAIT_READ.Timeout: 0 = read now, 0xFFFFFFFF (-1) = never expires */
#define TS_TIMEOUT_INFINITE   0xFFFFFFFFu
/* A request deadline that never comes */
#define TS_NO_DEADLINE        (-1LL)

/* Poll period of the sensor while a request waits, milliseconds */
#define TS_POLL_DEFAULT_MS    1000u
#define TS_POLL_MIN_MS        100u
#define TS_POLL_MAX_MS        60000u

/* Shortest timer due time, so that a deadline in the past still waits a little */
#define TS_MIN_WAIT_100NS     (10LL * 10000)    /* 10 ms */

/* What the firmware's zones return for a reading they cannot trust
 * (Thermal.asl TBAD, 100.0 C): hot enough to run a fan, below _CRT. The
 * driver reports the same when it cannot read the sensor at all. */
#define TS_TEMP_UNTRUSTED     3732u

/* The deadline of a request that arrives at Now with this Timeout. */
long long ts_deadline(long long Now, unsigned int TimeoutMs);

/* Nonzero when the request is done: the temperature is outside
 * [Low, High] (strictly below Low or strictly above High), or its deadline
 * has passed. */
int ts_request_done(unsigned int Temperature, unsigned int Low, unsigned int High,
                    long long Deadline, long long Now);

/* PollIntervalMs from the registry, or the default when absent (Present 0),
 * clamped to [TS_POLL_MIN_MS, TS_POLL_MAX_MS]. */
unsigned int ts_poll_interval(int Present, unsigned int Value);

/* Relative time to the next sensor read, in 100 ns units (> 0): the poll
 * period, or less when a waiting request expires sooner. Earliest is the
 * earliest deadline still waiting, or TS_NO_DEADLINE. */
long long ts_next_wait(long long Now, unsigned int PollMs, long long Earliest);

/* Nonzero for a value an ACPI method may return as a temperature: a kelvin
 * value in tenths between 0.0 C - 100 K and 200 C, i.e. not 0 and not a
 * register word or an error code. */
int ts_temperature_plausible(unsigned long long Value);

#endif
