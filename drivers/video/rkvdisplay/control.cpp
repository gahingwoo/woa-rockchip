/*
 * control.cpp - rkvdisplay: the settings, and the thread that plugs the
 * virtual monitor in and out
 *
 * All IddCxMonitorArrival and IddCxMonitorDeparture calls come from this one
 * thread; requests, device notifications and failures only wake it.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "vdisplay.h"

static const GUID GuidMonitor =         /* GUID_DEVINTERFACE_MONITOR */
    { 0xe6f07b5f, 0xee97, 0x4a90, { 0xb0, 0x76, 0x33, 0xf5, 0x7b, 0xf4, 0xea, 0xa7 } };
static const GUID GuidDisplayAdapter =  /* GUID_DISPLAY_DEVICE_ARRIVAL */
    { 0x1ca05180, 0xa699, 0x450a, { 0x9a, 0x0c, 0xde, 0x4f, 0xbe, 0x3d, 0xdd, 0x89 } };
/* The virtual monitor is its own container: nothing else is inside it. */
static const GUID VdContainer =
    { 0x5e2d3c0a, 0x9f41, 0x4d1b, { 0x8a, 0x6e, 0x0b, 0x77, 0x31, 0x9c, 0x52, 0xe4 } };

static ULONG VdValue(WDFKEY Key, PCWSTR Name, ULONG Default)
{
    UNICODE_STRING n;
    ULONG v;

    n.Buffer = const_cast<PWSTR>(Name);
    n.Length = (USHORT)(wcslen(Name) * sizeof(WCHAR));
    n.MaximumLength = n.Length + sizeof(WCHAR);
    return NT_SUCCESS(WdfRegistryQueryULong(Key, &n, &v)) ? v : Default;
}

