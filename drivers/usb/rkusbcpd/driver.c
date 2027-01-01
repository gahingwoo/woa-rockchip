/*
 * driver.c - rkusbcpd: the TaishanPi 4M USB-C port under Windows, and the
 * 5 V switch of the RK3576 boards' USB-C port.
 *
 * A KMDF function driver for ACPI\RKCP0302 (\_SB.I2C1.PDC0: the FUSB302 at
 * 0x22, its INT_N, the VBUS switch and the two SBU bias pins). One worker
 * thread runs the port (fusb302.c): it watches CC, powers a sink, makes
 * the PD contract and enters DisplayPort Alt Mode, follows Attentions and
 * notices a detach. When the lane mapping must change it sets the USBDP
 * PHY0 up again (udphy.c), and it tells a display driver (maliwddm) about
 * all of it through \Callback\RkUsbcPort0 (rk_usbc_port.h).
 *
 * A PD session the firmware left running at ExitBootServices (the alt mode
 * entered at boot) is adopted with Soft_Reset, so the picture maliwddm
 * already shows stays. docs/dev/usbc-pd.md has the design.
 *
 * ACPI\RKCP7302 is the same chip on an RK3576 board (TaishanPi 3M, CM5-IO).
 * With the three GpioIo (VBUS, SBU1, SBU2) in _CRS and PD_VO1 powered by the
 * firmware the port runs as above, with two DP lanes and the PHY code of
 * udphy76.c. With the VBUS GpioIo alone, or PD_VO1 off, it is HostOnly: the
 * worker gives a sink its 5 V and takes them away when it leaves; no PD, no
 * alt mode, no PHY register written, no callback object.
 *
 * Trace: REG_DWORD values Pd_* under the device's Device Parameters.
 * Settings there: Usb3 (1), VbusMilliAmps (1500; RK3576 900), Vconn (1),
 * UseIrq (1), Remap (RK3576: 1), HostOnly (0; RK3576: 1 for the 5 V only),
 * Disable (0), PhyWithoutAck (0), NoPhy (0), PollMs (0), I2cHammer (0).
 *
 * How far a start got, flushed to disk at each stage so that it survives a
 * bugcheck: Services\rkusbcpd\Parameters Stage (the last stage reached),
 * Status (its NTSTATUS), Loads (DriverEntry count) and Prepares
 * (PrepareHardware count). Stages:
 *    1 DriverEntry                  10 DeviceAdd
 *   20 PrepareHardware entered      21 disabled, nothing touched
 *   22 resources parsed             23 I2C opened       24 GPIOs opened
 *   25+n PHY block n mapped (29: 4 and up)  30 PrepareHardware done
 *   40 D0Entry entered              41 disabled, no worker
 *   42 callback registered          43 worker created
 *   50 worker running               51 PHY mapping read
 *   52 port started (adoption)      53 first events handled
 *   60 PHY set-up begins            61 PHY set-up done
 *   62 PHY set-up put off (no ack from the display driver)
 *
 * Kill switch: Disable = 1 (REG_DWORD) under Services\rkusbcpd\Parameters
 * or the device's Device Parameters: the device starts and nothing is
 * opened, mapped or written.
 *
 * NoPhy = 1 (same two places): the port runs (CC, VBUS, PD, the alt mode,
 * SBU, the callbacks) and the PHY blocks are only read: no PMA, PHY GRF,
 * USB GRF, VO0 GRF or CRU write, so no PHY set-up and no HPD forcing.
 * Pd_PhySkips counts the PHY steps left out. To tell a problem of the
 * port from one of the PHY under a running USB controller.
 *
 * I2C isolation (Device Parameters): PollMs = n polls the port every n ms
 * whatever its state (0: the state's own interval; with UseIrq = 0 and a
 * large PollMs the port is touched only at start). I2cHammer = n reads the
 * FUSB302 DEVICE_ID register n more times per worker pass: I2C traffic
 * through SpbCx and the controller driver with no PD logic behind it.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <ntddk.h>
#include <wdf.h>
#define RESHUB_USE_HELPER_ROUTINES
#include <reshub.h>
#include <spb.h>
#include <gpio.h>
#include <stdarg.h>

#include "fusb302.h"
#include "udphy.h"
#include "udphy76.h"
#include "../../include/rk_usbc_port.h"
#include "../../include/rk_soc_km.h"

#define PD_I2C_TIMEOUT_MS   100
#define PD_GPIO_TIMEOUT_MS  200

#define PD_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "rkusbcpd: " fmt "\n", __VA_ARGS__)

/* RK3588 blocks (udphy.h order) */
static const ULONG64 PhyPa[UDPHY_BLOCKS] = {
    0xFED88000ull,      /* USBDP PHY0 PMA */
    0xFD5C8000ull,      /* USBDPPHY0_GRF */
    0xFD5AC000ull,      /* USB_GRF */
    0xFD5A6000ull,      /* VO0_GRF */
    0xFD7C0000ull,      /* CRU */
    0xFC00C000ull,      /* USB3OTG0's DWC3 global registers */
};
static const ULONG PhyLen[UDPHY_BLOCKS] = { 0x3000, 0x1000, 0x1000, 0x1000, 0x1000, 0x1000 };

/* RK3576 blocks (udphy76.h order) */
static const ULONG64 Phy76Pa[UD76_BLOCKS] = {
    0x2B018000ull,      /* USBDP PHY PMA */
    0x2602C000ull,      /* USBDPPHY_GRF */
    0x2601E000ull,      /* USB_GRF */
    0x26036000ull,      /* VO1_GRF */
    0x27220000ull,      /* PMU1CRU */
    0x27380000ull,      /* PMU */
    0x27200000ull,      /* CRU */
    0x2300C000ull,      /* DRD0's DWC3 global registers */
    0x26024000ull,      /* PMU0_GRF */
};
static const ULONG Phy76Len[UD76_BLOCKS] = { 0x3000, 0x1000, 0x1000, 0x1000, 0x1000, 0x1000, 0x1000, 0x1000, 0x1000 };

/* The PHY of the SoC. */
typedef struct {
    ULONG Blocks;
    const ULONG64 *Pa;
    const ULONG *Len;
    int (*ReadMap)(const UDPHY_OPS *o, UDP_TYPEC_MAP *Map, int *DpOn);
    int (*Usb3Enabled)(const UDPHY_OPS *o);
    int (*Apply)(const UDPHY_OPS *o, const UDP_TYPEC_MAP *Map, int Usb3Allowed, int DpOn);
    int (*DpPower)(const UDPHY_OPS *o, const UDP_TYPEC_MAP *Map);
    void (*SetHpd)(const UDPHY_OPS *o, int Hpd);
} PD_PHY;

