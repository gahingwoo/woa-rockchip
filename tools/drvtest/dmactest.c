/*
 * dmactest.c - pl330dma's channels, dmacontroller.c and threads.c as they
 * are, on the registers of a small PL330: who gets a channel, and what
 * happens to one that does not stop when it is told to.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include "driver.h"

static int failures;
static unsigned long checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: ", __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ------------------------------------------------------------ the PL330 */

static uint32_t cs[8], inten, inst0;
static uint32_t cr0, crd;
static int deaf;                /* channels do not react to DMAKILL */
static int64_t now;             /* us */

void stub_wait(ULONG us) { now += us; }
void KeQuerySystemTimePrecise(LARGE_INTEGER *t) { t->QuadPart = now * 10; }

UINT32 read32(PPL330DMA_CONTEXT d, UINT32 reg)
{
    (void)d;
    if (reg >= CS(0) && reg <= CS(7) && (reg & 7) == 0) return cs[(reg - _CS) / 8];
    if (reg == INTEN) return inten;
    if (reg == CR0) return cr0;
    if (reg == CRD) return crd;
    return 0;
}

void write32(PPL330DMA_CONTEXT d, UINT32 reg, UINT32 v)
{
    (void)d;
    if (reg == INTEN) inten = v;
    if (reg == DBGINST0) inst0 = v;
    if (reg == DBGCMD) {
        if (inst0 & 1) {                                /* a channel: DMAKILL */
            if (!deaf) cs[inst0 >> 8 & 7] = DS_ST_STOP;
        } else {
            cs[inst0 >> 24 & 7] = DS_ST_EXEC;           /* the manager: DMAGO */
        }
    }
}

PPL330DMA_CONTEXT GetDeviceContext(WDFDEVICE d) { return d; }

/* ------------------------------------------------------------ tests */

int main(void)
{
    static PL330DMA_CONTEXT dev;
    PPL330DMA_THREAD t, u;

    /* 8 channels, 32 requests, 16 events; the write capability in CRD is 4 */
    cr0 = CR0_PERIPH_REQ_SET | 7 << CR0_NUM_CHANS_SHIFT | 31 << CR0_NUM_PERIPH_SHIFT | 15 << CR0_NUM_EVENTS_SHIFT;
    crd = 3 << 4 | 3;
    ReadDmacConfiguration(&dev);
    CHECK(dev.Config.NumChan == 8, "%u channels", dev.Config.NumChan);
    CHECK(AllocResources(&dev) == STATUS_SUCCESS, "resources");

    t = GetHandle(&dev, 2);
    CHECK(t && t->Id == 2 && GetHandle(&dev, 2) == NULL, "channel 2 once");
    CHECK(_start(t) && cs[2] == DS_ST_EXEC, "start");
    CHECK(!FreeHandle(&dev, t), "given back while it runs");
    CHECK(inten == 1u << 2, "INTEN %x", inten);
    StopThread(&dev, t);
    CHECK(cs[2] == DS_ST_STOP && inten == 0 && FreeHandle(&dev, t), "stop");

    /* one stop that does not work must not cost the channel for good */
    t = GetHandle(&dev, 2);
    CHECK(t && _start(t), "start again");
    deaf = 1;
    StopThread(&dev, t);
    CHECK(!FreeHandle(&dev, t), "free, and still active");
    CHECK(GetHandle(&dev, 2) == NULL, "handed out, and still active");
    u = GetHandle(&dev, 3);
    CHECK(u && u->Id == 3 && FreeHandle(&dev, u), "another channel");
    deaf = 0;
    t = GetHandle(&dev, 2);
    CHECK(t != NULL, "channel 2 is lost");
    CHECK(cs[2] == DS_ST_STOP, "handed out running");
    if (t) {
        CHECK(_start(t) && cs[2] == DS_ST_EXEC, "start after that");
        StopThread(&dev, t);
        CHECK(FreeHandle(&dev, t), "free after that");
    }

    /* D0 exit and removal with a client that never stopped its channel */
    dev.MMIOAddress = &dev;
    t = GetHandle(&dev, 2);
    CHECK(t && _start(t) && inten != 0, "start before the exit");
    CHECK(StopAllThreads(&dev), "exit");
    CHECK(cs[2] == DS_ST_STOP && inten == 0, "state %x INTEN %x after the exit", cs[2], inten);
    CHECK(_start(t) && cs[2] == DS_ST_EXEC, "start after the next entry");
    deaf = 1;
    CHECK(!StopAllThreads(&dev), "says that a deaf channel stopped");
    CHECK(inten == 0, "INTEN %x", inten);
    deaf = 0;

    FreeResources(&dev);
    printf("dmactest: %lu checks, %d failed\n", checks, failures);
    return failures != 0;
}
