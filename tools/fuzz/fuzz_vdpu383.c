/*
 * fuzz_vdpu383.c - the video decoder's check of a register file: with one
 * buffer allowed, no accepted register file names an address outside it.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "fuzz.h"
#define V383_INLINE static inline
#include "../../drivers/video/vdpu383/vdpu383_ioctl.h"
#include "../../drivers/video/vdpu383/vdpu383_check.h"

#define BUF 0x10000000u
#define LEN 0x00400000u

static unsigned lookup(void *c, unsigned a)
{
    (void)c;
    return a >= BUF && a < BUF + LEN ? V383_ADDR_OK : V383_ADDR_BAD;
}

int LLVMFuzzerTestOneInput(const uint8_t *in, size_t size)
{
    static const unsigned ips[3] = { 383, 381, 981 };
    unsigned words = (V383_NUM_REGS + 31) / 32, regs[V383_NUM_REGS], mask[(V383_NUM_REGS + 31) / 32], bad = 0, r, ip;
    VDPU383_RUN_IN run;

    if (size < 1)
        return 0;
    ip = ips[in[0] % 3];
    memset(regs, 0, sizeof(regs));
    memset(mask, 0, sizeof(mask));
    /* pairs: a register number (2 bytes) and its value (4) */
    for (in++, size--; size >= 6; in += 6, size -= 6) {
        r = (in[0] | (unsigned)in[1] << 8) % V383_NUM_REGS;
        mask[r / 32] |= 1u << (r % 32);
        memcpy(&regs[r], in + 2, 4);
    }
    FUZZ_CHECK(words <= sizeof(mask) / 4);
    if (v38x_check_addrs(ip, regs, mask, lookup, NULL, &bad) == VDPU383_RUN_OK) {
        for (r = 0; r < V383_NUM_REGS; r++) {
            int addr = ip == 383 ? v383_is_addr_reg(r) : ip == 381 ? v381_is_addr_reg(r) : v981_is_addr_reg(r);

            if (!(mask[r / 32] & 1u << (r % 32)))
                continue;
            FUZZ_CHECK(!addr || regs[r] == 0 || lookup(NULL, regs[r]) == V383_ADDR_OK);
            FUZZ_CHECK(ip != 381 || (r < 320 && (r != 10 || regs[r] == 0)));
            FUZZ_CHECK(ip != 981 || v981_reg_writable(r));
            /* the AV1 decoder's 64-bit addresses: the high word 0 */
            FUZZ_CHECK(ip != 981 || !(r >= 60 && r <= 182 && !(r & 1)) || regs[r] == 0);
        }
    } else {
        FUZZ_CHECK(bad < V383_NUM_REGS && (mask[bad / 32] & 1u << (bad % 32)));
    }
    memset(&run, 0xFF, sizeof(run));
    v383_session_sanitize_run(&run);
    FUZZ_CHECK(run.timeout_ms <= V383_SESSION_TIMEOUT_MS && !(run.flags & VDPU383_RUN_NO_ADDR_CHECK));
    return 0;
}

size_t FuzzSeed(unsigned i, uint8_t *o, size_t cap)
{
    static const uint8_t regs[] = { 128, 129, 140, 142, 168, 170, 192, 60, 61 };
    unsigned k;

    (void)cap;
    if (i >= 3)
        return 0;
    o[0] = (uint8_t)i;
    for (k = 0; k < sizeof(regs); k++) {
        uint32_t a = BUF + k * 0x1000;
        o[1 + 6 * k] = regs[k];
        o[2 + 6 * k] = 0;
        memcpy(o + 3 + 6 * k, &a, 4);
    }
    return 1 + 6 * sizeof(regs);
}