static const PD_PHY Phy88 = { UDPHY_BLOCKS, PhyPa, PhyLen, UdphyReadMap, UdphyUsb3Enabled, UdphyApply,
                              UdphyDpPower, UdphySetHpd };
static const PD_PHY Phy76 = { UD76_BLOCKS, Phy76Pa, Phy76Len, Ud76ReadMap, Ud76Usb3Enabled, Ud76Apply,
                              Ud76DpPower, Ud76SetHpd };

/* The FUSB302's hardware ID says which SoC it is on. */
static const char *const PdHids[] = { "RKCP0302" /* RK3588 */, "RKCP7302" /* RK3576 */ };
#define PD_HID_RK3576   1

enum { PIN_VBUS = 0, PIN_SBU1, PIN_SBU2, PIN_COUNT };

typedef struct _PD_CONTEXT {
    WDFDEVICE       Device;
    BOOLEAN         Disabled;       /* kill switch: nothing touched */
    BOOLEAN         Rk3576;
    BOOLEAN         HostOnly;       /* RK3576: VBUS only, PHY never written */
    const PD_PHY    *Phy;
    BOOLEAN         PhyWithoutAck;  /* PhyWithoutAck setting */
    BOOLEAN         NoPhy;          /* NoPhy setting: PHY blocks read only */
    ULONG           PhySkips;       /* PHY steps left out for NoPhy */
    WDFIOTARGET     Spb;
    LARGE_INTEGER   SpbId;
    BOOLEAN         HaveSpb;
    WDFIOTARGET     Pin[PIN_COUNT];
    LARGE_INTEGER   PinId[PIN_COUNT];
    ULONG           Pins;
    WDFINTERRUPT    Interrupt;
    PUCHAR          Va[UD76_BLOCKS];    /* the longer list: the five of udphy.h first */
    WDFKEY          Key;

    /* worker */
    KEVENT          Wake;
    PKTHREAD        Thread;
    volatile LONG   Stop;

    FUSB_OPS        Ops;
    UDPHY_OPS       PhyOps;
    RK_PORT         Port;
    BOOLEAN         Usb3Allowed;
    BOOLEAN         PhyDpOn;
    BOOLEAN         SbuOn;
    BOOLEAN         PhyWaiting;     /* a PHY set-up put off (a mode set) */
    ULONG           PhyPostponed;
    int             Hpd;            /* UDPHY_HPD_* last written, -1 none */
    ULONG           PhyGeneration;
    ULONG           PhyApplies, PhyFails, PhyAcks;
    ULONG           VbusCycles;     /* for a device that came before its USB3 port */
    ULONG           I2cErrors, Irqs;
    ULONG           PollMs;         /* PollMs setting, 0 = per state */
    ULONG           Hammer;         /* I2cHammer setting */
    ULONG           Notifies;       /* ExNotifyCallback calls made */
    ULONG           Listeners;      /* display drivers that heard the last PHY_PREPARE */
    volatile LONG   Queries;        /* QUERYs answered */

    /* the display driver's side */
    PCALLBACK_OBJECT Callback;
    PVOID           CallbackReg;
    KSPIN_LOCK      StateLock;
    RK_USBC_PORT_STATE State;
} PD_CONTEXT, *PPD_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(PD_CONTEXT, PdGetContext)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_UNLOAD PdEvtDriverUnload;
EVT_WDF_DRIVER_DEVICE_ADD PdEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE PdEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE PdEvtReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY PdEvtD0Entry;
EVT_WDF_DEVICE_D0_EXIT PdEvtD0Exit;
EVT_WDF_INTERRUPT_ISR PdEvtIsr;
KSTART_ROUTINE PdWorker;
CALLBACK_FUNCTION PdCallback;

/* ---- I2C (SPB) ---- */

static int I2cReadN(void *C, upd_u8 Reg, upd_u8 *Buf, upd_u32 Len)
{
    PPD_CONTEXT ctx = (PPD_CONTEXT)C;
    SPB_TRANSFER_LIST_AND_ENTRIES(2) seq;
    WDF_MEMORY_DESCRIPTOR in;
    WDF_REQUEST_SEND_OPTIONS opts;
    ULONG_PTR bytes = 0;
    NTSTATUS status;

    SPB_TRANSFER_LIST_INIT(&seq.List, 2);
    seq.List.Transfers[0] = SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(SpbTransferDirectionToDevice, 0, &Reg, 1);
    seq.List.Transfers[1] = SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(SpbTransferDirectionFromDevice, 0, Buf, Len);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in, &seq, sizeof(seq));
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opts, WDF_REL_TIMEOUT_IN_MS(PD_I2C_TIMEOUT_MS));
    status = WdfIoTargetSendIoctlSynchronously(ctx->Spb, NULL, IOCTL_SPB_EXECUTE_SEQUENCE,
                                               &in, NULL, &opts, &bytes);
    if (!NT_SUCCESS(status) || bytes != 1 + (ULONG_PTR)Len) {
        ctx->I2cErrors++;
        return 0;
    }
    return 1;
}

static int I2cWriteN(void *C, upd_u8 Reg, const upd_u8 *Buf, upd_u32 Len)
{
    PPD_CONTEXT ctx = (PPD_CONTEXT)C;
    UCHAR b[48];
    WDF_MEMORY_DESCRIPTOR mem;
    WDF_REQUEST_SEND_OPTIONS opts;
    ULONG_PTR bytes = 0;
    NTSTATUS status;

    if (Len + 1 > sizeof(b))
        return 0;
    b[0] = Reg;
    RtlCopyMemory(&b[1], Buf, Len);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&mem, b, Len + 1);
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opts, WDF_REL_TIMEOUT_IN_MS(PD_I2C_TIMEOUT_MS));
    status = WdfIoTargetSendWriteSynchronously(ctx->Spb, NULL, &mem, NULL, &opts, &bytes);
    if (!NT_SUCCESS(status) || bytes != (ULONG_PTR)Len + 1) {
        ctx->I2cErrors++;
        return 0;
    }
    return 1;
}

static int I2cRead(void *C, upd_u8 Reg, upd_u8 *Val) { return I2cReadN(C, Reg, Val, 1); }
static int I2cWrite(void *C, upd_u8 Reg, upd_u8 Val) { return I2cWriteN(C, Reg, &Val, 1); }

