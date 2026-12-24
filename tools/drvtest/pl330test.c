/*
 * pl330test.c - the audio DMA programs of drivers/dma/pl330dma/insn.c, run
 * on a small PL330 interpreter: whatever length a buffer has, the program
 * is either refused or moves exactly the buffer, period by period, and is
 * inside its own microcode slot. A program that starts in the middle (a
 * stream that goes on after a pause) first moves the rest of the buffer.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include "../../drivers/audio/csaudiork3x/Source/Inc/dmabuffer.h"

#define SLOT    512u
#define GUARD   4096u
#define BUF     0x10000000u
#define REG     0x2a600030u

static UINT8 mc[SLOT + (256u << 10)];
static int started, failures;
static unsigned long checks;

BOOLEAN _start(PPL330DMA_THREAD t) { (void)t; started++; return TRUE; }

#define CHECK(c, ...) do { checks++; if (!(c)) { if (failures++ < 20) { printf("FAIL line %d: ", __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t rd32(const UINT8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* Runs the program once around its endless loop, after the part in front of
 * it when it starts at a start other than 0. 0 when every access is in the
 * slot and in [BUF, BUF + len), in order and with a DMASEV each period;
 * else the line that went wrong. */
static int run(int rec, uint32_t len, uint32_t period, uint32_t start, uint32_t *moved)
{
    uint32_t round = len / period * (period & ~3u), top = SZ_DMAMOV, want = start;
    uint32_t next = (period & ~3u) - start % (period & ~3u);
    uint32_t sar = 0, dar = 0, ccr = 0, pc = 0, lc[2] = { 0, 0 }, since = 0, bytes = 0;
    unsigned long steps = 0;

    for (;;) {
        UINT8 op;
        if (pc + 6 > SLOT + 6 || pc >= SLOT) return __LINE__;
        if (++steps > 4000000) return __LINE__;
        op = mc[pc];
        if (op == CMD_DMAMOV) {
            uint32_t v = rd32(&mc[pc + 2]);
            if (mc[pc + 1] == (rec ? DAR : SAR)) {
                /* the start, then, if that is not the top, the top */
                if (v != BUF + want) return __LINE__;
                if (bytes) {
                    if (!start || bytes != round - start) return __LINE__;
                    bytes = 0;
                }
                want = 0;
            }
            if (mc[pc + 1] == SAR) {
                if (sar) top = pc;     /* the second one: the loop's */
                sar = v;
            } else if (mc[pc + 1] == DAR) dar = v; else ccr = v;
            pc += 6;
        } else if (op == CMD_DMALP || op == (CMD_DMALP | 2)) {
            lc[op >> 1 & 1] = mc[pc + 1];
            pc += 2;
        } else if ((op & 0xEB) == CMD_DMALPEND) {   /* ALWAYS; the low bits set is DMASTP */
            unsigned l = op >> 2 & 1;
            if (!(op & 0x10)) {             /* forever: the end of the round */
                if (mc[pc + 1] > pc || pc - mc[pc + 1] != top) return __LINE__;
                *moved = bytes;
                return 0;
            }
            if (lc[l]) {
                lc[l]--;
                if (mc[pc + 1] > pc) return __LINE__;
                pc -= mc[pc + 1];
            } else {
                pc += 2;
            }
        } else if (op == CMD_DMAFLUSHP || (op & 0xFC) == CMD_DMAWFP) {
            pc += 2;
        } else if (op == (CMD_DMALD | 3) || op == (CMD_DMALDP | 2)) {
            /* memory to the FIFO, or the device: checked with the store */
            uint32_t n = BRST_LEN(ccr) * BRST_SIZE(ccr);
            if (op == (CMD_DMALD | 3)) {
                if (rec || sar < BUF || sar + n > BUF + len) return __LINE__;
                if (ccr & CC_SRCINC) sar += n;
            } else if (!rec || sar != REG || (ccr & CC_SRCINC)) return __LINE__;
            bytes += n;
            since += n;
            pc += op == (CMD_DMALD | 3) ? 1 : 2;
        } else if (op == (CMD_DMAST | 3) || op == (CMD_DMASTP | 2)) {
            uint32_t n = ((ccr >> CC_DSTBRSTLEN_SHFT & 0xF) + 1) * (1u << (ccr >> CC_DSTBRSTSIZE_SHFT & 7));
            if (op == (CMD_DMAST | 3)) {
                if (!rec || dar < BUF || dar + n > BUF + len) return __LINE__;
                if (ccr & CC_DSTINC) dar += n;
            } else if (rec || dar != REG || (ccr & CC_DSTINC)) return __LINE__;
            pc += op == (CMD_DMAST | 3) ? 1 : 2;
        } else if (op == CMD_DMASEV) {
            if (since != next) return __LINE__;
            next = period & ~3u;
            since = 0;
            pc += 2;
        } else {
            return __LINE__;
        }
    }
}

static NTSTATUS submit_from(int rec, uint32_t buf, uint32_t len, uint32_t period, uint32_t start)
{
    PL330DMA_CONTEXT dev = { SLOT };
    PL330DMA_THREAD t;
    NTSTATUS st;
    unsigned i;

    memset(&t, 0, sizeof(t));
    memset(mc, 0xEE, SLOT + GUARD);
    t.Id = 3;
    t.Req[0].MCcpu = mc;
    started = 0;
    st = start ? SubmitAudioDMAFrom(&dev, &t, (BOOLEAN)rec, rec ? REG : buf, rec ? buf : REG, len, period, start) :
                 SubmitAudioDMA(&dev, &t, (BOOLEAN)rec, rec ? REG : buf, rec ? buf : REG, len, period);
    CHECK(started == (st == STATUS_SUCCESS), "len %u period %u: status %08x, started %d", len, period, (unsigned)st, started);
    for (i = SLOT; i < SLOT + GUARD && mc[i] == 0xEE; i++)
        ;
    CHECK(i == SLOT + GUARD, "len %u period %u: wrote past the slot", len, period);
    if (st != STATUS_SUCCESS)
        CHECK(mc[0] == 0xEE, "len %u period %u: refused, and written all the same", len, period);
    return st;
}

