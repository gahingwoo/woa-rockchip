/*
 * test.c - rkohci's own code on Linux: what it does to the clocks and the PHY
 * when it starts and wakes, and what becomes of its transfers in a
 * controller reset. The registers of the OHCI, the CRU and the PHY GRF are
 * models; an OHCI access while the 48 MHz clock may be off is an error, since
 * it stalls the SoC.
 *
 *   make -C drivers/usb/rkohci/test run
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include <stdlib.h>

#include "../rkohci.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #c); fails++; } } while (0)

/* ---- hardware ---- */

#define PAGES 4
enum { P_OHCI, P_CRU, P_PMUCRU, P_GRF };
static ULONG mem[PAGES][1024];
static int stalls;              /* OHCI accesses without a clock */
static ULONGLONG now;           /* microseconds */
PUCHAR testDma;

static int clocked(void)
{
    return !(mem[P_CRU][0x08A8 / 4] & 0x8C0Fu) && !(mem[P_GRF][0] & 1u);
}

/* What the firmware leaves after a power on, at boot and before a wake. */
static void powerOn(int clkoutOff)
{
    memset(mem, 0, sizeof(mem));
    mem[P_GRF][0] = clkoutOff ? 1 : 0;
    mem[P_OHCI][OHCI_REVISION / 4] = 0x10;
    mem[P_OHCI][OHCI_FM_INTERVAL / 4] = 0x27782EDF;
    mem[P_OHCI][OHCI_RH_DESCRIPTOR_A / 4] = 0x02001201 & ~0x200u;
}

ULONG READ_REGISTER_ULONG(volatile ULONG *r)
{
    ULONG i = (ULONG)(r - &mem[0][0]);

    if (i / 1024 == P_OHCI) {
        stalls += !clocked();
        if (i == OHCI_FM_NUMBER / 4)
            return (ULONG)(now / 1000) & 0xFFFF;
    }
    return *r;
}

void WRITE_REGISTER_ULONG(volatile ULONG *r, ULONG v)
{
    ULONG i = (ULONG)(r - &mem[0][0]);

    if (i / 1024 != P_OHCI) {
        *r = (*r & ~(v >> 16)) | (v & (v >> 16));       /* write mask in the upper half */
        return;
    }
    stalls += !clocked();
    switch (i * 4) {
    case OHCI_COMMAND_STATUS: *r |= v & ~OHCI_CS_HCR; break;
    case OHCI_INTERRUPT_STATUS: *r &= ~v; break;
    case OHCI_INTERRUPT_ENABLE: *r |= v; break;
    case OHCI_INTERRUPT_DISABLE: mem[P_OHCI][OHCI_INTERRUPT_ENABLE / 4] &= ~v; break;
    case OHCI_RH_STATUS: case OHCI_RH_DESCRIPTOR_A: break;
    default: *r = v; break;
    }
}

PVOID MmMapIoSpaceEx(PHYSICAL_ADDRESS pa, SIZE_T n, ULONG prot)
{
    (void)n; (void)prot;
    switch (pa.QuadPart) {
    case 0xFC840000: return mem[P_OHCI];
    case 0xFD7C0000: return mem[P_CRU];
    case 0xFD7F0000: return mem[P_PMUCRU];
    case 0xFD5D8000: return mem[P_GRF];
    default: CHECK(!"an unknown address is mapped"); return NULL;
    }
}
void MmUnmapIoSpace(PVOID va, SIZE_T n) { (void)va; (void)n; }
NTSTATUS KeDelayExecutionThread(int m, BOOLEAN a, LARGE_INTEGER *t) { (void)m; (void)a; now += (ULONGLONG)(-t->QuadPart) / 10; return 0; }
void KeStallExecutionProcessor(ULONG us) { now += us; }
ULONGLONG KeQueryInterruptTime(void) { return now * 10; }

/* ---- WDF ---- */