/* Short waits spin (PD answers are due within milliseconds), long ones sleep. */
static void DelayUs(void *C, upd_u32 Us)
{
    LARGE_INTEGER t;

    UNREFERENCED_PARAMETER(C);
    if (Us <= 2000) {
        KeStallExecutionProcessor(Us);
        return;
    }
    t.QuadPart = -(LONGLONG)Us * 10;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

static upd_u64 NowUs(void *C)
{
    UNREFERENCED_PARAMETER(C);
    ULONG64 qpc;

    return (upd_u64)(KeQueryInterruptTimePrecise(&qpc) / 10);
}

static NTSTATUS PinWrite(PPD_CONTEXT Ctx, ULONG Pin, BOOLEAN High)
{
    WDF_MEMORY_DESCRIPTOR in, out;
    WDF_REQUEST_SEND_OPTIONS opts;
    UCHAR v = High ? 1 : 0;

    if (Pin >= PIN_COUNT || Ctx->Pin[Pin] == NULL)
        return STATUS_INVALID_DEVICE_STATE;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in, &v, sizeof(v));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out, &v, sizeof(v));
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opts, WDF_REL_TIMEOUT_IN_MS(PD_GPIO_TIMEOUT_MS));
    return WdfIoTargetSendIoctlSynchronously(Ctx->Pin[Pin], NULL, IOCTL_GPIO_WRITE_PINS,
                                             &in, &out, &opts, NULL);
}

static void Vbus(void *C, int On)
{
    PPD_CONTEXT ctx = (PPD_CONTEXT)C;
    NTSTATUS st = PinWrite(ctx, PIN_VBUS, On ? TRUE : FALSE);

    if (!NT_SUCCESS(st))
        PD_LOG("VBUS %s failed 0x%08X", On ? "on" : "off", st);
}

static void Log(void *C, const char *Fmt, ...)
{
    va_list a;

    UNREFERENCED_PARAMETER(C);
    va_start(a, Fmt);
    vDbgPrintExWithPrefix("rkusbcpd: ", DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL, Fmt, a);
    va_end(a);
}

/* ---- PHY registers ---- */

static unsigned int PhyRd(void *C, int Block, unsigned int Off)
{
    PPD_CONTEXT ctx = (PPD_CONTEXT)C;
    return READ_REGISTER_ULONG((volatile ULONG *)(ctx->Va[Block] + Off));
}

static void PhyWr(void *C, int Block, unsigned int Off, unsigned int Val)
{
    PPD_CONTEXT ctx = (PPD_CONTEXT)C;
    WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->Va[Block] + Off), Val);
}

static void PhyDelay(void *C, unsigned int Us)
{
    DelayUs(C, Us);
}

/* ---- trace ---- */

static void Trace(PPD_CONTEXT Ctx, PCWSTR Name, ULONG Value)
{
    UNICODE_STRING n;

    if (Ctx->Key == NULL)
        return;
    RtlInitUnicodeString(&n, Name);
    (void)WdfRegistryAssignULong(Ctx->Key, &n, Value);
}

static ULONG Setting(PPD_CONTEXT Ctx, PCWSTR Name, ULONG Default)
{
    WDFKEY key;
    UNICODE_STRING n;
    ULONG v = Default;

    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Ctx->Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ,
                                             WDF_NO_OBJECT_ATTRIBUTES, &key)))
        return Default;
    RtlInitUnicodeString(&n, Name);
    if (!NT_SUCCESS(WdfRegistryQueryULong(key, &n, &v)))
        v = Default;
    WdfRegistryClose(key);
    return v;
}

/* Services\rkusbcpd\Parameters, open from DriverEntry to unload. */
static WDFKEY DrvKey;

static void FlushKey(WDFKEY Key)
{
    HANDLE h = WdfRegistryWdmGetHandle(Key);

    if (h != NULL)
        (void)ZwFlushKey(h);
}

static ULONG DrvValue(PCWSTR Name, ULONG Default)
{
    UNICODE_STRING n;
    ULONG v = Default;

    if (DrvKey == NULL)
        return Default;
    RtlInitUnicodeString(&n, Name);
    if (!NT_SUCCESS(WdfRegistryQueryULong(DrvKey, &n, &v)))
        v = Default;
    return v;
}

static void DrvSet(PCWSTR Name, ULONG Value)
{
    UNICODE_STRING n;

    if (DrvKey == NULL)
        return;
    RtlInitUnicodeString(&n, Name);
    (void)WdfRegistryAssignULong(DrvKey, &n, Value);
}

/* The stage reached, on disk before the next step runs (header comment). */
static void Stage(ULONG Step, NTSTATUS Status)
{
    if (DrvKey == NULL)
        return;
    DrvSet(L"Stage", Step);
    DrvSet(L"Status", (ULONG)Status);
    FlushKey(DrvKey);
}

static void TraceAll(PPD_CONTEXT Ctx)
{
    RK_PORT *p = &Ctx->Port;

    Trace(Ctx, L"Pd_State", (ULONG)p->State);
    Trace(Ctx, L"Pd_DeviceId", p->Probe.DeviceId);
    Trace(Ctx, L"Pd_Flipped", p->Probe.Cc1 ? 0 : 1);
    Trace(Ctx, L"Pd_Step", (ULONG)p->Dp.Step);
    Trace(Ctx, L"Pd_Lanes", p->Dp.DpLanes);
    Trace(Ctx, L"Pd_Pin", (ULONG)(UCHAR)UpdDpPinName(p->Dp.Pin));
    Trace(Ctx, L"Pd_Hpd", (ULONG)p->Dp.Hpd);
    Trace(Ctx, L"Pd_Vconn", (ULONG)p->Dp.Vconn);
    Trace(Ctx, L"Pd_Caps", p->Dp.CapsSent << 16 | (p->Dp.CapsAcked & 0xFFFF));
    Trace(Ctx, L"Pd_IdHeader", p->Dp.IdHeader);
    Trace(Ctx, L"Pd_ModeVdo", p->Dp.ModeVdo);
    Trace(Ctx, L"Pd_StatusVdo", p->Dp.StatusVdo);
    Trace(Ctx, L"Pd_ConfigVdo", p->Dp.ConfigVdo);
    Trace(Ctx, L"Pd_Adopted", (ULONG)p->Dp.Adopted);
    Trace(Ctx, L"Pd_Attentions", p->Dp.Attentions);
    Trace(Ctx, L"Pd_Attaches", p->Attaches);
    Trace(Ctx, L"Pd_Detaches", p->Detaches);
    Trace(Ctx, L"Pd_Adoptions", p->Adoptions);
    Trace(Ctx, L"Pd_HardResets", p->HardResets);
    Trace(Ctx, L"Pd_Generation", p->Generation);
    Trace(Ctx, L"Pd_PhyApplies", Ctx->PhyApplies);
    Trace(Ctx, L"Pd_PhyFails", Ctx->PhyFails);
    Trace(Ctx, L"Pd_PhyAcks", Ctx->PhyAcks);
    Trace(Ctx, L"Pd_PhyPostponed", Ctx->PhyPostponed);
    Trace(Ctx, L"Pd_I2cErrors", Ctx->I2cErrors);
    Trace(Ctx, L"Pd_Irqs", Ctx->Irqs);
    Trace(Ctx, L"Pd_Notifies", Ctx->Notifies);
    Trace(Ctx, L"Pd_Listeners", Ctx->Listeners);
    Trace(Ctx, L"Pd_Queries", (ULONG)Ctx->Queries);
    Trace(Ctx, L"Pd_PhySkips", Ctx->PhySkips);
    Trace(Ctx, L"Pd_WrongSide", (ULONG)p->WrongSide);
}