static NTSTATUS submit(int rec, uint32_t buf, uint32_t len, uint32_t period)
{
    return submit_from(rec, buf, len, period, 0);
}

/* a stream that goes on at start */
static void resume(uint32_t len, uint32_t period, uint32_t start, int must)
{
    int rec, r;
    uint32_t moved = 0;

    for (rec = 0; rec < 2; rec++) {
        NTSTATUS st = submit_from(rec, BUF, len, period, start);
        if (must)
            CHECK(st == STATUS_SUCCESS, "len %u period %u from %u refused", len, period, start);
        if (st != STATUS_SUCCESS)
            continue;
        r = run(rec, len, period, start, &moved);
        CHECK(r == 0, "rec %d len %u period %u from %u: program wrong at check line %d", rec, len, period, start, r);
        CHECK(r || moved == len / period * (period & ~3u), "rec %d len %u from %u: moved %u", rec, len, start, moved);
    }
}

static void sweep(uint32_t len, uint32_t period, int must)
{
    int rec, r;
    uint32_t moved = 0;

    for (rec = 0; rec < 2; rec++) {
        NTSTATUS st = submit(rec, BUF, len, period);
        if (must)
            CHECK(st == STATUS_SUCCESS, "len %u period %u refused", len, period);
        if (st != STATUS_SUCCESS)
            continue;
        r = run(rec, len, period, 0, &moved);
        CHECK(r == 0, "rec %d len %u period %u: program wrong at check line %d", rec, len, period, r);
        CHECK(r || moved == len / period * (period & ~3u), "rec %d len %u period %u: moved %u", rec, len, period, moved);
    }
}

int main(void)
{
    static const uint32_t aligns[] = { 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 64 };
    uint32_t len, i;

    /* what must be refused */
    CHECK(submit(0, BUF, 0, 0) == STATUS_INVALID_PARAMETER, "empty");
    CHECK(submit(0, BUF, 4, 2) == STATUS_INVALID_PARAMETER, "4 bytes");
    CHECK(submit(1, BUF, 62, 31) == STATUS_INVALID_PARAMETER, "period below a burst");
    CHECK(submit(1, BUF, 32, 64) == STATUS_INVALID_PARAMETER, "period longer than the buffer");
    CHECK(submit(1, 0xFFFFF000u, 0x2000, 0x1000) == STATUS_INVALID_PARAMETER, "wraps at 4 GB");
    CHECK(submit(1, 0xFFFFF000u, 0x1000, 0x800) == STATUS_SUCCESS, "ends at 4 GB");
    CHECK(submit(0, BUF, 64u << 20, 32u << 20) == STATUS_INVALID_PARAMETER, "64 MB");

    /* the driver's use: two periods to a buffer, every size */
    for (len = 1; len <= 5000; len++)
        sweep(len, len / 2, 0);
    for (; len <= 2u << 20; len += 8189)
        sweep(len, len / 2, 0);
    /* many periods */
    for (i = 1; i <= 1200; i += 7)
        sweep(i * 192, 192, 0);

    /* after a pause: every place in a 10 ms buffer, some in larger ones */
    CHECK(submit_from(0, BUF, 7680, 3840, 7680) == STATUS_INVALID_PARAMETER, "from the end");
    CHECK(submit_from(0, BUF, 7680, 3840, 0xFFFFFFFCu) == STATUS_INVALID_PARAMETER, "from past the end");
    CHECK(submit_from(1, BUF, 7680, 3840, 6) == STATUS_INVALID_PARAMETER, "from inside a word");
    for (i = 4; i < 7680; i += 4)
        resume(7680, 3840, i, 1);
    for (len = 64; len <= 512u << 10; len += len < 1024 ? 40 : 40968)
        for (i = 8; i < len / 2 * 2; i += 8 * (1 + len / 160))
            resume(len, len / 2, i, len <= 192000);
    for (i = 4; i < 256 * 192; i += 1028)
        resume(256 * 192, 192, i, 1);

    /* every size AllocateAudioBuffer gives out has to work */
    for (i = 0; i < sizeof(aligns) / sizeof(aligns[0]); i++) {
        CHECK(rk_dma_buffer_size(0, aligns[i]) == 0, "0 bytes");
        for (len = 1; len < 700000; len += len < 1500 ? 1 : 9973) {
            unsigned long n = rk_dma_buffer_size(len, aligns[i]);
            CHECK(n <= len && n <= RK_DMA_BUFFER_MAX && n % aligns[i] == 0, "%u by %u gives %lu", len, aligns[i], n);
            if (n)
                sweep((uint32_t)n, (uint32_t)n / 2, 1);
        }
        CHECK(rk_dma_buffer_size(0xFFFFFFFFul, aligns[i]) != 0, "a huge request gets a smaller buffer");
    }
    CHECK(rk_dma_buffer_size(4096, 0) == 0, "no block size");

    printf("pl330test: %lu checks, %d failed\n", checks, failures);
    return failures != 0;
}