typedef struct { int done, marked; NTSTATUS status; WDFQUEUE queue; PURB urb; } REQ;
static int locked;
void WdfSpinLockAcquire(WDFSPINLOCK l) { (void)l; CHECK(!locked); locked = 1; }
void WdfSpinLockRelease(WDFSPINLOCK l) { (void)l; CHECK(locked); locked = 0; }
BOOLEAN WdfTimerStart(WDFTIMER t, LONGLONG d) { (void)t; (void)d; return FALSE; }
BOOLEAN WdfTimerStop(WDFTIMER t, BOOLEAN w) { (void)t; (void)w; return FALSE; }
NTSTATUS WdfCommonBufferCreate(WDFDMAENABLER e, size_t n, WDF_OBJECT_ATTRIBUTES *a, WDFCOMMONBUFFER *b)
{
    static struct obj o;
    (void)e; (void)a;
    if (testDma == NULL && posix_memalign((void **)&testDma, 4096, n)) abort();
    *b = &o;
    return 0;
}
PHYSICAL_ADDRESS WdfCommonBufferGetAlignedLogicalAddress(WDFCOMMONBUFFER b) { PHYSICAL_ADDRESS p; (void)b; p.QuadPart = 0x10000000; return p; }
void WdfRequestGetParameters(WDFREQUEST r, WDF_REQUEST_PARAMETERS *p)
{
    p->Type = WdfRequestTypeDeviceControlInternal;
    p->Parameters.Others.Arg1 = ((REQ *)r->ctx)->urb;
}
void WdfRequestComplete(WDFREQUEST r, NTSTATUS s) { REQ *q = r->ctx; CHECK(!q->done && !q->marked && !locked); q->done = 1; q->status = s; }
NTSTATUS WdfRequestMarkCancelableEx(WDFREQUEST r, EVT_WDF_REQUEST_CANCEL *f) { (void)f; ((REQ *)r->ctx)->marked = 1; return 0; }
NTSTATUS WdfRequestUnmarkCancelable(WDFREQUEST r) { CHECK(((REQ *)r->ctx)->marked); ((REQ *)r->ctx)->marked = 0; return 0; }
WDFQUEUE WdfRequestGetIoQueue(WDFREQUEST r) { return ((REQ *)r->ctx)->queue; }

/* ---- UCX, the root hub and the device callbacks ---- */

static int resets, failed;
static UCX_CONTROLLER_STATE resetState;
void UcxControllerSetFailed(UCXCONTROLLER u) { (void)u; failed++; }
void UcxControllerResetComplete(UCXCONTROLLER u, UCX_CONTROLLER_RESET_COMPLETE_INFO *i) { (void)u; resets++; resetState = i->State; }
NTSTATUS OhciRootHubCreate(POHCI_CONTROLLER Hc) { (void)Hc; return 0; }
VOID OhciRootHubRecheckRhsc(POHCI_CONTROLLER Hc) { (void)Hc; }
BOOLEAN OhciRootHubNewChanges(POHCI_CONTROLLER Hc) { (void)Hc; return FALSE; }
VOID OhciHist(POHCI_CONTROLLER Hc, ULONG c, ULONG a, ULONG p) { (void)Hc; (void)c; (void)a; (void)p; }
VOID OhciEvtResetTimer(WDFTIMER t) { (void)t; }
NTSTATUS OhciEvtUsbDeviceAdd(UCXCONTROLLER u, PUCXUSBDEVICE_INFO i, PUCXUSBDEVICE_INIT n) { (void)u; (void)i; (void)n; return 0; }

#include "../platform.c"
#include "../hc.c"
#include "../transfer.c"
#include "../driver.c"

static OHCI_FDO_CONTEXT fdo;
static OHCI_UCX_CONTEXT uctx;
static struct obj device = { &fdo, NULL }, ucx = { &uctx, NULL }, dpc = { NULL, &device };
static CM_PARTIAL_RESOURCE_DESCRIPTOR res;
static struct obj resList = { &res, NULL };
static POHCI_CONTROLLER Hc = &fdo.Controller;

static NTSTATUS bring(int clkoutOff)
{
    memset(&fdo, 0, sizeof(fdo));
    fdo.Hc = Hc;
    uctx.Hc = Hc;
    Hc->Device = &device;
    Hc->Ucx = &ucx;
    Hc->CompletionDpc = &dpc;
    res.Type = CmResourceTypeMemory;
    res.u.Memory.Start.QuadPart = 0xFC840000;
    res.u.Memory.Length = 0x1000;
    stalls = resets = failed = 0;
    powerOn(clkoutOff);
    if (!NT_SUCCESS(OhciEvtPrepareHardware(&device, &resList, &resList)))
        return STATUS_UNSUCCESSFUL;
    return OhciEvtD0Entry(&device, WdfPowerDeviceD3Final);
}