/* ---- the display driver ---- */

static void FillState(PPD_CONTEXT Ctx, RK_USBC_PORT_STATE *S)
{
    RK_PORT *p = &Ctx->Port;

    RtlZeroMemory(S, sizeof(*S));
    S->Size = sizeof(*S);
    S->Version = RK_USBC_PORT_VERSION;
    S->Generation = p->Generation;
    S->PhyGeneration = Ctx->PhyGeneration;
    S->Attached = (p->State == RkPortSinkUsb || p->State == RkPortSinkDp) ? RK_USBC_ATTACHED_SINK :
                  p->State == RkPortSource ? RK_USBC_ATTACHED_SOURCE : RK_USBC_ATTACHED_NONE;
    S->Flipped = (ULONG)(S->Attached == RK_USBC_ATTACHED_SINK && !p->Probe.Cc1);
    S->DpConfigured = (ULONG)(p->State == RkPortSinkDp);
    S->DpLanes = S->DpConfigured ? p->Dp.DpLanes : 0;
    S->Pin = S->DpConfigured ? (ULONG)(UCHAR)UpdDpPinName(p->Dp.Pin) : 0;
    S->Hpd = (ULONG)(S->DpConfigured && p->Dp.Hpd);
    S->IrqHpds = p->Dp.IrqHpds;
    S->Usb3 = (ULONG)(Ctx->Port.PhyMapValid && Ctx->Port.PhyMap.Usb && Ctx->Usb3Allowed);
}

static void Publish(PPD_CONTEXT Ctx, PVOID Code)
{
    RK_USBC_PORT_STATE s;
    KIRQL irql;

    FillState(Ctx, &s);
    KeAcquireSpinLock(&Ctx->StateLock, &irql);
    Ctx->State = s;
    KeReleaseSpinLock(&Ctx->StateLock, irql);
    if (Ctx->Callback != NULL) {
        Ctx->Notifies++;
        ExNotifyCallback(Ctx->Callback, Code, &s);
    }
}

/* QUERY from a display driver that started after us; everything else is ours. */
VOID PdCallback(PVOID CallbackContext, PVOID Argument1, PVOID Argument2)
{
    PPD_CONTEXT ctx = (PPD_CONTEXT)CallbackContext;
    RK_USBC_PORT_STATE *out = (RK_USBC_PORT_STATE *)Argument2;
    KIRQL irql;

    if (Argument1 != RK_USBC_PORT_QUERY || out == NULL || out->Size < sizeof(*out))
        return;
    KeAcquireSpinLock(&ctx->StateLock, &irql);
    *out = ctx->State;
    KeReleaseSpinLock(&ctx->StateLock, irql);
    InterlockedIncrement(&ctx->Queries);
}

/*
 * The PHY to what the port wants: set up again when the mapping changed,
 * or only DP powered in it when the mapping is right but DP is not on.
 * The display driver is asked to keep off the PMA meanwhile.
 */
/*
 * The xHC's port registers of the TaishanPi 4M's USB-C, for the trace. Read
 * only; the DWC3's registers after them are mapped already.
 */
#define XHC88_PA        0xFC000000ull
#define XHC_PORTSC      0x400u

static void TracePorts(PPD_CONTEXT Ctx, PCWSTR Name1, PCWSTR Name2)
{
    PHYSICAL_ADDRESS pa;
    PUCHAR va;
    ULONG op;

    pa.QuadPart = (LONGLONG)XHC88_PA;
    va = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (va == NULL)
        return;
    op = READ_REGISTER_ULONG((volatile ULONG *)va) & 0xFFu;     /* CAPLENGTH */
    if (op != 0 && op <= 0x80) {
        Trace(Ctx, Name1, READ_REGISTER_ULONG((volatile ULONG *)(va + op + XHC_PORTSC)));
        Trace(Ctx, Name2, READ_REGISTER_ULONG((volatile ULONG *)(va + op + XHC_PORTSC + 0x10)));
    }
    MmUnmapIoSpace(va, 0x1000);
}

/*
 * The USB3 port was off and is on now, with a device that got its 5 V before
 * that: its attach met a port that was not there, and neither side tries
 * again (TaishanPi 4M, a disk plugged in after an adapter with four DP lanes;
 * a restart of the xHC found it). So the 5 V go off and on, a replug for a
 * device that lives on them. Not with a PD contract, which would be lost.
 */
#define VBUS_CYCLE_OFF_US   800000

static void VbusCycleForUsb3(PPD_CONTEXT Ctx)
{
    TracePorts(Ctx, L"Pd_Ports1Before", L"Pd_Ports2Before");
    PD_LOG("USB3 port on, 5 V off and on for the device%s", "");
    Vbus(Ctx, 0);
    DelayUs(Ctx, VBUS_CYCLE_OFF_US);
    Vbus(Ctx, 1);
    Ctx->VbusCycles++;
    Trace(Ctx, L"Pd_VbusCycles", Ctx->VbusCycles);
    DelayUs(Ctx, 1500000);
    TracePorts(Ctx, L"Pd_Ports1After", L"Pd_Ports2After");
}

