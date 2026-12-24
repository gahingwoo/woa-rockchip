/*
 * roothub.c - the OHCI root hub as a UCX root hub with USB 2.0 ports only
 *
 * UCX answers the hub's descriptor requests itself from ROOTHUB_INFO and
 * passes the hub class requests (USB 2.0 11.24.2) down here. HcRhPortStatus
 * has the layout of wPortStatus/wPortChange (OHCI 7.4.4), so GET_STATUS is
 * the register masked: a full speed device shows neither the low nor the
 * high speed bit, which is how usbhub3 tells full speed. The controller
 * times the port reset itself (10 ms) and enables the port at its end.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkohci.h"

static EVT_UCX_ROOTHUB_CONTROL_URB OhciEvtClearHubFeature;
static EVT_UCX_ROOTHUB_CONTROL_URB OhciEvtClearPortFeature;
static EVT_UCX_ROOTHUB_CONTROL_URB OhciEvtGetHubStatus;
static EVT_UCX_ROOTHUB_CONTROL_URB OhciEvtGetPortStatus;
static EVT_UCX_ROOTHUB_CONTROL_URB OhciEvtSetHubFeature;
static EVT_UCX_ROOTHUB_CONTROL_URB OhciEvtSetPortFeature;
static EVT_UCX_ROOTHUB_CONTROL_URB OhciEvtGetPortErrorCount;
static EVT_UCX_ROOTHUB_INTERRUPT_TX OhciEvtInterruptTx;
static EVT_UCX_ROOTHUB_GET_INFO OhciEvtGetInfo;
static EVT_UCX_ROOTHUB_GET_20PORT_INFO OhciEvtGet20PortInfo;
static EVT_UCX_ROOTHUB_GET_30PORT_INFO OhciEvtGet30PortInfo;

/* Hub class feature selectors (USB 2.0 table 11-17) */
#define HUB_C_HUB_LOCAL_POWER   0
#define HUB_C_HUB_OVER_CURRENT  1
#define PORT_ENABLE             1
#define PORT_SUSPEND            2
#define PORT_OVER_CURRENT       3
#define PORT_RESET              4
#define PORT_POWER              8
#define PORT_LOW_SPEED          9
#define C_PORT_CONNECTION       16
#define C_PORT_ENABLE           17
#define C_PORT_SUSPEND          18
#define C_PORT_OVER_CURRENT     19
#define C_PORT_RESET            20
#define PORT_TEST               21
#define PORT_INDICATOR          22

static POHCI_CONTROLLER
OhciHcFromRootHub(UCXROOTHUB RootHub)
{
    return OhciUcxContext(RootHub)->Hc;
}

static PVOID
OhciArg1(WDFREQUEST Request)
{
    WDF_REQUEST_PARAMETERS params;

    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(Request, &params);
    return params.Parameters.Others.Arg1;
}

static PUSB_DEFAULT_PIPE_SETUP_PACKET
OhciSetup(PURB Urb)
{
    /* The same offset in the plain and the _EX control transfer URB. */
    return (PUSB_DEFAULT_PIPE_SETUP_PACKET)Urb->UrbControlTransfer.SetupPacket;
}

static PVOID
OhciUrbBuffer(PURB Urb, ULONG Needed)
{
    struct _URB_CONTROL_TRANSFER *t = &Urb->UrbControlTransfer;

    if (t->TransferBufferLength < Needed)
        return NULL;
    if (t->TransferBuffer != NULL)
        return t->TransferBuffer;
    if (t->TransferBufferMDL != NULL)
        return MmGetSystemAddressForMdlSafe(t->TransferBufferMDL,
                                            NormalPagePriority | MdlMappingNoExecute);
    return NULL;
}

