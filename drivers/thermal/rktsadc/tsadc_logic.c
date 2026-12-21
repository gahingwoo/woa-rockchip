/*
 * tsadc_logic.c - see tsadc_logic.h.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "tsadc_logic.h"

long long ts_deadline(long long Now, unsigned int TimeoutMs)
{
    if (TimeoutMs == TS_TIMEOUT_INFINITE)
        return TS_NO_DEADLINE;
    return Now + (long long)TimeoutMs * 10000;
}

int ts_request_done(unsigned int Temperature, unsigned int Low, unsigned int High,
                    long long Deadline, long long Now)
{
    if (Temperature < Low || Temperature > High)
        return 1;
    if (Deadline == TS_NO_DEADLINE)
        return 0;
    return Now >= Deadline;
}

unsigned int ts_poll_interval(int Present, unsigned int Value)
{
    if (!Present)
        return TS_POLL_DEFAULT_MS;
    if (Value < TS_POLL_MIN_MS)
        return TS_POLL_MIN_MS;
    if (Value > TS_POLL_MAX_MS)
        return TS_POLL_MAX_MS;
    return Value;
}

long long ts_next_wait(long long Now, unsigned int PollMs, long long Earliest)
{
    long long wait = (long long)PollMs * 10000;

    if (Earliest != TS_NO_DEADLINE && Earliest - Now < wait)
        wait = Earliest - Now;
    if (wait < TS_MIN_WAIT_100NS)
        wait = TS_MIN_WAIT_100NS;
    return wait;
}

int ts_temperature_plausible(unsigned long long Value)
{
    /* 173.2 K (-100.0 C) .. 473.2 K (200.0 C) */
    return Value >= 1732 && Value <= 4732;
}