static BOOLEAN PhyWork(PPD_CONTEXT Ctx, BOOLEAN Remap)
{
    RK_PORT *p = &Ctx->Port;
    RK_USBC_PHY_PREPARE prep;
    BOOLEAN dp = (BOOLEAN)(p->State == RkPortSinkDp);
    BOOLEAN u3Was = TRUE;
    int r;

    if (Ctx->NoPhy) {
        Ctx->PhySkips++;
        return FALSE;
    }
    RtlZeroMemory(&prep, sizeof(prep));
    FillState(Ctx, &prep.State);
    if (Ctx->Callback != NULL) {
        Ctx->Notifies++;
        ExNotifyCallback(Ctx->Callback, RK_USBC_PORT_PHY_PREPARE, &prep);
    }
    Ctx->PhyAcks = (ULONG)prep.Acks;
    Ctx->Listeners = (ULONG)prep.Listeners;
    /*
     * The PHY is reset only when nobody can be using DP through it: every
     * display driver that heard PHY_PREPARE acked, and at least one heard
     * it while DP is powered in the PHY. Otherwise (a display driver in a
     * mode set, or one that drives DP without listening: maliwddm UsbcDp 1,
     * or UsbcDp 2 not registered yet at boot) the PHY stays as it is
     * (PHY_DONE with the old generation) and it is asked again next poll.
     * A PMA access while pma_apb is held in reset never completes, and a
     * live DP link would lose its lanes under the display driver.
     * PhyWithoutAck 1: the old behaviour, done anyway after 20 tries.
     */
    if (Remap && (prep.Acks < prep.Listeners || (prep.Listeners == 0 && Ctx->PhyDpOn)) &&
        (!Ctx->PhyWithoutAck || ++Ctx->PhyPostponed % 20 != 0)) {
        if (!Ctx->PhyWithoutAck)
            Ctx->PhyPostponed++;
        if (!Ctx->PhyWaiting) {
            Trace(Ctx, L"Pd_PhyPostponed", Ctx->PhyPostponed);
            Trace(Ctx, L"Pd_PhyListeners", (ULONG)prep.Listeners);
            Stage(62, STATUS_SUCCESS);
        }
        Ctx->PhyWaiting = TRUE;
        Publish(Ctx, RK_USBC_PORT_PHY_DONE);
        return FALSE;
    }
    Ctx->PhyWaiting = FALSE;
    if (Remap) {
        Stage(60, STATUS_SUCCESS);
        if (!Ctx->Rk3576)
            u3Was = (BOOLEAN)(Ctx->Phy->Usb3Enabled(&Ctx->PhyOps) != 0);
        r = Ctx->Phy->Apply(&Ctx->PhyOps, &p->Map, Ctx->Usb3Allowed, dp);
        Stage(61, r == 0 ? STATUS_SUCCESS : STATUS_TIMEOUT);
        Ctx->PhyApplies++;
        if (Ctx->Rk3576) {
            Trace(Ctx, L"Pd_PhyStep", Ud76Last.Step);
            Trace(Ctx, L"Pd_PhyTries", Ud76Last.Tries);
            Trace(Ctx, L"Pd_PhyLockUs", Ud76Last.LockUs);
            Trace(Ctx, L"Pd_PhyLcpll", Ud76Last.Lcpll);
            Trace(Ctx, L"Pd_PhyGate", Ud76Last.Gate);
            Trace(Ctx, L"Pd_PhyU3", Ud76Last.Usb3);
            Trace(Ctx, L"Pd_PhyPipe", Ud76Last.Pipe);
        }
        if (r == 0 && !u3Was && p->State == RkPortSinkUsb && !p->Dp.Contract &&
            Ctx->Phy->Usb3Enabled(&Ctx->PhyOps))
            VbusCycleForUsb3(Ctx);
        if (r != 0) {
            Ctx->PhyFails++;
            PD_LOG("PHY set-up failed (step %u), USB3 left off", Ctx->Rk3576 ? Ud76Last.Step : UD76_STEP_LOCK);
            if (Ctx->Rk3576) {
                /* No lanes for DP either: back to a USB device, and the
                 * display driver may go on (nothing to start for it). */
                RkPortPhyFailed(p);
                Ctx->PhyDpOn = FALSE;
                Ctx->PhyGeneration++;
                Publish(Ctx, RK_USBC_PORT_PHY_DONE);
                return FALSE;
            }
        }
    } else {
        r = Ctx->Phy->DpPower(&Ctx->PhyOps, &p->Map);
        (void)r;
    }
    RkPortPhyApplied(p);
    Ctx->PhyDpOn = dp;
    Ctx->PhyGeneration++;
    PD_LOG("PHY: %s, %u DP lanes%s, USB3 %s, %s", Remap ? "set up again" : "DP powered",
           p->Map.DpLanes, dp ? " on" : "", (p->Map.Usb && Ctx->Usb3Allowed) ? "on" : "off",
           p->Map.AuxInvert ? "flipped" : "normal");
    Publish(Ctx, RK_USBC_PORT_PHY_DONE);
    return TRUE;
}

static void SetHpd(PPD_CONTEXT Ctx, int Hpd)
{
    if (Ctx->Hpd != Hpd) {
        if (Ctx->NoPhy)
            Ctx->PhySkips++;
        else
            Ctx->Phy->SetHpd(&Ctx->PhyOps, Hpd);
        Ctx->Hpd = Hpd;
    }
}

static void SetSbu(PPD_CONTEXT Ctx, BOOLEAN On)
{
    RK_PORT *p = &Ctx->Port;

    (void)PinWrite(Ctx, PIN_SBU1, (BOOLEAN)(On && p->Map.Sbu1Dc));
    (void)PinWrite(Ctx, PIN_SBU2, (BOOLEAN)(On && p->Map.Sbu2Dc));
    Ctx->SbuOn = On;
}

static void Handle(PPD_CONTEXT Ctx, upd_u32 Ev)
{
    RK_PORT *p = &Ctx->Port;
    BOOLEAN sink = (BOOLEAN)(p->State == RkPortSinkUsb || p->State == RkPortSinkDp);
    /* Only the retry of a PHY set-up put off: no trace unless it ran. */
    BOOLEAN retry = (BOOLEAN)(Ev == RK_PORT_EV_MAP && Ctx->PhyWaiting);

    if (Ev == 0)
        return;
    if (Ev & RK_PORT_EV_DETACHED) {
        /* Before anything else: the display driver must stop using DP. */
        SetHpd(Ctx, UDPHY_HPD_LOW);
        SetSbu(Ctx, FALSE);
    }
    if (!sink)
        Ctx->PhyWaiting = FALSE;
    if (sink && ((Ev & RK_PORT_EV_MAP) || Ctx->PhyWaiting))
        (void)PhyWork(Ctx, TRUE);
    else if (p->State == RkPortSinkDp && !Ctx->PhyDpOn)
        (void)PhyWork(Ctx, FALSE);
    if (sink)
        SetSbu(Ctx, TRUE);
    /* The firmware's contract (USBC-DP.md): HPD forced high while the mode
     * is entered, the display driver asks the sink over AUX. A chip that
     * does not answer changes nothing the firmware left. */
    if (p->State != RkPortOff)
        SetHpd(Ctx, p->State == RkPortSinkDp ? UDPHY_HPD_HIGH : UDPHY_HPD_LOW);
    if (Ev & (RK_PORT_EV_CHANGED | RK_PORT_EV_HPD | RK_PORT_EV_IRQ_HPD | RK_PORT_EV_DETACHED))
        Publish(Ctx, RK_USBC_PORT_STATE_CHANGED);
    if (!(retry && Ctx->PhyWaiting))
        TraceAll(Ctx);
}

