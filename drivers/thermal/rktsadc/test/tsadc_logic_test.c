/*
 * Host test for tsadc_logic.c: gcc -std=c11 -Wall -Wextra -Werror
 *   test/tsadc_logic_test.c tsadc_logic.c && ./a.out
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include "../tsadc_logic.h"

static int fails;

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
    const long long now = 1000000000LL;
    const unsigned int t50 = 3232;   /* 50.0 C */

    /* deadlines */
    CHECK(ts_deadline(now, TS_TIMEOUT_INFINITE) == TS_NO_DEADLINE);
    CHECK(ts_deadline(now, 0) == now);
    CHECK(ts_deadline(now, 1500) == now + 15000000LL);
    CHECK(ts_deadline(now, 0xFFFFFFFEu) == now + 0xFFFFFFFEll * 10000);

    /* thresholds: strictly outside completes, the bounds themselves wait */
    CHECK(!ts_request_done(t50, t50, t50, TS_NO_DEADLINE, now));
    CHECK(ts_request_done(t50, t50 + 1, 4000, TS_NO_DEADLINE, now));
    CHECK(ts_request_done(t50, 0, t50 - 1, TS_NO_DEADLINE, now));
    CHECK(!ts_request_done(t50, 0, 0xFFFFFFFFu, TS_NO_DEADLINE, now));
    /* the ACPI driver's "read now": Timeout 0 */
    CHECK(ts_request_done(t50, 0, 0xFFFFFFFFu, ts_deadline(now, 0), now));
    /* expiry */
    CHECK(!ts_request_done(t50, 0, 0xFFFFFFFFu, now + 1, now));
    CHECK(ts_request_done(t50, 0, 0xFFFFFFFFu, now - 1, now));
    CHECK(ts_request_done(t50, 0, 0xFFFFFFFFu, now, now));

    /* poll interval */
    CHECK(ts_poll_interval(0, 5) == TS_POLL_DEFAULT_MS);
    CHECK(ts_poll_interval(1, 5) == TS_POLL_MIN_MS);
    CHECK(ts_poll_interval(1, 250) == 250);
    CHECK(ts_poll_interval(1, 0xFFFFFFFFu) == TS_POLL_MAX_MS);

    /* next wake-up */
    CHECK(ts_next_wait(now, 1000, TS_NO_DEADLINE) == 10000000LL);
    CHECK(ts_next_wait(now, 1000, now + 2000000LL) == 2000000LL);
    CHECK(ts_next_wait(now, 1000, now + 20000000LL) == 10000000LL);
    CHECK(ts_next_wait(now, 1000, now - 5) == TS_MIN_WAIT_100NS);
    CHECK(ts_next_wait(now, 1000, now + 1) == TS_MIN_WAIT_100NS);

    /* plausibility */
    CHECK(!ts_temperature_plausible(0));
    CHECK(!ts_temperature_plausible(389));       /* a raw TSADC code */
    CHECK(ts_temperature_plausible(TS_TEMP_UNTRUSTED));
    CHECK(ts_temperature_plausible(2732));
    CHECK(!ts_temperature_plausible(0xFFFFFFFFull));

    if (fails) {
        printf("%d failure(s)\n", fails);
        return 1;
    }
    printf("tsadc_logic: all checks passed\n");
    return 0;
}