void VdLoadSettings(VD_DEV *D)
{
    VD_SETTINGS s = { VD_MODE_OFF, 1920, 1080, VD_RENDER_GPU };
    WDFKEY key;

    if (NT_SUCCESS(WdfDeviceOpenRegistryKey(D->Wdf, PLUGPLAY_REGKEY_DEVICE, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        s.Mode = VdValue(key, VD_VALUE_MODE, VD_MODE_OFF);
        s.Width = VdValue(key, VD_VALUE_WIDTH, 1920);
        s.Height = VdValue(key, VD_VALUE_HEIGHT, 1080);
        s.Render = VdValue(key, VD_VALUE_RENDER, VD_RENDER_GPU);
        WdfRegistryClose(key);
    }
    if (s.Mode > VD_MODE_AUTO)
        s.Mode = VD_MODE_OFF;
    if (s.Render > VD_RENDER_SOFTWARE)
        s.Render = VD_RENDER_GPU;
    if (vd_mode_find(s.Width, s.Height) < 0) {
        s.Width = 1920;
        s.Height = 1080;
    }
    AcquireSRWLockExclusive(&D->Lock);
    D->Set = s;
    ReleaseSRWLockExclusive(&D->Lock);
}

/* A swap chain failed. Decides what comes next; the control thread does it. */
void VdFailed(VD_DEV *D, ULONG Step, HRESULT Hr, BOOL Software)
{
    AcquireSRWLockExclusive(&D->Lock);
    D->St.LastError = Hr;
    D->St.LastErrorStep = Step;
    D->St.Failures++;
    if (vd_fail(&D->Fails, GetTickCount64(), Software) == VD_GIVE_UP)
        D->GivenUp = TRUE;
    ReleaseSRWLockExclusive(&D->Lock);
    SetEvent(D->Wake);
}

/* Monitors Windows has now, without ours and without those of remote sessions. */
static ULONG VdRealMonitors()
{
    ULONG len = 0, n = 0;
    WCHAR *list = nullptr;
    CONFIGRET cr;

    do {
        if (list != nullptr)
            HeapFree(GetProcessHeap(), 0, list);
        list = nullptr;
        cr = CM_Get_Device_Interface_List_SizeW(&len, const_cast<GUID *>(&GuidMonitor), nullptr,
                                                CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
        if (cr != CR_SUCCESS || len < 2)
            return 0;
        list = (WCHAR *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, len * sizeof(WCHAR));
        if (list == nullptr)
            return 0;
        cr = CM_Get_Device_Interface_ListW(const_cast<GUID *>(&GuidMonitor), nullptr, list, len,
                                           CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    } while (cr == CR_BUFFER_SMALL);

    for (WCHAR *p = list; cr == CR_SUCCESS && *p != 0; p += wcslen(p) + 1) {
        WCHAR id[MAX_DEVICE_ID_LEN];
        ULONG size = sizeof(id);
        DEVPROPTYPE type;
        DEVINST node, parent;
        static const DEVPROPKEY instance =      /* DEVPKEY_Device_InstanceId */
            { { 0x78c34fc8, 0x104a, 0x4aca, { 0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57 } }, 256 };

        /* \\?\DISPLAY#RKV5602#... */
        if (_wcsnicmp(p + 4, VD_EDID_PREFIX, ARRAYSIZE(VD_EDID_PREFIX) - 1) == 0)
            continue;
        if (CM_Get_Device_Interface_PropertyW(p, &instance, &type, (PBYTE)id, &size, 0) == CR_SUCCESS &&
            CM_Locate_DevNodeW(&node, id, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
            CM_Get_Parent(&parent, node, 0) == CR_SUCCESS &&
            CM_Get_Device_IDW(parent, id, ARRAYSIZE(id), 0) == CR_SUCCESS &&
            _wcsnicmp(id, L"SWD\\REMOTEDISPLAYENUM", 21) == 0)
            continue;
        n++;
    }
    HeapFree(GetProcessHeap(), 0, list);
    return n;
}

static NTSTATUS VdPlugIn(VD_DEV *D, ULONG Mode)
{
    UINT8 edid[VD_EDID_SIZE];
    IDDCX_MONITOR_INFO info = {};
    IDARG_IN_MONITORCREATE in = {};
    IDARG_OUT_MONITORCREATE out = {};
    IDARG_OUT_MONITORARRIVAL arrival = {};
    WDF_OBJECT_ATTRIBUTES attr;
    NTSTATUS st;

    vd_edid_make(Mode, edid);
    info.Size = sizeof(info);
    info.MonitorType = DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI;
    info.ConnectorIndex = 0;
    info.MonitorContainerId = VdContainer;
    info.MonitorDescription.Size = sizeof(info.MonitorDescription);
    info.MonitorDescription.Type = IDDCX_MONITOR_DESCRIPTION_TYPE_EDID;
    info.MonitorDescription.DataSize = sizeof(edid);
    info.MonitorDescription.pData = edid;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, VD_REF);
    in.ObjectAttributes = &attr;
    in.pMonitorInfo = &info;
    st = IddCxMonitorCreate(D->Adapter, &in, &out);
    if (!NT_SUCCESS(st))
        return st;
    VdRef(out.MonitorObject)->Dev = D;
    st = IddCxMonitorArrival(out.MonitorObject, &arrival);
    if (!NT_SUCCESS(st)) {
        WdfObjectDelete(out.MonitorObject);
        return st;
    }
    D->Monitor = out.MonitorObject;
    D->MonitorMode = Mode;
    return st;
}

static NTSTATUS VdUnplug(VD_DEV *D)
{
    NTSTATUS st = IddCxMonitorDeparture(D->Monitor);

    D->Monitor = nullptr;
    VdChainRelease(D);
    AcquireSRWLockExclusive(&D->Lock);
    D->St.Active = 0;
    D->St.ActiveWidth = D->St.ActiveHeight = D->St.ActiveMilliHz = 0;
    ReleaseSRWLockExclusive(&D->Lock);
    return st;
}

static DWORD WINAPI VdControl(PVOID Arg)
{
    VD_DEV *D = (VD_DEV *)Arg;
    HANDLE ev[2] = { D->Stop, D->Wake };
    VD_POLICY p = {};
    LUID asked = {};
    BOOL first = TRUE;
    uint32_t wait = VD_FOREVER;

    p.started = p.changed = GetTickCount64();
    while (WaitForMultipleObjects(2, ev, FALSE, wait) != WAIT_OBJECT_0) {
        VD_SETTINGS set;
        BOOL ready, software;
        NTSTATUS st = STATUS_SUCCESS;
        LUID luid;
        ULONG mode;
        int want;

        AcquireSRWLockShared(&D->Lock);
        set = D->Set;
        ready = D->AdapterReady;
        p.given_up = D->GivenUp;
        p.starting = D->Starting;
        software = D->Fails.software || set.Render == VD_RENDER_SOFTWARE;
        ReleaseSRWLockShared(&D->Lock);
        wait = VD_FOREVER;
        if (!ready)
            continue;

        p.mode = (int)set.Mode;
        p.now = GetTickCount64();
        p.connected = D->Monitor != nullptr;
        if (set.Mode != VD_MODE_OFF) {
            ULONG real = VdRealMonitors();

            if (first || (real != 0) != (p.real != 0)) {
                if (!first)
                    p.changed = p.now;
                first = FALSE;
            }
            p.real = real;
        }
        want = vd_want(&p, &wait);

        mode = (ULONG)vd_mode_find(set.Width, set.Height);
        if (D->Monitor != nullptr && (!want || mode != D->MonitorMode)) {
            st = VdUnplug(D);
            if (want)
                wait = 500;     /* back with the other size after this */
        } else if (want) {
            /*
             * Ask for the GPU before the monitor comes, and again when it
             * was restarted (its LUID is new then). No GPU yet: Windows
             * chooses, and the arrival of one wakes this thread.
             */
            if (VdFindAdapter(software, &luid) &&
                (luid.LowPart != asked.LowPart || luid.HighPart != asked.HighPart)) {
                IDARG_IN_ADAPTERSETRENDERADAPTER in = {};

                in.PreferredRenderAdapter = luid;
                IddCxAdapterSetRenderAdapter(D->Adapter, &in);
                asked = luid;
            }
            if (D->Monitor == nullptr) {
                st = VdPlugIn(D, mode);
                if (!NT_SUCCESS(st))
                    wait = 5000;
            }
        }
        /*
         * A lost notification, or a GPU that DXGI shows a moment after its
         * arrival, must not last: look again every 10 s.
         */
        if (set.Mode != VD_MODE_OFF && !p.given_up && wait > 10000)
            wait = 10000;

        AcquireSRWLockExclusive(&D->Lock);
        D->St.Connected = D->Monitor != nullptr;
        D->St.MonitorStatus = st;
        D->St.RealMonitors = p.real;
        ReleaseSRWLockExclusive(&D->Lock);
    }
    return 0;
}

static DWORD CALLBACK VdNotify(HCMNOTIFICATION Notify, PVOID Context, CM_NOTIFY_ACTION Action,
                               PCM_NOTIFY_EVENT_DATA Data, DWORD Size)
{
    UNREFERENCED_PARAMETER(Notify);
    UNREFERENCED_PARAMETER(Action);
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(Size);
    SetEvent(((VD_DEV *)Context)->Wake);
    return ERROR_SUCCESS;
}

static void VdWatch(VD_DEV *D, const GUID *Class, HCMNOTIFICATION *Notify)
{
    CM_NOTIFY_FILTER f = {};

    f.cbSize = sizeof(f);
    f.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
    f.u.DeviceInterface.ClassGuid = *Class;
    if (CM_Register_Notification(&f, D, VdNotify, Notify) != CR_SUCCESS)
        *Notify = nullptr;      /* VdControl still looks every 10 s */
}

NTSTATUS VdControlStart(VD_DEV *D)
{
    VdLoadSettings(D);
    AcquireSRWLockExclusive(&D->Lock);
    D->Starting = TRUE;
    D->AdapterReady = FALSE;
    D->GivenUp = FALSE;
    vd_fails_reset(&D->Fails, D->Set.Render == VD_RENDER_SOFTWARE);
    ReleaseSRWLockExclusive(&D->Lock);
    AcquireSRWLockExclusive(&D->ChainLock);
    D->Closing = FALSE;
    ReleaseSRWLockExclusive(&D->ChainLock);

    D->Stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (D->Wake == nullptr)
        D->Wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (D->Stop != nullptr && D->Wake != nullptr)
        D->Thread = CreateThread(nullptr, 0, VdControl, D, 0, nullptr);
    if (D->Thread == nullptr)
        return STATUS_INSUFFICIENT_RESOURCES;   /* VdControlStop follows */
    VdWatch(D, &GuidMonitor, &D->NotifyMonitor);
    VdWatch(D, &GuidDisplayAdapter, &D->NotifyAdapter);
    return STATUS_SUCCESS;
}

void VdControlStop(VD_DEV *D)
{
    /* waits for a callback that is running */
    if (D->NotifyMonitor != nullptr)
        CM_Unregister_Notification(D->NotifyMonitor);
    if (D->NotifyAdapter != nullptr)
        CM_Unregister_Notification(D->NotifyAdapter);
    D->NotifyMonitor = D->NotifyAdapter = nullptr;
    if (D->Thread != nullptr) {
        SetEvent(D->Stop);
        WaitForSingleObject(D->Thread, INFINITE);
        CloseHandle(D->Thread);
        D->Thread = nullptr;
    }
    AcquireSRWLockExclusive(&D->ChainLock);
    D->Closing = TRUE;
    ReleaseSRWLockExclusive(&D->ChainLock);
    VdChainRelease(D);
    /* Wake stays: a late IddCx callback may still set it. */
    if (D->Stop != nullptr)
        CloseHandle(D->Stop);
    D->Stop = nullptr;
}