VOID PdWorker(PVOID Context)
{
    PPD_CONTEXT ctx = (PPD_CONTEXT)Context;
    UDP_TYPEC_MAP m;
    int dpOn = 0, valid = 0;
    LARGE_INTEGER t;
    upd_u32 ev;

    Stage(50, STATUS_SUCCESS);
    RtlZeroMemory(&m, sizeof(m));
    if (!ctx->HostOnly) {
        valid = ctx->Phy->ReadMap(&ctx->PhyOps, &m, &dpOn);
        RkPortSetPhyMap(&ctx->Port, &m, valid);
        ctx->PhyDpOn = (BOOLEAN)(valid && dpOn);
        ctx->Port.PhyDpOn = ctx->PhyDpOn;
        if (!ctx->Phy->Usb3Enabled(&ctx->PhyOps) && (ctx->Rk3576 || (valid && m.Usb))) {
            /* The firmware left USB3 off on a mapping that has it: the setup
             * option says so. */
            ctx->Usb3Allowed = FALSE;
        }
        Trace(ctx, L"Pd_U3AtStart", UdphyUsb3Port(&ctx->PhyOps));
        Trace(ctx, L"Pd_Usb3Allowed", ctx->Usb3Allowed);
    }
    Trace(ctx, L"Pd_PhyAtStart", valid ? (m.DpLanes | (m.AuxInvert ? 0x100u : 0) | (dpOn ? 0x1000u : 0)) : 0xFFFFFFFFu);
    Stage(51, STATUS_SUCCESS);
    ev = RkPortStart(&ctx->Port);
    PD_LOG("start: port %s, %u DP lanes, adopted %d", RkPortStateName(ctx->Port.State),
           ctx->Port.Dp.DpLanes, ctx->Port.Dp.Adopted);
    Trace(ctx, L"Pd_StartEvents", ev);
    Stage(52, STATUS_SUCCESS);
    Handle(ctx, ev | RK_PORT_EV_CHANGED);
    if (ctx->Key != NULL)
        FlushKey(ctx->Key);
    Stage(53, STATUS_SUCCESS);

    while (!ctx->Stop) {
        t.QuadPart = -(LONGLONG)(ctx->PollMs ? ctx->PollMs : RkPortPollMs(&ctx->Port)) * 10000;
        (void)KeWaitForSingleObject(&ctx->Wake, Executive, KernelMode, FALSE, &t);
        if (ctx->Stop)
            break;
        for (ULONG i = 0; i < ctx->Hammer && !ctx->Stop; i++) {
            upd_u8 id;

            (void)I2cRead(ctx, 0x01, &id);   /* DEVICE_ID, read only */
        }
        ev = RkPortPoll(&ctx->Port);
        if (ctx->PhyWaiting)
            ev |= RK_PORT_EV_MAP;   /* a PHY set-up put off: again */
        Handle(ctx, ev);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

BOOLEAN PdEvtIsr(WDFINTERRUPT Interrupt, ULONG MessageID)
{
    PPD_CONTEXT ctx = PdGetContext(WdfInterruptGetDevice(Interrupt));

    UNREFERENCED_PARAMETER(MessageID);
    ctx->Irqs++;
    KeSetEvent(&ctx->Wake, IO_NO_INCREMENT, FALSE);
    return TRUE;
}

/* ---- PnP ---- */

static NTSTATUS OpenTarget(PPD_CONTEXT Ctx, LARGE_INTEGER Id, WDFIOTARGET *Target)
{
    DECLARE_UNICODE_STRING_SIZE(path, RESOURCE_HUB_PATH_SIZE);
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_IO_TARGET_OPEN_PARAMS open;
    NTSTATUS status;

    *Target = NULL;
    status = RESOURCE_HUB_CREATE_PATH_FROM_ID(&path, Id.LowPart, Id.HighPart);
    if (!NT_SUCCESS(status))
        return status;
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = Ctx->Device;
    status = WdfIoTargetCreate(Ctx->Device, &attr, Target);
    if (!NT_SUCCESS(status))
        return status;
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&open, &path, GENERIC_READ | GENERIC_WRITE);
    status = WdfIoTargetOpen(*Target, &open);
    if (!NT_SUCCESS(status)) {
        WdfObjectDelete(*Target);
        *Target = NULL;
    }
    return status;
}

NTSTATUS PdEvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST ResourcesRaw, WDFCMRESLIST ResourcesTranslated)
{
    PPD_CONTEXT ctx = PdGetContext(Device);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR trans, raw;
    WDF_INTERRUPT_CONFIG icfg;
    WCHAR ids[RK_SOC_HWID_CHARS];
    ULONG count, i, chars = 0, pins, blocks;
    int hid;
    NTSTATUS status;

    DrvSet(L"Prepares", DrvValue(L"Prepares", 0) + 1);
    Stage(20, STATUS_SUCCESS);
    if (ctx->Key == NULL)
        (void)WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_WRITE | KEY_READ,
                                       WDF_NO_OBJECT_ATTRIBUTES, &ctx->Key);
    ctx->Disabled = (BOOLEAN)(DrvValue(L"Disable", 0) != 0 || Setting(ctx, L"Disable", 0) != 0);
    ctx->PhyWithoutAck = (BOOLEAN)(Setting(ctx, L"PhyWithoutAck", 0) != 0);
    ctx->NoPhy = (BOOLEAN)(DrvValue(L"NoPhy", 0) != 0 || Setting(ctx, L"NoPhy", 0) != 0);
    Trace(ctx, L"Pd_Disabled", ctx->Disabled);
    Trace(ctx, L"Pd_NoPhy", ctx->NoPhy);
    if (ctx->Disabled) {
        PD_LOG("disabled (Disable = 1): nothing opened or mapped%s", "");
        Stage(21, STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }

    /* Which SoC, before anything outside _CRS is mapped. */
    status = RkSocQueryHardwareIds(WdfDeviceWdmGetPhysicalDevice(Device), ids, &chars);
    hid = NT_SUCCESS(status) ?
          RkSocMatchHid((const RK_SOC_WCHAR *)ids, chars, PdHids, ARRAYSIZE(PdHids)) : -1;
    if (hid < 0) {
        PD_LOG("hardware ID not known (0x%08X), not started", status);
        Stage(22, STATUS_NOT_SUPPORTED);
        return STATUS_NOT_SUPPORTED;
    }
    ctx->Rk3576 = (BOOLEAN)(hid == PD_HID_RK3576);
    ctx->Phy = ctx->Rk3576 ? &Phy76 : &Phy88;
    ctx->HostOnly = FALSE;

    ctx->HaveSpb = FALSE;
    ctx->Pins = 0;
    ctx->Interrupt = NULL;
    count = WdfCmResourceListGetCount(ResourcesTranslated);
    for (i = 0; i < count; i++) {
        trans = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        raw = WdfCmResourceListGetDescriptor(ResourcesRaw, i);
        if (trans == NULL || raw == NULL)
            continue;
        if (trans->Type == CmResourceTypeConnection &&
            trans->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_SERIAL &&
            trans->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_SERIAL_I2C && !ctx->HaveSpb) {
            ctx->SpbId.LowPart = trans->u.Connection.IdLowPart;
            ctx->SpbId.HighPart = (LONG)trans->u.Connection.IdHighPart;
            ctx->HaveSpb = TRUE;
        } else if (trans->Type == CmResourceTypeConnection &&
                   trans->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_GPIO &&
                   trans->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_GPIO_IO &&
                   ctx->Pins < PIN_COUNT) {
            /* _CRS order: VBUS, SBU1, SBU2 (RK3576 without DisplayPort: VBUS) */
            ctx->PinId[ctx->Pins].LowPart = trans->u.Connection.IdLowPart;
            ctx->PinId[ctx->Pins].HighPart = (LONG)trans->u.Connection.IdHighPart;
            ctx->Pins++;
        } else if (trans->Type == CmResourceTypeInterrupt && ctx->Interrupt == NULL &&
                   Setting(ctx, L"UseIrq", 1) != 0) {
            WDF_INTERRUPT_CONFIG_INIT(&icfg, PdEvtIsr, NULL);
            icfg.PassiveHandling = TRUE;
            icfg.InterruptRaw = raw;
            icfg.InterruptTranslated = trans;
            status = WdfInterruptCreate(Device, &icfg, WDF_NO_OBJECT_ATTRIBUTES, &ctx->Interrupt);
            if (!NT_SUCCESS(status)) {
                PD_LOG("no interrupt (0x%08X), polling", status);
                ctx->Interrupt = NULL;
            }
        }
    }
    Stage(22, STATUS_SUCCESS);
    if (ctx->Rk3576)
        ctx->HostOnly = (BOOLEAN)(ctx->Pins < PIN_COUNT || Setting(ctx, L"HostOnly", 0) != 0);
    pins = ctx->HostOnly ? 1 : PIN_COUNT;
    blocks = ctx->HostOnly ? 0 : ctx->Phy->Blocks;
    if (!ctx->HaveSpb || ctx->Pins < pins) {
        PD_LOG("_CRS needs an I2cSerialBus and %u GpioIo (VBUS, SBU1, SBU2): %u GpioIo", pins, ctx->Pins);
        Stage(22, STATUS_DEVICE_CONFIGURATION_ERROR);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    status = OpenTarget(ctx, ctx->SpbId, &ctx->Spb);
    if (!NT_SUCCESS(status)) {
        PD_LOG("opening I2C failed 0x%08X (is rk3xi2c installed?)", status);
        Stage(23, status);
        return status;
    }
    Stage(23, STATUS_SUCCESS);
    for (i = 0; i < pins; i++) {
        status = OpenTarget(ctx, ctx->PinId[i], &ctx->Pin[i]);
        if (!NT_SUCCESS(status)) {
            PD_LOG("opening GPIO %u failed 0x%08X (is rk3xgpio installed?)", i, status);
            Stage(24, status);
            return status;
        }
    }
    Stage(24, STATUS_SUCCESS);
    for (i = 0; i < blocks; i++) {
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)ctx->Phy->Pa[i];
        ctx->Va[i] = (PUCHAR)MmMapIoSpaceEx(pa, ctx->Phy->Len[i], PAGE_READWRITE | PAGE_NOCACHE);
        if (ctx->Va[i] == NULL) {
            PD_LOG("mapping block %u failed", i);
            Stage(min(25 + i, 29u), STATUS_INSUFFICIENT_RESOURCES);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        Stage(min(25 + i, 29u), STATUS_SUCCESS);
    }
    ctx->PhyOps.Ctx = ctx;
    ctx->PhyOps.Rd = PhyRd;
    ctx->PhyOps.Wr = PhyWr;
    ctx->PhyOps.DelayUs = PhyDelay;
    if (ctx->Rk3576 && !ctx->HostOnly && !Ud76Powered(&ctx->PhyOps)) {
        /* The firmware's option is off, or it could not power PD_VO1. */
        PD_LOG("PD_VO1 is off: 5 V only, no DisplayPort%s", "");
        ctx->HostOnly = TRUE;
    }
    if (ctx->HostOnly)
        ctx->NoPhy = TRUE;
    Trace(ctx, L"Pd_HostOnly", ctx->HostOnly);
    Stage(30, STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

NTSTATUS PdEvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST ResourcesTranslated)
{
    PPD_CONTEXT ctx = PdGetContext(Device);
    ULONG i;

    UNREFERENCED_PARAMETER(ResourcesTranslated);
    /* Closed, so that a restart can open the exclusive GPIO pins again. */
    for (i = 0; i < PIN_COUNT; i++) {
        if (ctx->Pin[i] != NULL) {
            WdfIoTargetClose(ctx->Pin[i]);
            WdfObjectDelete(ctx->Pin[i]);
            ctx->Pin[i] = NULL;
        }
    }
    if (ctx->Spb != NULL) {
        WdfIoTargetClose(ctx->Spb);
        WdfObjectDelete(ctx->Spb);
        ctx->Spb = NULL;
    }
    for (i = 0; ctx->Phy != NULL && i < ctx->Phy->Blocks; i++) {
        if (ctx->Va[i] != NULL) {
            MmUnmapIoSpace(ctx->Va[i], ctx->Phy->Len[i]);
            ctx->Va[i] = NULL;
        }
    }
    if (ctx->Key != NULL) {
        WdfRegistryClose(ctx->Key);
        ctx->Key = NULL;
    }
    return STATUS_SUCCESS;
}

/* exported by the kernel, declared only in ntifs.h */
NTSYSAPI NTSTATUS NTAPI ZwWaitForSingleObject(_In_ HANDLE Handle, _In_ BOOLEAN Alertable,
                                              _In_opt_ PLARGE_INTEGER Timeout);

static void PdCallbackGone(PPD_CONTEXT ctx)
{
    if (ctx->CallbackReg != NULL) {
        ExUnregisterCallback(ctx->CallbackReg);
        ctx->CallbackReg = NULL;
    }
    if (ctx->Callback != NULL) {
        ObDereferenceObject(ctx->Callback);
        ctx->Callback = NULL;
    }
}

/*
 * D0 entry: the worker starts. D0 exit: it stops and the port is left as
 * it is (a PD session keeps running, as the firmware leaves it at
 * ExitBootServices), so a driver update does not drop the picture.
 */
NTSTATUS PdEvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    PPD_CONTEXT ctx = PdGetContext(Device);
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    HANDLE h;
    ULONG remap;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(PreviousState);
    Stage(40, STATUS_SUCCESS);
    if (ctx->Disabled) {
        Stage(41, STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }
    ctx->Ops.Ctx = ctx;
    ctx->Ops.Read = I2cRead;
    ctx->Ops.Write = I2cWrite;
    ctx->Ops.ReadBurst = I2cReadN;
    ctx->Ops.WriteBurst = I2cWriteN;
    ctx->Ops.DelayUs = DelayUs;
    ctx->Ops.NowUs = NowUs;
    ctx->Ops.Vbus = Vbus;
    ctx->Ops.Log = Log;
    ctx->Usb3Allowed = (BOOLEAN)(Setting(ctx, L"Usb3", 1) != 0);
    ctx->PollMs = Setting(ctx, L"PollMs", 0);
    ctx->Hammer = Setting(ctx, L"I2cHammer", 0);
    if (ctx->Hammer > 1000)
        ctx->Hammer = 1000;
    ctx->Hpd = -1;
    RkPortInit(&ctx->Port, &ctx->Ops, Setting(ctx, L"VbusMilliAmps", ctx->Rk3576 ? 900 : 1500),
               Setting(ctx, L"Vconn", 1) != 0, ctx->Interrupt != NULL);
    remap = Setting(ctx, L"Remap", RK_PORT_REMAP_DP);
    if (ctx->HostOnly)
        RkPortSetUsbOnly(&ctx->Port);
    else if (ctx->Rk3576)
        RkPortSetTwoLanes(&ctx->Port, (int)min(remap, 2u));

    /* A QUERY before the first Publish gets the state, not zeros (Version 0
     * reads as "rkusbcpd not running"). The worker is not running yet. */
    {
        RK_USBC_PORT_STATE s;
        KIRQL irql;
        FillState(ctx, &s);
        KeAcquireSpinLock(&ctx->StateLock, &irql);
        ctx->State = s;
        KeReleaseSpinLock(&ctx->StateLock, irql);
    }
    status = STATUS_SUCCESS;
    ctx->Callback = NULL;
    if (!ctx->HostOnly) {       /* else there is no DisplayPort to tell of */
        RtlInitUnicodeString(&name, RK_USBC_PORT_CALLBACK_NAME);
        InitializeObjectAttributes(&oa, &name, RK_USBC_PORT_OBJ_ATTRIBUTES, NULL, NULL);
        status = ExCreateCallback(&ctx->Callback, &oa, TRUE, TRUE);
        if (NT_SUCCESS(status)) {
            ctx->CallbackReg = ExRegisterCallback(ctx->Callback, PdCallback, ctx);
        } else {
            PD_LOG("no callback object (0x%08X): the display driver will not hear of the port", status);
            ctx->Callback = NULL;
        }
    }
    Stage(42, status);

    KeClearEvent(&ctx->Wake);
    ctx->Stop = 0;
    status = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, PdWorker, ctx);
    if (!NT_SUCCESS(status)) {
        /* nothing may call into this context once the device is gone */
        PdCallbackGone(ctx);
        Stage(43, status);
        return status;
    }
    status = ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode,
                                       (PVOID *)&ctx->Thread, NULL);
    if (!NT_SUCCESS(status)) {
        /* the worker runs on this context: wait until it has stopped */
        ctx->Thread = NULL;
        InterlockedExchange(&ctx->Stop, 1);
        KeSetEvent(&ctx->Wake, IO_NO_INCREMENT, FALSE);
        (void)ZwWaitForSingleObject(h, FALSE, NULL);
        PdCallbackGone(ctx);
    }
    ZwClose(h);
    Stage(43, status);
    return status;
}