/* The PHY clock setting is lost with the power, and PrepareHardware does not run again. */
static void TestWake(int clkoutOff)
{
    CHECK(NT_SUCCESS(bring(clkoutOff)) && Hc->Started);
    CHECK(stalls == 0);
    CHECK(NT_SUCCESS(OhciEvtD0Exit(&device, WdfPowerDeviceD3)));
    powerOn(clkoutOff);
    CHECK(NT_SUCCESS(OhciEvtD0Entry(&device, WdfPowerDeviceD3)) && Hc->Started);
    CHECK(stalls == 0);
}

/* A clock the driver cannot put right: Code 10, not a board that stands still. */
static void TestWakeNoClock(void)
{
    CHECK(NT_SUCCESS(bring(0)));
    CHECK(NT_SUCCESS(OhciEvtD0Exit(&device, WdfPowerDeviceD3)));
    powerOn(0);
    mem[P_CRU][0x08A8 / 4] = 1u << 15;
    CHECK(!NT_SUCCESS(OhciEvtD0Entry(&device, WdfPowerDeviceD3)));
    CHECK(stalls == 0);
}

static int mie(void) { return (mem[P_OHCI][OHCI_INTERRUPT_ENABLE / 4] & OHCI_INT_MIE) != 0; }

/* The line must stay low until KMDF has the interrupt connected, and again once it lets go. */
static void TestInterruptGate(void)
{
    CHECK(NT_SUCCESS(bring(0)));
    CHECK(!mie());
    OhciInterruptDpcWork(Hc);
    CHECK(!mie());
    CHECK(NT_SUCCESS(OhciEvtInterruptEnable(NULL, &device)) && mie());
    OhciEvtControllerReset(&ucx);
    CHECK(mie());
    CHECK(NT_SUCCESS(OhciEvtInterruptDisable(NULL, &device)) && !mie());
    OhciInterruptDpcWork(Hc);
    CHECK(!mie());
    CHECK(NT_SUCCESS(OhciEvtD0Exit(&device, WdfPowerDeviceD3)));
    CHECK(NT_SUCCESS(OhciEvtD0Entry(&device, WdfPowerDeviceD3)) && !mie());
}

/* The reset takes the bus down, so every device is back at address 0. */
static void TestReset(void)
{
    static UCHAR buf[8];
    union _URB urb;
    OHCI_QUEUE_CONTEXT qctx;
    struct obj queue = { &qctx, &device }, request;
    REQ r;
    USHORT p;

    CHECK(NT_SUCCESS(bring(0)));
    p = OhciAllocPipe(Hc, USB_ENDPOINT_TYPE_INTERRUPT, TRUE);
    CHECK(p != OHCI_NONE);
    Hc->Pipes[p].In = TRUE;
    Hc->Pipes[p].MaxPacket = 8;
    OhciWriteEdControl(Hc, &Hc->Pipes[p], 1);
    OhciSchedulePipe(Hc, p, 8);
    qctx.Hc = Hc;
    qctx.Pipe = p;
    memset(&urb, 0, sizeof(urb));
    urb.UrbHeader.Function = URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER;
    urb.UrbBulkOrInterruptTransfer.TransferBuffer = buf;
    urb.UrbBulkOrInterruptTransfer.TransferBufferLength = sizeof(buf);
    memset(&r, 0, sizeof(r));
    r.queue = &queue;
    r.urb = &urb;
    request.ctx = &r;
    OhciEvtIoDefault(&queue, &request);
    CHECK(!r.done && Hc->Pipes[p].State == XferActive);
    /* retired by the controller, but not in the HCCA yet */
    RkDevWrite32(OhciEd(Hc, p, OHCI_ED_HEADP), OhciTdPa(Hc, Hc->Pipes[p].DummyTd));

    OhciEvtControllerReset(&ucx);
    OhciEvtCompletionDpc(&dpc);
    CHECK(resets == 1 && failed == 0 && Hc->Started);
    CHECK(resetState == UcxControllerStateLost);
    CHECK(r.done && r.status == STATUS_NO_SUCH_DEVICE);
    CHECK(Hc->Pipes[p].State == XferIdle);
    CHECK(urb.UrbHeader.Status == USBD_STATUS_DEVICE_GONE);
    CHECK(Hc->TdFreeCount == OHCI_TD_COUNT - 1);    /* the pipe's dummy */
}

int main(void)
{
    TestWake(0);
    TestWake(1);
    TestWakeNoClock();
    TestInterruptGate();
    TestReset();
    free(testDma);
    if (fails)
        printf("rkohci host test: %d check(s) failed\n", fails);
    else
        printf("rkohci host test: all checks passed\n");
    return fails != 0;
}