static VOID
OhciHubComplete(WDFREQUEST Request, PURB Urb, USBD_STATUS Usbd)
{
    Urb->UrbHeader.Status = Usbd;
    WdfRequestComplete(Request, USBD_SUCCESS(Usbd) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
}

/* The port number of a port request, 0 when it is not one of ours. */
static ULONG
OhciPortOf(POHCI_CONTROLLER Hc, PUSB_DEFAULT_PIPE_SETUP_PACKET Setup)
{
    ULONG port = Setup->wIndex.W & 0xFF;

    return (port >= 1 && port <= Hc->NumPorts) ? port : 0;
}

static BOOLEAN
OhciAnyPortChange(POHCI_CONTROLLER Hc)
{
    ULONG i;

    for (i = 1; i <= Hc->NumPorts; i++)
        if (OhciRead(Hc, OHCI_RH_PORT_STATUS(i)) & OHCI_PS_CHANGE_MASK)
            return TRUE;
    return (OhciRead(Hc, OHCI_RH_STATUS) & OHCI_RHS_OCIC) != 0;
}

/*
 * One entry in the port event ring: code in bits 31:24, selector or
 * argument in 23:16, milliseconds (interrupt time, low 16 bits) in 15:0.
 */
VOID
OhciHist(POHCI_CONTROLLER Hc, ULONG Code, ULONG Arg, ULONG PortStatus)
{
    ULONG i = (ULONG)InterlockedIncrement(&Hc->HistNext) - 1;
    ULONG ms = (ULONG)(KeQueryInterruptTime() / 10000);

    i %= OHCI_HIST_COUNT;
    Hc->Hist[i][0] = (Code << 24) | ((Arg & 0xFF) << 16) | (ms & 0xFFFF);
    Hc->Hist[i][1] = PortStatus;
}

/*
 * Hc->Lock held. TRUE when a port has a change bit that the hub has not
 * been told about yet. RHSC stays masked while any change bit is set
 * (it would fire again at once), so a change raised during that time,
 * PRSC at the end of a port reset above all, is only seen here: the
 * 100 ms watchdog and the reset timer call this, as Linux polls the root
 * hub while RHSC is masked.
 */
BOOLEAN
OhciRootHubNewChanges(POHCI_CONTROLLER Hc)
{
    BOOLEAN news = FALSE;
    ULONG i, ch;

    for (i = 1; i <= Hc->NumPorts; i++) {
        ch = OhciRead(Hc, OHCI_RH_PORT_STATUS(i)) & OHCI_PS_CHANGE_MASK;
        if (ch & ~Hc->ToldChange[i])
            news = TRUE;
        Hc->ToldChange[i] = ch;
    }
    return news;
}

/* After SetPortFeature(PORT_RESET): every 10 ms until PRS clears. */
VOID
OhciEvtResetTimer(WDFTIMER Timer)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(WdfTimerGetParentObject(Timer))->Hc;
    BOOLEAN notify = FALSE, again = FALSE;
    ULONG i, ps = 0;

    WdfSpinLockAcquire(Hc->Lock);
    if (Hc->Started && !Hc->Storm) {
        for (i = 1; i <= Hc->NumPorts; i++) {
            ULONG p = OhciRead(Hc, OHCI_RH_PORT_STATUS(i));
            if (p & OHCI_PS_PRS) {
                again = TRUE;
                ps = p;
            }
        }
        if (OhciRootHubNewChanges(Hc))
            notify = TRUE;
        if (!again)
            ps = OhciRead(Hc, OHCI_RH_PORT_STATUS(1));
        if (again && ++Hc->ResetPolls >= 50) {
            again = FALSE;
            OhciHist(Hc, OHCI_HIST_RESET_TIMEOUT, 0, ps);
        } else if (!again) {
            OhciHist(Hc, OHCI_HIST_RESET_DONE, notify, ps);
        }
    }
    WdfSpinLockRelease(Hc->Lock);

    if (notify && Hc->RootHub != NULL) {
        Hc->PortNotifies++;
        UcxRootHubPortChanged(Hc->RootHub);
    }
    if (again)
        WdfTimerStart(Timer, WDF_REL_TIMEOUT_IN_MS(10));
}

/* RHSC back on once every change bit has been cleared. Hc->Lock held. */
VOID
OhciRootHubRecheckRhsc(POHCI_CONTROLLER Hc)
{
    if (!Hc->Started || Hc->Storm || !Hc->RhscMasked || OhciAnyPortChange(Hc))
        return;
    Hc->RhscMasked = FALSE;
    OhciWrite(Hc, OHCI_INTERRUPT_STATUS, OHCI_INT_RHSC);
    OhciWrite(Hc, OHCI_INTERRUPT_ENABLE, OHCI_INT_RHSC);
}

