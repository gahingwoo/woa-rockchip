/*
 * nvmetest - runs the rk3xnvme miniport on Linux against a model of an NVMe
 * controller: queues, PRPs, resets, sleep, the dump stack.
 *
 *   nvmetest         exit 0 if every check passes
 *
 * "Physical" addresses are host pointers. Time only passes in
 * StorPortStallExecution and between timer calls, so a test can tell how long
 * a driver routine kept the processor.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include <stdlib.h>

#include "../../drivers/storage/rk3xnvme/rk3xnvme.c"

static int checks, failures;

#define CHECK(cond, ...)                                        \
    do {                                                        \
        checks++;                                               \
        if (!(cond)) {                                          \
            failures++;                                         \
            printf("FAIL %s:%d: ", __func__, __LINE__);         \
            printf(__VA_ARGS__);                                \
            printf("\n");                                       \
        }                                                       \
    } while (0)

/* ---- the controller ---- */

#define DISK_BYTES (16u << 20)
#define NEVER 0xFFFFFFFFFFFFFFFFull

typedef struct {
    PUCHAR sq, cq;
    ULONG depth, sqHead, sqTail, cqHead, cqTail, phase;
} MQ;

static struct {
    /* behaviour */
    ULONG enableUs, disableUs, shutdownUs;  /* time until CSTS follows CC */
    int stuckReady;         /* RDY never goes to 0 */
    int neverReady;         /* RDY never goes to 1 */
    int gone;               /* reads give all ones */
    int hang;               /* I/O commands are taken and not completed */
    int stuckLine;          /* the level interrupt stays on */
    ULONG shift, ns, nn, mdts, vwc, oncs, rtd3e, formats, mqes;
    char serial;
    /* state */
    uint32_t cc, intms, aqa;
    uint64_t asq, acq, rdyAt, unrdyAt, shutAt;
    MQ q[2];
    int fatal;
    ULONG unflushed;        /* writes the drive may still lose with the power */
    ULONG hung, flushes, fuas, trims, sameDoorbell, logs, creates;
    ULONG shutdownDone;
} hw;

static ULONG bar[0x2000 / 4];
static UCHAR *disk;
static uint64_t now;            /* microseconds */
static uint64_t stalled;
static HW_TIMER *timerFn;
static uint64_t timerAt = NEVER;
static int locked;              /* in a routine called with the interrupt lock */
static ULONG regReadOnly;
static ULONG extOffset;         /* misalignment of the uncached extension */
static ULONG extLimit = 1u << 20;
static UCHAR *extRaw;
static RKNVME_DEVEXT *dev;

static int rdy(void)
{
    if (hw.cc & NVME_CC_EN) {
        return !hw.neverReady && now >= hw.rdyAt;
    }
    return hw.stuckReady || now < hw.unrdyAt;
}