NTSTATUS PdEvtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    PPD_CONTEXT ctx = PdGetContext(Device);

    UNREFERENCED_PARAMETER(TargetState);
    if (ctx->Thread != NULL) {
        InterlockedExchange(&ctx->Stop, 1);
        KeSetEvent(&ctx->Wake, IO_NO_INCREMENT, FALSE);
        (void)KeWaitForSingleObject(ctx->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(ctx->Thread);
        ctx->Thread = NULL;
    }
    PdCallbackGone(ctx);
    TraceAll(ctx);
    return STATUS_SUCCESS;
}

NTSTATUS PdEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDFDEVICE device;
    PPD_CONTEXT ctx;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = PdEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = PdEvtReleaseHardware;
    pnp.EvtDeviceD0Entry = PdEvtD0Entry;
    pnp.EvtDeviceD0Exit = PdEvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, PD_CONTEXT);
    status = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(status))
        return status;
    ctx = PdGetContext(device);
    ctx->Device = device;
    KeInitializeEvent(&ctx->Wake, SynchronizationEvent, FALSE);
    KeInitializeSpinLock(&ctx->StateLock);
    Stage(10, STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

VOID PdEvtDriverUnload(WDFDRIVER Driver)
{
    UNREFERENCED_PARAMETER(Driver);
    if (DrvKey != NULL) {
        WdfRegistryClose(DrvKey);
        DrvKey = NULL;
    }
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    WDFDRIVER driver;
    NTSTATUS status;

    WDF_DRIVER_CONFIG_INIT(&config, PdEvtDeviceAdd);
    config.EvtDriverUnload = PdEvtDriverUnload;
    status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, &driver);
    if (!NT_SUCCESS(status))
        return status;
    /* Parameters is created by the INF; no key, no trace, still a driver. */
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(driver, KEY_READ | KEY_WRITE,
                                                       WDF_NO_OBJECT_ATTRIBUTES, &DrvKey)))
        DrvKey = NULL;
    DrvSet(L"Loads", DrvValue(L"Loads", 0) + 1);
    Stage(1, STATUS_SUCCESS);
    return STATUS_SUCCESS;
}