static BOOLEAN
OhciAccessible(POHCI_CONTROLLER Hc)
{
    return Hc->Started && OhciRead(Hc, OHCI_REVISION) != 0xFFFFFFFF;
}

static VOID
OhciEvtClearHubFeature(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromRootHub(RootHub);
    PURB urb = (PURB)OhciArg1(Request);
    PUSB_DEFAULT_PIPE_SETUP_PACKET s = OhciSetup(urb);

    if (s->wValue.W == HUB_C_HUB_OVER_CURRENT) {
        if (OhciAccessible(Hc))
            OhciWrite(Hc, OHCI_RH_STATUS, OHCI_RHS_OCIC);
        OhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
        return;
    }
    if (s->wValue.W == HUB_C_HUB_LOCAL_POWER) {
        OhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
        return;
    }
    OhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
}

static VOID
OhciEvtSetHubFeature(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    UNREFERENCED_PARAMETER(RootHub);
    OhciHubComplete(Request, (PURB)OhciArg1(Request), USBD_STATUS_STALL_PID);
}

static VOID
OhciEvtGetHubStatus(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromRootHub(RootHub);
    PURB urb = (PURB)OhciArg1(Request);
    PULONG out = (PULONG)OhciUrbBuffer(urb, sizeof(ULONG));
    ULONG rhs;

    if (out == NULL) {
        OhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
        return;
    }
    rhs = OhciAccessible(Hc) ? OhciRead(Hc, OHCI_RH_STATUS) : 0;
    /* wHubStatus: local power (0, never lost here), over-current (1); changes above. */
    *out = ((rhs & OHCI_RHS_OCI) ? 0x2 : 0) | ((rhs & OHCI_RHS_OCIC) ? 0x20000 : 0);
    urb->UrbControlTransfer.TransferBufferLength = sizeof(ULONG);
    OhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
}

static VOID
OhciEvtGetPortStatus(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromRootHub(RootHub);
    PURB urb = (PURB)OhciArg1(Request);
    PUSB_DEFAULT_PIPE_SETUP_PACKET s = OhciSetup(urb);
    ULONG port = OhciPortOf(Hc, s);
    PULONG out = (PULONG)OhciUrbBuffer(urb, sizeof(ULONG));
    ULONG ps;

    if (Hc->Stage < OHCI_STAGE_RH_PORT_STATUS)
        OhciMark(Hc, OHCI_STAGE_RH_PORT_STATUS);

    if (port == 0 || out == NULL || s->wValue.W != 0) {
        OhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
        return;
    }
    if (!OhciAccessible(Hc)) {
        OhciHubComplete(Request, urb, USBD_STATUS_DEVICE_GONE);
        return;
    }

    ps = OhciRead(Hc, OHCI_RH_PORT_STATUS(port));
    ps &= OHCI_PS_STATUS_MASK | OHCI_PS_CHANGE_MASK;
    /* Ports without power switching are always powered. */
    if (Hc->RhDescA & OHCI_RHA_NPS)
        ps |= OHCI_PS_PPS;
    if (ps != Hc->HistLastPs) {
        Hc->HistLastPs = ps;
        OhciHist(Hc, OHCI_HIST_GET_STATUS, port, ps);
    }
    *out = ps;
    urb->UrbControlTransfer.TransferBufferLength = sizeof(ULONG);
    OhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
}