static uint64_t le64(const UCHAR *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t le32(const UCHAR *p) { uint32_t v; memcpy(&v, p, 4); return v; }

static void complete(MQ *q, ULONG cid, ULONG status)
{
    UCHAR *e = q->cq + q->cqTail * 16;
    uint32_t dw3 = cid | ((status << 1 | q->phase) << 16);
    memset(e, 0, 12);
    memcpy(e + 12, &dw3, 4);
    if (++q->cqTail == q->depth) {
        q->cqTail = 0;
        q->phase ^= 1;
    }
    CHECK(q->cqTail != q->cqHead, "completion queue overrun");
}

/* Copies n bytes at the PRPs, checking them as a controller would. */
static int prpCopy(const UCHAR *c, UCHAR *flash, ULONG n, int toHost)
{
    uint64_t p1 = le64(c + 24), p2 = le64(c + 32);
    ULONG first = 4096 - (ULONG)(p1 & 4095), take = n < first ? n : first, k = 0;
    ULONG left = n - take, pages = (left + 4095) / 4096;

    if ((p1 & 3) || p1 == 0) {
        return -1;
    }
    if (toHost) memcpy((void *)(uintptr_t)p1, flash, take); else memcpy(flash, (void *)(uintptr_t)p1, take);
    flash += take;
    while (left) {
        uint64_t a = pages == 1 ? p2 : le64((UCHAR *)(uintptr_t)p2 + 8 * k);
        if (pages > 1) {
            /* the list may not cross its page: there would be a chain pointer */
            CHECK(((p2 & 4095) + 8 * (uint64_t)pages) <= 4096, "PRP list crosses a page");
        }
        if ((a & 4095) || a == 0) {
            return -1;
        }
        take = left < 4096 ? left : 4096;
        if (toHost) memcpy((void *)(uintptr_t)a, flash, take); else memcpy(flash, (void *)(uintptr_t)a, take);
        flash += take;
        left -= take;
        k++;
    }
    return 0;
}

static ULONG adminCmd(const UCHAR *c)
{
    UCHAR *b = (UCHAR *)(uintptr_t)le64(c + 24);
    ULONG cdw10 = le32(c + 40), nsid = le32(c + 4), i;

    switch (c[0]) {
    case NVME_ADMIN_IDENTIFY:
        CHECK(((uintptr_t)b & 4095) == 0, "identify buffer not on a page");
        memset(b, 0, 4096);
        if (cdw10 == NVME_CNS_CONTROLLER) {
            memcpy(b + 4, "SERIAL0             ", 20);
            b[10] = (UCHAR)hw.serial;
            memcpy(b + 24, "Model of a drive                        ", 40);
            memcpy(b + 64, "FW 1.0  ", 8);
            b[77] = (UCHAR)hw.mdts;
            memcpy(b + 88, &hw.rtd3e, 4);
            memcpy(b + 516, &hw.nn, 4);
            memcpy(b + 520, &hw.oncs, 2);
            b[525] = (UCHAR)hw.vwc;
        } else if (cdw10 == NVME_CNS_NAMESPACE) {
            uint64_t blocks = DISK_BYTES >> hw.shift;
            if (nsid != hw.ns) {
                return 0;       /* inactive: all zero */
            }
            memcpy(b, &blocks, 8);
            memcpy(b + 8, &blocks, 8);
            i = hw.formats - 1;
            b[25] = (UCHAR)i;
            b[26] = (UCHAR)((i & 15) | ((i >> 4) << 5));
            b[128 + i * 4 + 2] = (UCHAR)hw.shift;
        } else {
            memcpy(b, &hw.ns, 4);
        }
        return 0;
    case NVME_ADMIN_SET_FEATURES:
        return 0;
    case NVME_ADMIN_CREATE_CQ:
        hw.q[1].cq = b;
        hw.q[1].depth = (cdw10 >> 16) + 1;
        hw.q[1].cqHead = hw.q[1].cqTail = 0;
        hw.q[1].phase = 1;
        hw.creates++;
        return 0;
    case NVME_ADMIN_CREATE_SQ:
        hw.q[1].sq = b;
        hw.q[1].sqHead = hw.q[1].sqTail = 0;
        CHECK(hw.q[1].cq != NULL && hw.q[1].depth == (cdw10 >> 16) + 1, "SQ without its CQ");
        return 0;
    default:
        return 1;
    }
}

static ULONG ioCmd(const UCHAR *c)
{
    uint64_t lba = le64(c + 40);
    ULONG nlb = (le32(c + 48) & 0xFFFF) + 1, i;

    CHECK(le32(c + 4) == hw.ns, "namespace %u", le32(c + 4));
    switch (c[0]) {
    case NVME_NVM_FLUSH:
        hw.flushes++;
        hw.unflushed = 0;
        return 0;
    case NVME_NVM_READ:
    case NVME_NVM_WRITE:
        if ((lba + nlb) << hw.shift > DISK_BYTES) {
            return 0x80;
        }
        if (hw.mdts && (nlb << hw.shift) > (4096u << hw.mdts)) {
            return 2;
        }
        if (c[0] == NVME_NVM_WRITE && (le32(c + 48) & (1u << 30))) {
            hw.fuas++;
        } else if (c[0] == NVME_NVM_WRITE) {
            hw.unflushed++;
        }
        return prpCopy(c, disk + (lba << hw.shift), nlb << hw.shift, c[0] == NVME_NVM_READ) ? 0x13 : 0;
    case NVME_NVM_DSM: {
        const UCHAR *r = (const UCHAR *)(uintptr_t)le64(c + 24);
        CHECK(le32(c + 44) == NVME_DSM_AD, "DSM attributes");
        for (i = 0; i <= (le32(c + 40) & 0xFF); i++, r += 16) {
            memset(disk + (le64(r + 8) << hw.shift), 0, (size_t)le32(r + 4) << hw.shift);
            hw.trims++;
        }
        return 0;
    }
    default:
        return 1;
    }
}

static void runQueue(int n)
{
    MQ *q = &hw.q[n];
    while (q->sqHead != q->sqTail) {
        UCHAR c[64];
        ULONG st;
        memcpy(c, q->sq + q->sqHead * 64, 64);
        q->sqHead = (q->sqHead + 1) % q->depth;
        if (n == 1 && hw.hang) {
            hw.hung++;
            continue;
        }
        st = n == 0 ? adminCmd(c) : ioCmd(c);
        complete(q, (ULONG)c[2] | ((ULONG)c[3] << 8), st);
    }
}

ULONG StorPortReadRegisterUlong(PVOID dx, PULONG reg)
{
    ULONG off = (ULONG)((UCHAR *)reg - (UCHAR *)bar);
    (void)dx;
    if (hw.gone) {
        return 0xFFFFFFFFu;
    }
    switch (off) {
    case NVME_REG_CAP_LO:
        return hw.mqes | (1u << 16) | (20u << 24);      /* CAP.TO 10 s */
    case NVME_REG_CAP_HI:
        return 1u << 5;
    case NVME_REG_CC:
        return hw.cc;
    case NVME_REG_CSTS: {
        ULONG v = rdy() ? NVME_CSTS_RDY : 0;
        if (hw.cc & NVME_CC_SHN_MASK) {
            v |= now >= hw.shutAt ? NVME_CSTS_SHST_DONE : (1u << 2);
            hw.shutdownDone = now >= hw.shutAt;
        }
        return v;
    }
    default:
        return 0;
    }
}

VOID StorPortWriteRegisterUlong(PVOID dx, PULONG reg, ULONG v)
{
    ULONG off = (ULONG)((UCHAR *)reg - (UCHAR *)bar);
    (void)dx;
    if (hw.gone) {
        return;
    }
    switch (off) {
    case NVME_REG_INTMS: hw.intms |= v; return;
    case NVME_REG_INTMC: hw.intms &= ~v; return;
    case NVME_REG_AQA: hw.aqa = v; return;
    case NVME_REG_ASQ_LO: hw.asq = (hw.asq & ~0xFFFFFFFFull) | v; return;
    case NVME_REG_ASQ_HI: hw.asq = (hw.asq & 0xFFFFFFFFull) | ((uint64_t)v << 32); return;
    case NVME_REG_ACQ_LO: hw.acq = (hw.acq & ~0xFFFFFFFFull) | v; return;
    case NVME_REG_ACQ_HI: hw.acq = (hw.acq & 0xFFFFFFFFull) | ((uint64_t)v << 32); return;
    case NVME_REG_CC:
        if ((v & NVME_CC_EN) && !(hw.cc & NVME_CC_EN)) {
            CHECK(!rdy(), "enabled before RDY = 0");
            CHECK(!(hw.asq & 4095) && !(hw.acq & 4095), "admin queues not on a page");
            memset(hw.q, 0, sizeof(hw.q));
            hw.q[0].sq = (PUCHAR)(uintptr_t)hw.asq;
            hw.q[0].cq = (PUCHAR)(uintptr_t)hw.acq;
            hw.q[0].depth = (hw.aqa & 0xFFF) + 1;
            hw.q[0].phase = 1;
            hw.rdyAt = now + hw.enableUs;
        }
        if (!(v & NVME_CC_EN) && (hw.cc & NVME_CC_EN)) {
            hw.unrdyAt = now + hw.disableUs;
        }
        if ((v & NVME_CC_SHN_MASK) && !(hw.cc & NVME_CC_SHN_MASK)) {
            hw.shutAt = now + hw.shutdownUs;
        }
        hw.cc = v;
        return;
    case NVME_REG_DBS + 0: hw.q[0].sqTail = v; runQueue(0); return;
    case NVME_REG_DBS + 4: hw.q[0].cqHead = v; return;
    case NVME_REG_DBS + 8:
        CHECK(rdy(), "doorbell while not ready");
        hw.q[1].sqTail = v;
        runQueue(1);
        return;
    case NVME_REG_DBS + 12:
        hw.sameDoorbell += hw.q[1].cqHead == v;
        hw.q[1].cqHead = v;
        return;
    default:
        CHECK(0, "write to register %x", off);
    }
}

static int lineOn(void)
{
    if (hw.gone || (hw.intms & 1)) {
        return 0;
    }
    return hw.stuckLine || ((hw.cc & NVME_CC_EN) &&
           (hw.q[0].cqHead != hw.q[0].cqTail || hw.q[1].cqHead != hw.q[1].cqTail));
}

/* ---- storport ---- */

typedef struct {
    SCSI_REQUEST_BLOCK srb;
    STOR_SCATTER_GATHER_LIST sg;
    UCHAR sense[18];
    int done;
    int doneBeforeDisable;      /* given back while the drive could still use it */
} REQ;

VOID StorPortStallExecution(ULONG us) { now += us; stalled += us; }

VOID StorPortNotification(int type, PVOID dx, ...)
{
    va_list ap;
    (void)dx;
    va_start(ap, dx);
    if (type == RequestComplete) {
        PSCSI_REQUEST_BLOCK s = va_arg(ap, PSCSI_REQUEST_BLOCK);
        REQ *r = (REQ *)s->OriginalRequest;
        CHECK(s->SrbStatus != SRB_STATUS_PENDING, "completed as pending");
        CHECK(!r->done, "completed twice");
        r->done++;
        r->doneBeforeDisable = !hw.gone && rdy();
    } else if (type == RequestTimerCall) {
        timerFn = va_arg(ap, HW_TIMER *);
        timerAt = now + va_arg(ap, ULONG);
    }
    va_end(ap);
}

VOID StorPortLogError(PVOID dx, PSCSI_REQUEST_BLOCK srb, UCHAR p, UCHAR t, UCHAR l, ULONG code, ULONG id)
{
    (void)dx; (void)srb; (void)p; (void)t; (void)l; (void)code; (void)id;
    hw.logs++;
}

PSTOR_SCATTER_GATHER_LIST StorPortGetScatterGatherList(PVOID dx, PSCSI_REQUEST_BLOCK srb)
{
    (void)dx;
    return &((REQ *)srb->OriginalRequest)->sg;
}

STOR_PHYSICAL_ADDRESS StorPortGetPhysicalAddress(PVOID dx, PSCSI_REQUEST_BLOCK srb, PVOID va, ULONG *len)
{
    STOR_PHYSICAL_ADDRESS a;
    (void)dx; (void)srb;
    a.QuadPart = (int64_t)(uintptr_t)va;
    *len = 1u << 20;
    return a;
}

PVOID StorPortGetUncachedExtension(PVOID dx, PPORT_CONFIGURATION_INFORMATION ci, ULONG bytes)
{
    (void)dx; (void)ci;
    if (bytes > extLimit) {
        return NULL;
    }
    free(extRaw);
    /* exactly the size asked for, so that ASan sees one byte too many */
    if (posix_memalign((void **)&extRaw, 4096, extOffset + bytes)) {
        abort();
    }
    memset(extRaw, 0xEE, extOffset + bytes);
    return extRaw + extOffset;
}

PVOID StorPortGetDeviceBase(PVOID dx, int type, ULONG bus, STOR_PHYSICAL_ADDRESS a, ULONG n, BOOLEAN io)
{
    (void)dx; (void)type; (void)bus; (void)a; (void)n; (void)io;
    return bar;
}

PUCHAR StorPortAllocateRegistryBuffer(PVOID dx, PULONG len) { (void)dx; return malloc(*len); }
VOID StorPortFreeRegistryBuffer(PVOID dx, PUCHAR buf) { (void)dx; free(buf); }

BOOLEAN StorPortRegistryRead(PVOID dx, PUCHAR name, ULONG global, ULONG type, PUCHAR buf, PULONG len)
{
    (void)dx; (void)name; (void)global; (void)type;
    memcpy(buf, &regReadOnly, 4);
    *len = 4;
    return TRUE;
}

BOOLEAN StorPortSynchronizeAccess(PVOID dx, STOR_SYNCHRONIZED_ACCESS *fn, PVOID ctx)
{
    /* Half duplex: storport already holds the lock for the timer routine. */
    CHECK(locked, "synchronized access without the lock");
    return fn(dx, ctx);
}

ULONG StorPortInitialize(PVOID drv, PVOID reg, HW_INITIALIZATION_DATA *init, PVOID ctx)
{
    (void)drv; (void)reg; (void)ctx;
    return init->DeviceExtensionSize == sizeof(RKNVME_DEVEXT) ? 0 : 1;
}

/* ---- helpers ---- */

static uint64_t longest;        /* longest stall of a run-time routine */

static void enter(void) { CHECK(!locked, "lock taken twice"); locked = 1; stalled = 0; }
static void leave(void) { locked = 0; if (stalled > longest) longest = stalled; }

static void interrupts(void)
{
    int i;
    for (i = 0; i < 200 && lineOn(); i++) {
        enter();
        (void)RkNvmeInterrupt(dev);
        leave();
    }
    CHECK(i < 200, "interrupt storm");
}

/* Lets us microseconds pass, with interrupts (irq) and the timer. */
static void run(uint64_t us, int irq)
{
    uint64_t end = now + us;
    if (irq) interrupts();
    while (timerAt <= end) {
        now = timerAt > now ? timerAt : now;
        timerAt = NEVER;
        enter();
        timerFn(dev);
        leave();
        if (irq) interrupts();
    }
    now = end;
}

static void start(REQ *r)
{
    enter();
    (void)RkNvmeStartIo(dev, &r->srb);
    leave();
}

static REQ *req(UCHAR function)
{
    REQ *r = calloc(1, sizeof(*r));
    r->srb.Function = function;
    r->srb.OriginalRequest = r;
    r->srb.SenseInfoBuffer = r->sense;
    r->srb.SenseInfoBufferLength = sizeof(r->sense);
    return r;
}

static void be32(UCHAR *p, uint32_t v) { p[0] = (UCHAR)(v >> 24); p[1] = (UCHAR)(v >> 16); p[2] = (UCHAR)(v >> 8); p[3] = (UCHAR)v; }

/* A read or write of n blocks; the pages of the buffer are in random order. */
static REQ *rw(int write, uint64_t lba, ULONG blocks, UCHAR **pages, ULONG offset, int fua)
{
    REQ *r = req(SRB_FUNCTION_EXECUTE_SCSI);
    ULONG left = blocks << hw.shift, e = 0;

    r->srb.Cdb[0] = write ? SCSIOP_WRITE16 : SCSIOP_READ16;
    r->srb.Cdb[1] = fua ? 8 : 0;
    be32(r->srb.Cdb + 2, (uint32_t)(lba >> 32));
    be32(r->srb.Cdb + 6, (uint32_t)lba);
    be32(r->srb.Cdb + 10, blocks);
    r->srb.DataTransferLength = left;
    while (left) {
        ULONG take = 4096 - offset < left ? 4096 - offset : left;
        r->sg.List[e].PhysicalAddress.QuadPart = (int64_t)(uintptr_t)(pages[e] + offset);
        r->sg.List[e].Length = take;
        /* storport joins neighbours */
        offset = 0;
        left -= take;
        e++;
    }
    r->sg.NumberOfElements = e;
    return r;
}

static UCHAR **newPages(int n)
{
    UCHAR **p = malloc((size_t)n * sizeof(*p));
    int i;
    for (i = 0; i < n; i++) {
        if (posix_memalign((void **)&p[i], 4096, 4096)) abort();
    }
    for (i = n - 1; i > 0; i--) {
        int j = rand() % (i + 1);
        UCHAR *t = p[i]; p[i] = p[j]; p[j] = t;
    }
    return p;
}

static void freePages(UCHAR **p, int n) { while (n--) free(p[n]); free(p); }

static void defaults(void)
{
    memset(&hw, 0, sizeof(hw));
    hw.enableUs = 2000;
    hw.disableUs = 1000;
    hw.shutdownUs = 1000;
    hw.shift = 9;
    hw.ns = hw.nn = 1;
    hw.mdts = 5;
    hw.vwc = 1;
    hw.oncs = NVME_ONCS_DSM;
    hw.formats = 1;
    hw.mqes = 1023;
    hw.serial = '1';
    hw.cc = NVME_CC_EN;             /* as the firmware leaves it */
    regReadOnly = 0;
    extOffset = 0;
    extLimit = 1u << 20;
    timerAt = NEVER;
    longest = 0;
    memset(disk, 0, DISK_BYTES);
}

static ULONG find(PORT_CONFIGURATION_INFORMATION *ci, int dump)
{
    static ACCESS_RANGE range[1];
    BOOLEAN again = TRUE;
    ULONG r;

    free(dev);
    dev = calloc(1, sizeof(*dev));
    memset(ci, 0, sizeof(*ci));
    range[0].RangeInMemory = TRUE;
    range[0].RangeLength = 0x4000;
    ci->NumberOfAccessRanges = 1;
    ci->AccessRanges = (ACCESS_RANGE (*)[])range;
    ci->DumpMode = (ULONG)dump;
    r = RkNvmeFindAdapter(dev, NULL, NULL, NULL, ci, &again);
    if (r == SP_RETURN_FOUND && !RkNvmeInitialize(dev)) {
        r = SP_RETURN_ERROR;
    }
    return r;
}

static void up(void)
{
    PORT_CONFIGURATION_INFORMATION ci;
    CHECK(find(&ci, 0) == SP_RETURN_FOUND, "adapter not found");
}

#define ST(r) ((r)->srb.SrbStatus & 0x3Fu)

/* ---- tests ---- */

static void testIo(ULONG shift, ULONG mdts, ULONG mqes, int irq)
{
    UCHAR *shadow = calloc(1, DISK_BYTES);
    PORT_CONFIGURATION_INFORMATION ci;
    REQ *r[32];
    UCHAR **pg[32];
    ULONG off[32], n[32], depth, i, round, k;
    uint64_t lba[32];
    int wr[32];

    defaults();
    hw.shift = shift;
    hw.mdts = mdts;
    hw.mqes = mqes;
    CHECK(find(&ci, 0) == SP_RETURN_FOUND, "not found");
    CHECK(ci.MaximumTransferLength == (mdts && mdts < 5 ? 4096u << mdts : 131072u), "transfer length");
    depth = ci.MaxNumberOfIO;
    CHECK(depth == (mqes < 32 ? mqes : 32), "depth %u", depth);

    for (round = 0; round < 60; round++) {
        for (i = 0; i < depth; i++) {
            ULONG max = ci.MaximumTransferLength >> shift;
            n[i] = 1 + (ULONG)rand() % max;
            if (round % 7 == 0) n[i] = max;
            /* one stripe each, so that requests in flight do not overlap */
            lba[i] = ((uint64_t)i * (DISK_BYTES / 32) >> shift) + (ULONG)rand() % ((DISK_BYTES / 32 >> shift) - max + 1);
            off[i] = ((ULONG)rand() % 1024) * 4;
            wr[i] = rand() % 2;
            pg[i] = newPages(34);
            r[i] = rw(wr[i], lba[i], n[i], pg[i], off[i], 0);
            if (wr[i]) {
                UCHAR *d = shadow + (lba[i] << shift);
                for (k = 0; k < n[i] << shift; k++) {
                    d[k] = (UCHAR)rand();
                    pg[i][(off[i] + k) / 4096][(off[i] + k) % 4096] = d[k];
                }
            }
        }
        for (i = 0; i < depth; i++) start(r[i]);
        run(irq ? 0 : 20000, irq);
        for (i = 0; i < depth; i++) {
            CHECK(r[i]->done && ST(r[i]) == SRB_STATUS_SUCCESS, "round %u request %u: %02x", round, i, r[i]->srb.SrbStatus);
            if (!wr[i]) {
                UCHAR *d = shadow + (lba[i] << shift);
                int bad = 0;
                for (k = 0; k < n[i] << shift; k++) {
                    bad += pg[i][(off[i] + k) / 4096][(off[i] + k) % 4096] != d[k];
                }
                CHECK(!bad, "round %u request %u: %d bytes differ", round, i, bad);
            }
            free(r[i]);
            freePages(pg[i], 34);
        }
    }
    CHECK(memcmp(shadow, disk, DISK_BYTES) == 0, "the disk differs");
    CHECK(longest == 0, "stalled %llu us", (unsigned long long)longest);
    free(shadow);
}

static void testLimits(void)
{
    UCHAR **pg;
    REQ *r;
    defaults();
    up();
    pg = newPages(34);
    r = rw(1, (DISK_BYTES >> 9) - 1, 2, pg, 0, 0);
    start(r);
    CHECK(r->done && ST(r) == SRB_STATUS_ERROR && r->sense[12] == SCSI_ADSENSE_ILLEGAL_BLOCK, "past the end");
    free(r);
    r = rw(1, 0, 8, pg, 0, 0);
    be32(r->srb.Cdb + 10, 0x800008);        /* 8 blocks once the byte count wraps */
    start(r);
    CHECK(r->done && ST(r) == SRB_STATUS_ERROR, "length overflow");
    free(r);
    r = rw(1, 0, 8, pg, 2, 0);
    start(r);
    CHECK(r->done && ST(r) == SRB_STATUS_ERROR, "odd buffer address");
    free(r);
    r = rw(1, 0, 8, pg, 0, 1);
    start(r);
    run(0, 1);
    CHECK(r->done && hw.fuas == 1, "FUA");
    free(r);
    freePages(pg, 34);
}

static void testFlush(void)
{
    REQ *r;
    int v;
    for (v = 0; v < 2; v++) {
        defaults();
        hw.vwc = (ULONG)v;
        up();
        r = req(SRB_FUNCTION_EXECUTE_SCSI);
        r->srb.Cdb[0] = SCSIOP_SYNCHRONIZE_CACHE;
        start(r);
        run(0, 1);
        CHECK(r->done && ST(r) == SRB_STATUS_SUCCESS && hw.flushes == (ULONG)v, "flush, cache %d", v);
        free(r);
        r = req(SRB_FUNCTION_SHUTDOWN);
        start(r);
        run(0, 1);
        CHECK(r->done && ST(r) == SRB_STATUS_SUCCESS && hw.flushes == 2u * (ULONG)v, "shutdown, cache %d", v);
        free(r);
    }
}

static REQ *unmap(UCHAR *list, uint64_t lba, ULONG cnt)
{
    REQ *r = req(SRB_FUNCTION_EXECUTE_SCSI);
    memset(list, 0, 40);
    list[1] = 38;
    list[3] = 32;
    be32(list + 12, (uint32_t)lba);
    be32(list + 16, cnt);
    be32(list + 28, (uint32_t)lba + 100);
    be32(list + 32, 0);                     /* an empty one */
    r->srb.Cdb[0] = SCSIOP_UNMAP;
    r->srb.Cdb[8] = 40;
    r->srb.DataTransferLength = 40;
    r->srb.DataBuffer = list;
    return r;
}

static void testUnmap(void)
{
    UCHAR l1[40], l2[40];
    REQ *a, *b;
    ULONG i;
    defaults();
    memset(disk, 0x55, DISK_BYTES);
    up();
    hw.hang = 1;
    a = unmap(l1, 10, 5);
    b = unmap(l2, 50, 5);
    start(a);
    start(b);
    CHECK(!a->done && b->done && ST(b) == SRB_STATUS_BUSY, "one at a time");
    free(a); free(b);

    defaults();
    memset(disk, 0x55, DISK_BYTES);
    up();
    a = unmap(l1, 10, 5);
    start(a);
    run(0, 1);
    CHECK(a->done && ST(a) == SRB_STATUS_SUCCESS && hw.trims == 1, "unmap");
    for (i = 0; i < 30; i++) {
        CHECK(disk[i * 512] == (i >= 10 && i < 15 ? 0 : 0x55), "block %u", i);
    }
    free(a);
    a = unmap(l1, (DISK_BYTES >> 9) - 2, 5);
    start(a);
    CHECK(a->done && ST(a) == SRB_STATUS_ERROR && hw.trims == 1, "unmap past the end");
    free(a);
}

static void testReadOnly(void)
{
    UCHAR **pg = newPages(34), l[40];
    REQ *r;
    defaults();
    regReadOnly = 1;
    up();
    r = rw(1, 0, 8, pg, 0, 0);
    start(r);
    CHECK(r->done && ST(r) == SRB_STATUS_ERROR && r->sense[2] == SCSI_SENSE_DATA_PROTECT, "write");
    free(r);
    r = unmap(l, 0, 8);
    start(r);
    CHECK(r->done && ST(r) == SRB_STATUS_ERROR && hw.trims == 0, "unmap");
    free(r);
    freePages(pg, 34);
}

/* A drive that swallows its commands; viaBus: HwResetBus, not the LUN reset. */
static void testReset(ULONG enableUs, ULONG disableUs, int irq, int viaBus)
{
    UCHAR **pg = newPages(34), **pg2 = newPages(34);
    REQ *r[8], *late, *lun = req(SRB_FUNCTION_RESET_LOGICAL_UNIT), *w;
    int i;

    defaults();
    up();
    hw.enableUs = enableUs;
    hw.disableUs = disableUs;
    hw.hang = 1;
    longest = 0;
    for (i = 0; i < 8; i++) {
        r[i] = rw(1, (uint64_t)i * 8, 8, pg, 0, 0);
        start(r[i]);
    }
    run(30000000, irq);
    CHECK(!r[0]->done && hw.hung == 8, "not hung");

    if (viaBus) {
        enter();
        CHECK(RkNvmeResetBus(dev, 0), "HwResetBus");
        leave();
    } else {
        start(lun);
        CHECK(!lun->done, "LUN reset answered with commands still in the drive");
    }
    CHECK(!r[0]->done, "given back before the drive let go");
    hw.hang = 0;
    memset(pg2[0], 0x77, 4096);
    late = rw(1, 100, 8, pg2, 0, 0);
    start(late);
    CHECK(!late->done, "not kept for later");
    /* more than nominal: the timer has the period, not the budget */
    run((uint64_t)enableUs + disableUs + 500000, irq);
    for (i = 0; i < 8; i++) {
        CHECK(r[i]->done && ST(r[i]) == SRB_STATUS_BUS_RESET, "request %d: %d %02x", i, r[i]->done, r[i]->srb.SrbStatus);
        CHECK(!r[i]->doneBeforeDisable, "request %d given back while the drive ran", i);
        free(r[i]);
    }
    CHECK(viaBus || (lun->done && ST(lun) == SRB_STATUS_SUCCESS), "LUN reset %02x", lun->srb.SrbStatus);
    CHECK(late->done && ST(late) == SRB_STATUS_SUCCESS && disk[100 * 512] == 0x77, "the request that waited");
    CHECK(longest == 0, "the lock was held for %llu us", (unsigned long long)longest);
    w = rw(0, 100, 8, pg2, 0, 0);
    start(w);
    run(20000, irq);
    CHECK(w->done && ST(w) == SRB_STATUS_SUCCESS, "I/O after the reset");
    free(w); free(late); free(lun);
    freePages(pg, 34); freePages(pg2, 34);
}

static void testResetIdle(void)
{
    REQ *lun = req(SRB_FUNCTION_RESET_LOGICAL_UNIT), *ab = req(SRB_FUNCTION_ABORT_COMMAND);
    ULONG c;
    defaults();
    up();
    c = hw.creates;
    start(lun);
    CHECK(lun->done && ST(lun) == SRB_STATUS_SUCCESS && hw.creates == c, "nothing to reset");
    start(ab);
    CHECK(ab->done && ST(ab) == SRB_STATUS_ABORT_FAILED, "abort");
    free(lun); free(ab);
}

/* The drive does not come back, then a later reset revives it. */
static void testDead(int how)
{
    UCHAR **pg = newPages(34);
    REQ *r = NULL, *held, *lun = req(SRB_FUNCTION_RESET_LOGICAL_UNIT), *x;
    defaults();
    up();
    hw.hang = 1;
    r = rw(0, 0, 8, pg, 0, 0);
    start(r);
    hw.stuckReady = how == 0;
    hw.neverReady = how == 1;
    hw.gone = how == 2;
    longest = 0;
    start(lun);
    held = rw(0, 8, 8, pg, 0, 0);
    start(held);
    run(60000000, 1);
    CHECK(r->done && lun->done && ST(lun) == SRB_STATUS_ERROR, "case %d: reset %02x", how, lun->srb.SrbStatus);
    CHECK(held->done && ST(held) == (how == 2 ? SRB_STATUS_NO_DEVICE : SRB_STATUS_ERROR), "case %d: held %02x", how, held->srb.SrbStatus);
    CHECK(longest == 0, "case %d: stalled %llu us", how, (unsigned long long)longest);
    CHECK(timerAt == NEVER, "case %d: the timer still runs", how);
    x = req(SRB_FUNCTION_FLUSH);
    start(x);
    CHECK(x->done && ST(x) != SRB_STATUS_SUCCESS, "case %d: flush reported done", how);
    free(x);
    x = rw(0, 0, 8, pg, 0, 0);
    start(x);
    CHECK(x->done && ST(x) != SRB_STATUS_BUSY && ST(x) != SRB_STATUS_SUCCESS, "case %d: %02x", how, x->srb.SrbStatus);
    free(x);
    if (how != 2) {
        hw.stuckReady = hw.neverReady = hw.hang = 0;
        enter();
        CHECK(RkNvmeResetBus(dev, 0), "HwResetBus");
        leave();
        run(1000000, 1);
        x = rw(0, 0, 8, pg, 0, 0);
        start(x);
        run(0, 1);
        CHECK(x->done && ST(x) == SRB_STATUS_SUCCESS, "case %d: not revived, %02x", how, x->srb.SrbStatus);
        free(x);
    }
    free(r); free(held); free(lun);
    freePages(pg, 34);
}

static SCSI_ADAPTER_CONTROL_STATUS control(SCSI_ADAPTER_CONTROL_TYPE t)
{
    SCSI_ADAPTER_CONTROL_STATUS s;
    enter();
    s = RkNvmeAdapterControl(dev, t, NULL);
    leave();
    return s;
}

static void testSleep(void)
{
    UCHAR **pg = newPages(34);
    REQ *r;

    /* RTD3E 8 s, needs 7: must be waited for */
    defaults();
    hw.rtd3e = 8000000;
    hw.shutdownUs = 7000000;
    up();
    CHECK(control(ScsiStopAdapter) == ScsiAdapterControlSuccess, "stop");
    CHECK(hw.shutdownDone, "the drive was not given its time");

    /* a drive with no RTD3E that never answers: 5 s, not for ever */
    defaults();
    hw.shutdownUs = 0xFFFFFFF0u;
    up();
    longest = 0;
    control(ScsiStopAdapter);
    CHECK(longest >= 5000000 && longest < 6000000, "%llu us", (unsigned long long)longest);
    r = req(SRB_FUNCTION_FLUSH);
    start(r);
    CHECK(r->done && ST(r) != SRB_STATUS_SUCCESS, "flush after a shutdown that failed");
    free(r);

    /* the poll timer is lost in the sleep, then every interrupt too */
    defaults();
    up();
    r = rw(0, 0, 8, pg, 0, 0);
    start(r);
    run(0, 1);
    free(r);
    control(ScsiStopAdapter);
    r = rw(0, 0, 8, pg, 0, 0);
    start(r);
    CHECK(r->done && ST(r) == SRB_STATUS_NO_DEVICE, "asleep: %02x", r->srb.SrbStatus);
    free(r);
    timerAt = NEVER;
    CHECK(control(ScsiRestartAdapter) == ScsiAdapterControlSuccess, "restart");
    r = rw(0, 0, 8, pg, 0, 0);
    start(r);
    run(30000, 0);
    CHECK(r->done && ST(r) == SRB_STATUS_SUCCESS, "no poll after the sleep");
    free(r);

    /* another drive in the slot */
    control(ScsiStopAdapter);
    hw.serial = '2';
    CHECK(control(ScsiRestartAdapter) == ScsiAdapterControlUnsuccessful, "another drive accepted");
    r = rw(1, 0, 8, pg, 0, 0);
    start(r);
    CHECK(r->done && ST(r) == SRB_STATUS_NO_DEVICE, "a write for the old drive: %02x", r->srb.SrbStatus);
    free(r);

    /* asleep in the middle of a reset */
    defaults();
    up();
    hw.hang = 1;
    r = rw(1, 0, 8, pg, 0, 0);
    start(r);
    enter();
    RkNvmeResetBus(dev, 0);
    leave();
    hw.shutdownDone = 0;
    control(ScsiStopAdapter);
    CHECK(r->done, "left behind by the stop");
    CHECK(!r->doneBeforeDisable, "given back by the stop while the drive ran");
    CHECK(hw.shutdownDone, "stopped in a reset: the drive was not shut down");
    CHECK(timerAt == NEVER || (run(20000, 0), timerAt == NEVER), "the timer runs on after the stop");
    run(100000, 0);
    hw.hang = 0;
    CHECK(control(ScsiRestartAdapter) == ScsiAdapterControlSuccess, "restart");
    free(r);

    /* a command still in the drive when Windows stops it */
    defaults();
    up();
    hw.hang = 1;
    r = rw(1, 0, 8, pg, 0, 0);
    start(r);
    control(ScsiStopAdapter);
    CHECK(r->done && !r->doneBeforeDisable, "a stop with a command in the drive");
    free(r);
    freePages(pg, 34);
}

/* The dump and hibernation stack: no timer, no interrupt, odd memory. */
static void testDump(void)
{
    PORT_CONFIGURATION_INFORMATION ci;
    UCHAR **pg = newPages(34);
    REQ *r;
    int i;

    defaults();
    extOffset = 1288;
    extLimit = 0x10000 - 4096;
    CHECK(find(&ci, 1) == SP_RETURN_FOUND, "no dump driver");
    memset(pg[0], 0x3C, 4096);
    r = rw(1, 16, 8, pg, 0, 0);
    r->srb.DataBuffer = pg[0];
    cleaned = 0;
    start(r);
    CHECK(cleaned == 4096 / 64, "dump data left in the cache: %u lines cleaned", cleaned);
    for (i = 0; i < 1000; i++) {
        (void)RkNvmeInterrupt(dev);
    }
    CHECK(r->done && ST(r) == SRB_STATUS_SUCCESS && disk[16 * 512] == 0x3C, "dump write");
    CHECK(hw.sameDoorbell == 0 && hw.logs == 0 && !hw.intms, "polling writes registers: %u", hw.sameDoorbell);
    CHECK(timerAt == NEVER, "timer in the dump stack");
    free(r);

    /* DataBuffer not mapped: by the physical address */
    r = rw(1, 16, 8, pg, 0, 0);
    r->srb.DataBuffer = (PVOID)(uintptr_t)16;
    cleaned = 0;
    start(r);
    (void)RkNvmeInterrupt(dev);
    CHECK(r->done && cleaned == 2 * 4096 / 64, "unmapped dump data: %u lines", cleaned);   /* before and after */
    free(r);

    hw.hang = 1;
    r = rw(1, 16, 8, pg, 0, 0);
    start(r);
    hw.hang = 0;
    CHECK(RkNvmeResetBus(dev, 0) && r->done, "reset in the dump stack");
    free(r);
    r = rw(1, 24, 8, pg, 0, 0);
    start(r);
    (void)RkNvmeInterrupt(dev);
    CHECK(r->done && ST(r) == SRB_STATUS_SUCCESS, "dump write after a reset");
    free(r);
    freePages(pg, 34);
}

static void testNamespaces(void)
{
    PORT_CONFIGURATION_INFORMATION ci;
    UCHAR **pg = newPages(34);
    REQ *r;

    defaults();
    hw.ns = 7;
    hw.nn = 16;
    CHECK(find(&ci, 0) == SP_RETURN_FOUND && dev->Nsid == 7, "namespace 7");
    r = rw(1, 0, 8, pg, 0, 0);
    start(r);
    run(0, 1);
    CHECK(r->done && ST(r) == SRB_STATUS_SUCCESS, "I/O");
    free(r);

    /* format 17 of 18: the index does not fit FLBAS [3:0] */
    defaults();
    hw.formats = 18;
    hw.shift = 12;
    CHECK(find(&ci, 0) == SP_RETURN_FOUND && dev->BlockShift == 12, "18 formats");

    defaults();
    hw.shift = 14;
    CHECK(find(&ci, 0) != SP_RETURN_FOUND, "16 KiB blocks");

    defaults();
    hw.neverReady = 1;
    CHECK(find(&ci, 0) != SP_RETURN_FOUND, "a drive that does not start");
    freePages(pg, 34);
}

/* A level interrupt that never goes away must not take the processor. */
static void testStuckLine(void)
{
    UCHAR **pg = newPages(34);
    REQ *r;
    defaults();
    up();
    hw.stuckLine = 1;
    interrupts();
    CHECK(hw.intms == 1 && timerAt != NEVER, "not masked");
    r = rw(0, 0, 8, pg, 0, 0);
    start(r);
    run(100000, 1);
    CHECK(r->done && ST(r) == SRB_STATUS_SUCCESS, "I/O with a stuck line");
    CHECK(hw.logs == 2, "%u log entries", hw.logs);
    free(r);
    freePages(pg, 34);
}

/*
 * Stopped for hibernation, a restart or a power off with the level interrupt
 * still on: the routine leaves the controller alone by then, so the line has
 * to be masked before, or the processor never leaves it.
 */
static void testStopStuckLine(void)
{
    UCHAR **pg = newPages(34);
    REQ *r;
    int msi;

    for (msi = 0; msi < 2; msi++) {
        defaults();
        up();
        r = rw(0, 0, 8, pg, 0, 0);
        start(r);
        if (msi) {
            enter();
            (void)RkNvmeMsiInterrupt(dev, 0);
            leave();
        } else {
            run(0, 1);
        }
        CHECK(r->done, "I/O before the stop");
        free(r);
        hw.stuckLine = !msi;
        CHECK(control(ScsiStopAdapter) == ScsiAdapterControlSuccess, "stop");
        CHECK(hw.shutdownDone, "not shut down");
        CHECK(hw.intms == (msi ? 0u : 1u), "INTMS %u after the stop, msi %d", hw.intms, msi);
        interrupts();
        hw.stuckLine = 0;
        CHECK(control(ScsiRestartAdapter) == ScsiAdapterControlSuccess, "restart");
        CHECK(hw.intms == 0, "still masked after the restart");
        r = rw(0, 0, 8, pg, 0, 0);
        start(r);
        if (!msi) {
            run(0, 1);
            CHECK(r->done && ST(r) == SRB_STATUS_SUCCESS, "no interrupt after the restart");
        } else {
            run(20000, 0);
        }
        free(r);
    }
    freePages(pg, 34);
}

/*
 * Hibernation as Windows 11 22621 does it (storport.sys, crashdmp.sys,
 * dumpstorport.sys): the adapter is stopped, a second copy of the driver
 * brings the controller up again, writes the file and ends with SYNCHRONIZE
 * CACHE; then the power goes, or the hibernation is given up and it stays.
 * Either way the first copy gets ScsiRestartAdapter with its old memory.
 */
static void testHibernate(int powerLost)
{
    PORT_CONFIGURATION_INFORMATION ci;
    RKNVME_DEVEXT *first;
    UCHAR **pg = newPages(34), *firstRaw;
    REQ *r;
    int i;

    defaults();
    up();
    memset(pg[0], 0x11, 4096);
    r = rw(1, 0, 8, pg, 0, 0);
    start(r);
    run(0, 1);
    CHECK(r->done && hw.unflushed == 1, "the write before");
    free(r);
    control(ScsiStopAdapter);
    CHECK(hw.shutdownDone, "stopped without a shutdown: the cache may be lost");
    timerAt = NEVER;                    /* the first copy's poll sleeps with it */

    first = dev;
    firstRaw = extRaw;
    dev = NULL;
    extRaw = NULL;
    extOffset = 1288;
    CHECK(find(&ci, 2) == SP_RETURN_FOUND, "no dump driver");
    hw.unflushed = 0;
    for (i = 0; i < 100; i++) {
        memset(pg[0], 0x40 + i, 4096);
        r = rw(1, 1000 + (uint64_t)i * 8, 8, pg, 0, 0);
        r->srb.DataBuffer = pg[0];
        start(r);
        (void)RkNvmeInterrupt(dev);
        CHECK(r->done && ST(r) == SRB_STATUS_SUCCESS, "hibernation write %d", i);
        free(r);
    }
    r = req(SRB_FUNCTION_EXECUTE_SCSI);
    r->srb.Cdb[0] = SCSIOP_SYNCHRONIZE_CACHE;
    start(r);
    (void)RkNvmeInterrupt(dev);
    CHECK(r->done && ST(r) == SRB_STATUS_SUCCESS && hw.unflushed == 0, "%u writes left in the cache", hw.unflushed);
    free(r);
    CHECK(timerAt == NEVER, "a timer from the dump copy");

    free(dev);
    free(extRaw);
    dev = first;
    extRaw = firstRaw;
    if (powerLost) {
        hw.cc = hw.intms = 0;           /* and the firmware read the file back */
        memset(hw.q, 0, sizeof(hw.q));
        hw.asq = hw.acq = 0;
    }
    CHECK(control(ScsiRestartAdapter) == ScsiAdapterControlSuccess, "restart, power lost %d", powerLost);
    for (i = 0; i < 100; i++) {
        r = rw(0, 1000 + (uint64_t)i * 8, 8, pg, 0, 0);
        start(r);
        run(0, 1);
        CHECK(r->done && pg[0][0] == 0x40 + i && pg[0][4095] == 0x40 + i, "read %d after the wake", i);
        free(r);
    }
    CHECK(disk[0] == 0x11, "the data from before");
    freePages(pg, 34);
}

int main(void)
{
    if (posix_memalign((void **)&disk, 4096, DISK_BYTES)) {
        return 1;
    }
    srand(1);
    CHECK(DriverEntry(NULL, NULL) == 0, "DriverEntry");
    testIo(9, 5, 1023, 1);
    testIo(12, 5, 1023, 1);
    testIo(9, 0, 1023, 0);
    testIo(9, 1, 1023, 1);
    testIo(9, 7, 15, 1);
    testLimits();
    testFlush();
    testUnmap();
    testReadOnly();
    testReset(2000, 1000, 1, 0);
    testReset(2000, 1000, 0, 0);
    testReset(8000000, 3000000, 1, 0);
    testReset(8000000, 3000000, 0, 1);
    testResetIdle();
    testDead(0);
    testDead(1);
    testDead(2);
    testSleep();
    testDump();
    testNamespaces();
    testStuckLine();
    testStopStuckLine();
    testHibernate(0);
    testHibernate(1);
    free(dev);
    free(extRaw);
    free(disk);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
