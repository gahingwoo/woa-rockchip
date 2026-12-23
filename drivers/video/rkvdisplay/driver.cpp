/*
 * driver.cpp - rkvdisplay: UMDF and IddCx callbacks
 *
 * One indirect display adapter with one virtual monitor. Windows draws the
 * desktop on the GPU (the render adapter) and hands over the pictures;
 * swapchain.cpp takes them and drops them. control.cpp plugs the monitor in
 * and out. README.md has the settings and how it fits with a real display.
 *
 * Written from Microsoft's documentation of the Indirect Display Driver
 * model; no code of Microsoft's sample (MS-PL) is used.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "vdisplay.h"

static const GUID VdInterface = VD_INTERFACE_GUID;

extern "C" DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD VdDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE VdPrepare;
static EVT_WDF_DEVICE_RELEASE_HARDWARE VdRelease;
static EVT_WDF_DEVICE_D0_ENTRY VdD0Entry;
static EVT_IDD_CX_DEVICE_IO_CONTROL VdIoControl;
static EVT_IDD_CX_ADAPTER_INIT_FINISHED VdAdapterReady;
static EVT_IDD_CX_ADAPTER_COMMIT_MODES VdCommitModes;
static EVT_IDD_CX_PARSE_MONITOR_DESCRIPTION VdParseDescription;
static EVT_IDD_CX_MONITOR_GET_DEFAULT_DESCRIPTION_MODES VdDefaultModes;
static EVT_IDD_CX_MONITOR_QUERY_TARGET_MODES VdTargetModes;
static EVT_IDD_CX_MONITOR_ASSIGN_SWAPCHAIN VdAssign;
static EVT_IDD_CX_MONITOR_UNASSIGN_SWAPCHAIN VdUnassign;

/* ---- modes ---- */

static void VdSignal(unsigned Mode, UINT32 Divider, DISPLAYCONFIG_VIDEO_SIGNAL_INFO *S)
{
    VD_TIMING t;

    vd_mode_timing(Mode, &t);
    ZeroMemory(S, sizeof(*S));
    S->pixelRate = t.PixelClock;
    S->hSyncFreq.Numerator = t.PixelClock;
    S->hSyncFreq.Denominator = t.HTotal;
    S->vSyncFreq.Numerator = t.PixelClock;
    S->vSyncFreq.Denominator = t.HTotal * t.VTotal;
    S->activeSize.cx = t.Width;
    S->activeSize.cy = t.Height;
    S->totalSize.cx = t.HTotal;
    S->totalSize.cy = t.VTotal;
    S->AdditionalSignalInfo.videoStandard = 255;    /* D3DKMDT_VSS_OTHER */
    S->AdditionalSignalInfo.vSyncFreqDivider = Divider;
    S->scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;
}