static VOID
OhciEvtSetPortFeature(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromRootHub(RootHub);
    PURB urb = (PURB)OhciArg1(Request);
    PUSB_DEFAULT_PIPE_SETUP_PACKET s = OhciSetup(urb);
    ULONG port = OhciPortOf(Hc, s), cmd = 0;

    if (port == 0) {
        OhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
        return;
    }
    switch (s->wValue.W) {
    case PORT_ENABLE:   cmd = OHCI_PS_PES; break;
    case PORT_SUSPEND:  cmd = OHCI_PS_PSS; break;
    case PORT_RESET:    cmd = OHCI_PS_PRS; break;
    case PORT_POWER:    cmd = (Hc->RhDescA & OHCI_RHA_NPS) ? 0 : OHCI_PS_PPS; break;
    case PORT_TEST:
    case PORT_INDICATOR:
        break;
    default:
        OhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
        return;
    }
    if (!OhciAccessible(Hc)) {
        OhciHubComplete(Request, urb, USBD_STATUS_DEVICE_GONE);
        return;
    }
    if (cmd)
        OhciWrite(Hc, OHCI_RH_PORT_STATUS(port), cmd);
    OhciHist(Hc, OHCI_HIST_SET_FEATURE, s->wValue.W, OhciRead(Hc, OHCI_RH_PORT_STATUS(port)));
    if (s->wValue.W == PORT_RESET) {
        /* The controller drives reset for 10 ms, then sets PES and PRSC. */
        Hc->ResetPolls = 0;
        WdfTimerStart(Hc->ResetTimer, WDF_REL_TIMEOUT_IN_MS(15));
    }
    OhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
}

static VOID
OhciEvtClearPortFeature(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromRootHub(RootHub);
    PURB urb = (PURB)OhciArg1(Request);
    PUSB_DEFAULT_PIPE_SETUP_PACKET s = OhciSetup(urb);
    ULONG port = OhciPortOf(Hc, s), cmd = 0;

    if (port == 0) {
        OhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
        return;
    }
    switch (s->wValue.W) {
    case PORT_ENABLE:         cmd = OHCI_PS_CCS; break;    /* ClearPortEnable */
    case PORT_SUSPEND:        cmd = OHCI_PS_POCI; break;   /* ClearSuspendStatus: resume */
    case PORT_POWER:          cmd = (Hc->RhDescA & OHCI_RHA_NPS) ? 0 : OHCI_PS_LSDA; break;
    case C_PORT_CONNECTION:   cmd = OHCI_PS_CSC; break;
    case C_PORT_ENABLE:       cmd = OHCI_PS_PESC; break;
    case C_PORT_SUSPEND:      cmd = OHCI_PS_PSSC; break;
    case C_PORT_OVER_CURRENT: cmd = OHCI_PS_OCIC; break;
    case C_PORT_RESET:        cmd = OHCI_PS_PRSC; break;
    case PORT_INDICATOR:
        break;
    default:
        OhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
        return;
    }
    if (!OhciAccessible(Hc)) {
        OhciHubComplete(Request, urb, USBD_STATUS_DEVICE_GONE);
        return;
    }
    if (cmd)
        OhciWrite(Hc, OHCI_RH_PORT_STATUS(port), cmd);
    OhciHist(Hc, OHCI_HIST_CLEAR_FEATURE, s->wValue.W, OhciRead(Hc, OHCI_RH_PORT_STATUS(port)));

    WdfSpinLockAcquire(Hc->Lock);
    /* A cleared change bit may be raised again later: forget it was told. */
    Hc->ToldChange[port] &= OhciRead(Hc, OHCI_RH_PORT_STATUS(port)) & OHCI_PS_CHANGE_MASK;
    OhciRootHubRecheckRhsc(Hc);
    WdfSpinLockRelease(Hc->Lock);
    OhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
}

static VOID
OhciEvtGetPortErrorCount(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    /* A USB 3 request; there are no USB 3 ports. */
    UNREFERENCED_PARAMETER(RootHub);
    OhciHubComplete(Request, (PURB)OhciArg1(Request), USBD_STATUS_STALL_PID);
}

/*
 * UCX holds the hub's status change request and calls this after
 * UcxRootHubPortChanged. Bit n is port n, bit 0 the hub.
 */
