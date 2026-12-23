/*
 * policytest.c - the small decisions drivers make about what a caller, a
 * signal or a descriptor says: vdpu383_policy.h, hdmirx_guard.h and
 * dwc_eqos/rxlength.h.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include "../../drivers/video/vdpu383/vdpu383_policy.h"
#include "../../drivers/video/rk3xhdmirx/hdmirx_guard.h"
#include "../../drivers/net/dwc_eqos/rxlength.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

int main(void)
{
    const unsigned long p1080 = 1920ul << 16 | 1080, p2160 = 3840ul << 16 | 2160;

    CHECK(v383_run_timeout_ms(0) == 1000 && v383_run_timeout_ms(200) == 200);
    CHECK(v383_run_timeout_ms(10001) == 10000 && v383_run_timeout_ms(0xFFFFFFFFu) == 10000);
    CHECK(v383_buffer_usable(1, 1) && v383_buffer_usable(0, 0));
    CHECK(!v383_buffer_usable(1, 0) && !v383_buffer_usable(0, 1));
    CHECK(v383_raw_write_ok(0) && !v383_raw_write_ok(1) && !v383_raw_write_ok(2));
    CHECK(v383_paging_ok(0, 0) && v383_paging_ok(1, 1) && !v383_paging_ok(1, 0));

    /* a core that faults on after the first fault ended the wait: masked */
    CHECK(!v383_mask_faults(1) && !v383_mask_faults(32) && v383_mask_faults(33) && v383_mask_faults(0x80000000u));

    CHECK(hrx_same_picture(p1080, 0x20, p1080, 0x20));
    CHECK(!hrx_same_picture(p2160, 0x20, p1080, 0x20));             /* size */
    CHECK(!hrx_same_picture(p1080, 0x22, p1080, 0x20));             /* RGB to 4:4:4 */
    CHECK(!hrx_same_picture(p1080, 0xA0, p1080, 0x20));             /* interlaced */
    CHECK(hrx_same_picture(p1080, 0x28, p1080, 0x20));              /* only the depth */
    CHECK(hrx_same_picture(p1080, 0x1020, p1080, 0x20));            /* bits that are not the picture */
    CHECK(hrx_format_known(0x23) && !hrx_format_known(4) && !hrx_format_known(7));

    CHECK(!RxPacketLengthOk(0, 1528) && !RxPacketLengthOk(3, 1528) && !RxPacketLengthOk(4, 1528));
    CHECK(RxPacketLengthOk(5, 1528) && RxPacketLengthOk(64, 1528) && RxPacketLengthOk(1532, 1528));
    CHECK(!RxPacketLengthOk(1533, 1528) && !RxPacketLengthOk(0x7FFF, 9024));

    printf("policytest: %d failed\n", failures);
    return failures != 0;
}
