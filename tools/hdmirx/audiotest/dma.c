/*
 * dma.c - host test of the PL330 programs of drivers/dma/pl330dma: the
 * capture channel's (HDMI IN sound), run by a small PL330 model, and
 * playback's, which has to stay the program it was before the capture
 * interface came in. run.sh builds it with the driver's insn.c.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include <string.h>
#include "driver.h"

int _start(PPL330DMA_THREAD Thread) { Thread->ReqRunning = TRUE; return TRUE; }

/* SubmitAudioDMA(channel 2, 0x12340000 to 0xfddf0024, 3840 bytes, 2 periods)
 * and channel 1, capture, 0xfddf8028 to 0x30000000, 35280 bytes, 2 periods,
 * as main had them on 2026-12-23 (08e9711) */
static const char *golden[2] = {
#include "golden.inc"
};

static void hex(char *out, const UINT8 *b, int n)
{
    int i;
    for (i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", b[i]);
}

static UINT32 le32(const UINT8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (UINT32)p[3] << 24; }

/* Runs the program for Bursts loads; checks each and returns the errors. */
static int run(const UINT8 *mc, int size, UINT32 src, UINT32 ring, UINT32 len, UINT32 peri, long bursts)
{
    UINT32 sar = 0, dar = 0, ccr = 0, want = 0;
    int pc = 0, lc[2] = { 0, 0 }, wfp = 0, held = 0;
    long steps = 0;

    while (bursts > 0) {
        UINT8 op = mc[pc];

        if (pc >= size || ++steps > 100000000) { printf("ran away at %d\n", pc); return 1; }
        if (op == 0xbc) {                                   /* DMAMOV */
            UINT32 v = le32(mc + pc + 2);
            if (mc[pc + 1] == 0) sar = v; else if (mc[pc + 1] == 1) ccr = v; else dar = v;
            pc += 6;
        } else if ((op & 0xfd) == 0x20) {                   /* DMALP */
            lc[(op >> 1) & 1] = mc[pc + 1];
            pc += 2;
        } else if ((op & 0xe8) == 0x28) {                   /* DMALPEND, DMALPFE */
            int l = (op >> 2) & 1;
            if (!(op & 0x10)) pc -= mc[pc + 1];
            else if (lc[l] != 0) { lc[l]--; pc -= mc[pc + 1]; }
            else pc += 2;
        } else if (op == 0x35) {                            /* DMAFLUSHP */
            if (mc[pc + 1] >> 3 != (int)peri) { printf("flush %d\n", mc[pc + 1] >> 3); return 1; }
            pc += 2;
        } else if (op == 0x32) {                            /* DMAWFP, burst */
            if (mc[pc + 1] >> 3 != (int)peri) { printf("wait %d\n", mc[pc + 1] >> 3); return 1; }
            wfp = 1;
            pc += 2;
        } else if (op == 0x27) {                            /* DMALDPB */
            if (!wfp || held || mc[pc + 1] >> 3 != (int)peri || sar != src) { printf("load\n"); return 1; }
            wfp = 0;
            held = 1;
            pc += 2;
        } else if (op == 0x0b) {                            /* DMASTB */
            UINT32 burst = (((ccr >> 18) & 0xf) + 1) << ((ccr >> 15) & 7);
            if (!held || burst != 32 || (ccr & 1) || !(ccr & (1 << 14))) { printf("store, ccr %x\n", ccr); return 1; }
            if (dar != ring + want) { printf("to %x, want %x\n", dar, ring + want); return 1; }
            held = 0;
            dar += burst;
            want = (want + burst) % len;
            bursts--;
            pc += 1;
        } else {
            printf("instruction %02x at %d\n", op, pc);     /* DMASEV (0x34) too */
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    static UINT8 mc[1024];
    static char out[2049];
    PL330DMA_CONTEXT dev = { 0 };
    PL330DMA_THREAD t = { 0 };
    int fails = 0, i;

    t.Device = &dev;
    t.Req[0].MCcpu = mc;
    for (i = 0; i < 2; i++) {
        t.Id = i ? 1 : 2;
        memset(mc, 0, sizeof(mc));
        if (i == 0) SubmitAudioDMA(&dev, &t, FALSE, 0x12340000, 0xfddf0024, 3840, 1920);
        else SubmitAudioDMA(&dev, &t, TRUE, 0xfddf8028, 0x30000000, 35280, 17640);
        hex(out, mc, 128);
        if (argc > 1) { printf("\"%s\",\n", out); continue; }
        if (strcmp(out, golden[i])) { printf("FAIL: program %d changed\n%s\n%s\n", i, out, golden[i]); fails++; }
    }
    if (argc > 1) return 0;
#ifndef OLD
    {
        static const struct { UINT32 len, period; } r[] = { { 131072, 4096 }, { 65536, 8192 }, { 32768, 1024 }, { 96, 32 } };

        for (i = 0; i < 4; i++) {
            int size;

            t.Id = 7;
            t.Peripheral = 21;
            t.Capture = TRUE;
            memset(mc, 0xee, sizeof(mc));
            SubmitCaptureDMA(&t, 0xfddf8028, 0x7ffe0000, r[i].len, r[i].period);
            for (size = sizeof(mc); size > 0 && mc[size - 1] == 0xee; size--) ;
            if (size > MCODE_BUFF_PER_REQ) { printf("FAIL: %d bytes\n", size); fails++; }
            if (run(mc, size, 0xfddf8028, 0x7ffe0000, r[i].len, 21, 3L * r[i].len / 32 + 5)) {
                printf("FAIL: ring %u, period %u\n", r[i].len, r[i].period);
                fails++;
            }
        }
    }
#endif
    printf("PL330 programs: %d failed\n", fails);
    return fails != 0;
}