static VOID
OhciEvtInterruptTx(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromRootHub(RootHub);
    PURB urb = (PURB)OhciArg1(Request);
    struct _URB_BULK_OR_INTERRUPT_TRANSFER *t = &urb->UrbBulkOrInterruptTransfer;
    PUCHAR map;
    ULONG len = t->TransferBufferLength, i;

    if (len == 0) {
        OhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
        return;
    }
    map = t->TransferBuffer != NULL ? (PUCHAR)t->TransferBuffer :
          t->TransferBufferMDL != NULL ?
          (PUCHAR)MmGetSystemAddressForMdlSafe(t->TransferBufferMDL,
                                               NormalPagePriority | MdlMappingNoExecute) : NULL;
    if (map == NULL) {
        OhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
        return;
    }
    RtlZeroMemory(map, len);
    if (OhciAccessible(Hc)) {
        if ((OhciRead(Hc, OHCI_RH_STATUS) & OHCI_RHS_OCIC))
            map[0] |= 1;
        for (i = 1; i <= Hc->NumPorts && i < len * 8; i++)
            if (OhciRead(Hc, OHCI_RH_PORT_STATUS(i)) & OHCI_PS_CHANGE_MASK)
                map[i / 8] |= (UCHAR)(1 << (i % 8));
    }
    OhciHist(Hc, OHCI_HIST_INTERRUPT_TX, map[0],
             Hc->NumPorts && Hc->Started ? OhciRead(Hc, OHCI_RH_PORT_STATUS(1)) : 0);
    OhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
}

static VOID
OhciEvtGetInfo(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromRootHub(RootHub);
    PROOTHUB_INFO info = (PROOTHUB_INFO)OhciArg1(Request);

    if (Hc->Stage < OHCI_STAGE_RH_INFO)
        OhciMark(Hc, OHCI_STAGE_RH_INFO);

    if (info == NULL || info->Size < sizeof(*info)) {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }
    /* The enumeration knows xHCI and software xHCI only; neither changes the hub model. */
    info->ControllerType = ControllerTypeXhci;
    info->NumberOf20Ports = (USHORT)Hc->NumPorts;
    info->NumberOf30Ports = 0;
    info->MaxU1ExitLatency = 0;
    info->MaxU2ExitLatency = 0;
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
OhciEvtGet20PortInfo(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromRootHub(RootHub);
    PROOTHUB_20PORTS_INFO info = (PROOTHUB_20PORTS_INFO)OhciArg1(Request);
    ULONG i;

    if (info == NULL || info->Size < sizeof(*info) || info->NumberOfPorts != Hc->NumPorts ||
        info->PortInfoSize < sizeof(ROOTHUB_20PORT_INFO)) {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }
    for (i = 0; i < Hc->NumPorts; i++) {
        PROOTHUB_20PORT_INFO e = info->PortInfoArray[i];
        ULONG rhb = OhciRead(Hc, OHCI_RH_DESCRIPTOR_B);

        e->PortNumber = (USHORT)(i + 1);
        e->MinorRevision = 0;
        e->HubDepth = 0;
        e->Removable = (rhb & (1u << (i + 1))) ? TriStateFalse : TriStateTrue;
        e->IntegratedHubImplemented = TriStateFalse;
        e->DebugCapable = TriStateFalse;
        e->ControllerUsb20HardwareLpmFlags.AsUchar = 0;     /* no LPM on USB 1.1 */
    }
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
OhciEvtGet30PortInfo(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    PROOTHUB_30PORTS_INFO info = (PROOTHUB_30PORTS_INFO)OhciArg1(Request);

    UNREFERENCED_PARAMETER(RootHub);
    if (info == NULL || info->Size < sizeof(*info) || info->NumberOfPorts != 0) {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

NTSTATUS
OhciRootHubCreate(POHCI_CONTROLLER Hc)
{
    UCX_ROOTHUB_CONFIG config;
    WDF_OBJECT_ATTRIBUTES attributes;
    UCXROOTHUB rootHub;
    NTSTATUS status;

    UCX_ROOTHUB_CONFIG_INIT(&config,
                            OhciEvtClearHubFeature,
                            OhciEvtClearPortFeature,
                            OhciEvtGetHubStatus,
                            OhciEvtGetPortStatus,
                            OhciEvtSetHubFeature,
                            OhciEvtSetPortFeature,
                            OhciEvtGetPortErrorCount,
                            OhciEvtInterruptTx,
                            OhciEvtGetInfo,
                            OhciEvtGet20PortInfo,
                            OhciEvtGet30PortInfo);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, OHCI_UCX_CONTEXT);
    status = UcxRootHubCreate(Hc->Ucx, &config, &attributes, &rootHub);
    if (!NT_SUCCESS(status))
        return status;
    OhciUcxContext(rootHub)->Hc = Hc;
    Hc->RootHub = rootHub;
    return STATUS_SUCCESS;
}