static NTSTATUS VdMonitorModes(UINT Room, IDDCX_MONITOR_MODE *Modes, IDDCX_MONITOR_MODE_ORIGIN Origin, UINT *Count)
{
    *Count = vd_mode_count();
    if (Modes == nullptr || Room == 0)
        return STATUS_SUCCESS;
    if (Room < *Count)
        return STATUS_BUFFER_TOO_SMALL;
    for (unsigned i = 0; i < *Count; i++) {
        ZeroMemory(&Modes[i], sizeof(Modes[i]));
        Modes[i].Size = sizeof(Modes[i]);
        Modes[i].Origin = Origin;
        VdSignal(i, 0, &Modes[i].MonitorVideoSignalInfo);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI VdParseDescription(const IDARG_IN_PARSEMONITORDESCRIPTION *In, IDARG_OUT_PARSEMONITORDESCRIPTION *Out)
{
    int preferred = -1;

    if (In->MonitorDescription.Type == IDDCX_MONITOR_DESCRIPTION_TYPE_EDID)
        preferred = vd_edid_mode((const uint8_t *)In->MonitorDescription.pData, In->MonitorDescription.DataSize);
    /* Windows can hand in an EDID override: the modes stay the same. */
    Out->PreferredMonitorModeIdx = preferred >= 0 ? (UINT)preferred : vd_mode_default();
    return VdMonitorModes(In->MonitorModeBufferInputCount, In->pMonitorModes,
                          IDDCX_MONITOR_MODE_ORIGIN_MONITORDESCRIPTOR, &Out->MonitorModeBufferOutputCount);
}

static NTSTATUS NTAPI VdDefaultModes(IDDCX_MONITOR Monitor, const IDARG_IN_GETDEFAULTDESCRIPTIONMODES *In,
                                     IDARG_OUT_GETDEFAULTDESCRIPTIONMODES *Out)
{
    UNREFERENCED_PARAMETER(Monitor);
    Out->PreferredMonitorModeIdx = vd_mode_default();
    return VdMonitorModes(In->DefaultMonitorModeBufferInputCount, In->pDefaultMonitorModes,
                          IDDCX_MONITOR_MODE_ORIGIN_DRIVER, &Out->DefaultMonitorModeBufferOutputCount);
}

static NTSTATUS NTAPI VdTargetModes(IDDCX_MONITOR Monitor, const IDARG_IN_QUERYTARGETMODES *In,
                                    IDARG_OUT_QUERYTARGETMODES *Out)
{
    UNREFERENCED_PARAMETER(Monitor);
    Out->TargetModeBufferOutputCount = vd_mode_count();
    if (In->pTargetModes == nullptr || In->TargetModeBufferInputCount == 0)
        return STATUS_SUCCESS;
    if (In->TargetModeBufferInputCount < vd_mode_count())
        return STATUS_BUFFER_TOO_SMALL;
    for (unsigned i = 0; i < vd_mode_count(); i++) {
        IDDCX_TARGET_MODE *m = &In->pTargetModes[i];

        ZeroMemory(m, sizeof(*m));
        m->Size = sizeof(*m);
        VdSignal(i, 1, &m->TargetVideoSignalInfo.targetVideoSignalInfo);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI VdCommitModes(IDDCX_ADAPTER Adapter, const IDARG_IN_COMMITMODES *In)
{
    VD_DEV *D = VdRef(Adapter)->Dev;

    AcquireSRWLockExclusive(&D->Lock);
    D->St.Active = 0;
    D->St.ActiveWidth = D->St.ActiveHeight = D->St.ActiveMilliHz = 0;
    for (UINT i = 0; i < In->PathCount; i++) {
        const DISPLAYCONFIG_VIDEO_SIGNAL_INFO *s = &In->pPaths[i].TargetVideoSignalInfo;

        if (!(In->pPaths[i].Flags & IDDCX_PATH_FLAGS_ACTIVE))
            continue;
        D->St.Active = 1;
        D->St.ActiveWidth = s->activeSize.cx;
        D->St.ActiveHeight = s->activeSize.cy;
        if (s->vSyncFreq.Denominator != 0)
            D->St.ActiveMilliHz = (ULONG)(1000ull * s->vSyncFreq.Numerator / s->vSyncFreq.Denominator);
    }
    ReleaseSRWLockExclusive(&D->Lock);
    return STATUS_SUCCESS;
}

/* ---- adapter and swap chains ---- */

static NTSTATUS NTAPI VdAdapterReady(IDDCX_ADAPTER Adapter, const IDARG_IN_ADAPTER_INIT_FINISHED *In)
{
    VD_REF *ref = VdRef(Adapter);
    VD_DEV *D;

    /* another thread than VdAdapterInit, which may not have got this far */
    while ((D = (VD_DEV *)ReadPointerAcquire((PVOID volatile *)&ref->Dev)) == nullptr)
        Sleep(1);
    AcquireSRWLockExclusive(&D->Lock);
    D->St.AdapterStatus = In->AdapterInitStatus;
    D->AdapterReady = NT_SUCCESS(In->AdapterInitStatus);
    ReleaseSRWLockExclusive(&D->Lock);
    SetEvent(D->Wake);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI VdAssign(IDDCX_MONITOR Monitor, const IDARG_IN_SETSWAPCHAIN *In)
{
    return VdChainAssign(VdRef(Monitor)->Dev, In);
}

static NTSTATUS NTAPI VdUnassign(IDDCX_MONITOR Monitor)
{
    VdChainStop(VdRef(Monitor)->Dev);
    return STATUS_SUCCESS;
}

static NTSTATUS VdAdapterInit(VD_DEV *D)
{
    static WCHAR model[] = L"rkvdisplay", maker[] = L"woa-rockchip", name[] = L"Virtual display";
    IDDCX_ENDPOINT_VERSION ver = {};
    IDDCX_ADAPTER_CAPS caps = {};
    IDARG_IN_ADAPTER_INIT in = {};
    IDARG_OUT_ADAPTER_INIT out = {};
    WDF_OBJECT_ATTRIBUTES attr;
    NTSTATUS st;

    ver.Size = sizeof(ver);
    ver.MajorVer = 1;
    caps.Size = sizeof(caps);
    caps.MaxMonitorsSupported = 1;
    caps.EndPointDiagnostics.Size = sizeof(caps.EndPointDiagnostics);
    caps.EndPointDiagnostics.TransmissionType = IDDCX_TRANSMISSION_TYPE_WIRED_OTHER;
    caps.EndPointDiagnostics.GammaSupport = IDDCX_FEATURE_IMPLEMENTATION_NONE;
    caps.EndPointDiagnostics.pEndPointFriendlyName = name;
    caps.EndPointDiagnostics.pEndPointModelName = model;
    caps.EndPointDiagnostics.pEndPointManufacturerName = maker;
    caps.EndPointDiagnostics.pHardwareVersion = &ver;
    caps.EndPointDiagnostics.pFirmwareVersion = &ver;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, VD_REF);
    in.WdfDevice = D->Wdf;
    in.pCaps = &caps;
    in.ObjectAttributes = &attr;
    st = IddCxAdapterInitAsync(&in, &out);
    if (NT_SUCCESS(st)) {
        D->Adapter = out.AdapterObject;
        WritePointerRelease((PVOID volatile *)&VdRef(out.AdapterObject)->Dev, D);
    } else {
        AcquireSRWLockExclusive(&D->Lock);
        D->St.AdapterStatus = st;
        ReleaseSRWLockExclusive(&D->Lock);
    }
    return st;
}

/* ---- requests of tools/rkvdisplay ---- */

static VOID NTAPI VdIoControl(WDFDEVICE Device, WDFREQUEST Request, size_t OutLen, size_t InLen, ULONG Code)
{
    VD_DEV *D = VdDev(Device);
    VD_STATUS *out;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(OutLen);
    UNREFERENCED_PARAMETER(InLen);
    switch (Code) {
    case VD_IOCTL_APPLY:
        VdLoadSettings(D);
        AcquireSRWLockExclusive(&D->Lock);
        D->Starting = FALSE;
        D->GivenUp = FALSE;
        vd_fails_reset(&D->Fails, D->Set.Render == VD_RENDER_SOFTWARE);
        ReleaseSRWLockExclusive(&D->Lock);
        SetEvent(D->Wake);
        WdfRequestComplete(Request, STATUS_SUCCESS);
        return;
    case VD_IOCTL_STATUS:
        st = WdfRequestRetrieveOutputBuffer(Request, sizeof(*out), (PVOID *)&out, nullptr);
        if (!NT_SUCCESS(st))
            break;
        AcquireSRWLockShared(&D->Lock);
        *out = D->St;
        out->Version = VD_STATUS_VERSION;
        out->Mode = D->Set.Mode;
        out->Width = D->Set.Width;
        out->Height = D->Set.Height;
        out->Render = D->Set.Render;
        out->GivenUp = D->GivenUp;
        out->SoftwareForced = D->Fails.software && D->Set.Render != VD_RENDER_SOFTWARE;
        ReleaseSRWLockShared(&D->Lock);
        out->Frames = (ULONGLONG)ReadNoFence64(&D->Frames);
        WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, sizeof(*out));
        return;
    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }
    WdfRequestComplete(Request, st);
}

/* ---- device ---- */

static NTSTATUS NTAPI VdPrepare(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Translated)
{
    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Translated);
    return VdControlStart(VdDev(Device));
}

static NTSTATUS NTAPI VdRelease(WDFDEVICE Device, WDFCMRESLIST Translated)
{
    VD_DEV *D = VdDev(Device);

    UNREFERENCED_PARAMETER(Translated);
    VdControlStop(D);
    /* gone with the stopped device */
    D->Adapter = nullptr;
    D->Monitor = nullptr;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI VdD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE Previous)
{
    VD_DEV *D = VdDev(Device);

    UNREFERENCED_PARAMETER(Previous);
    /* The adapter stays valid until the device stops: not again after sleep. */
    return D->Adapter != nullptr ? STATUS_SUCCESS : VdAdapterInit(D);
}

static NTSTATUS NTAPI VdDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    IDD_CX_CLIENT_CONFIG cfg;
    IDARG_OUT_GETVERSION ver = {};
    WDFDEVICE dev;
    VD_DEV *D;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(Driver);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = VdPrepare;
    pnp.EvtDeviceReleaseHardware = VdRelease;
    pnp.EvtDeviceD0Entry = VdD0Entry;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &pnp);

    IDD_CX_CLIENT_CONFIG_INIT(&cfg);
    cfg.EvtIddCxDeviceIoControl = VdIoControl;
    cfg.EvtIddCxAdapterInitFinished = VdAdapterReady;
    cfg.EvtIddCxAdapterCommitModes = VdCommitModes;
    cfg.EvtIddCxParseMonitorDescription = VdParseDescription;
    cfg.EvtIddCxMonitorGetDefaultDescriptionModes = VdDefaultModes;
    cfg.EvtIddCxMonitorQueryTargetModes = VdTargetModes;
    cfg.EvtIddCxMonitorAssignSwapChain = VdAssign;
    cfg.EvtIddCxMonitorUnassignSwapChain = VdUnassign;
    st = IddCxDeviceInitConfig(Init, &cfg);
    if (!NT_SUCCESS(st))
        return st;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, VD_DEV);
    st = WdfDeviceCreate(&Init, &attr, &dev);
    if (!NT_SUCCESS(st))
        return st;
    D = VdDev(dev);     /* zeroed by the framework */
    D->Wdf = dev;
    InitializeSRWLock(&D->ChainLock);
    InitializeSRWLock(&D->Lock);
    D->St.AdapterStatus = STATUS_PENDING;

    st = IddCxDeviceInitialize(dev);
    if (!NT_SUCCESS(st))
        return st;
    if (NT_SUCCESS(IddCxGetVersion(&ver)))
        D->St.IddCxVersion = ver.IddCxVersion;
    return WdfDeviceCreateDeviceInterface(dev, &VdInterface, nullptr);
}

extern "C" NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;

    WDF_DRIVER_CONFIG_INIT(&cfg, VdDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
