/*
 * rtkbtusb.sys - loads the Realtek RTL8852B Bluetooth patch, below BthUsb
 *
 * A KMDF lower filter on the radio's USB device (USB\VID_0BDA&PID_B85B on
 * the TaishanPi 4M's RTL8852BE). The inbox BthUsb stays the function
 * driver; this filter only does what Linux's btusb + btrtl do before the
 * stack starts: when the controller still runs its ROM (LMP subversion
 * 0x8852), it reads the ROM version (0xFC6D) and key id (0xFC61), builds
 * the image from rtl8852bu_fw.bin (+ rtl8852bu_config.bin, rtkfw.c) and
 * sends it with 0xFC20 in 252-byte fragments. Then it deconfigures the
 * device again, so BthUsb starts it as if nobody had been there.
 *
 * HCI goes the USB Bluetooth way: commands as class requests on EP0,
 * events from the interrupt IN endpoint, one maximum-size packet at a time.
 *
 * Nothing here fails the device: without the files, or when the download
 * goes wrong, BthUsb still starts, on the ROM. What happened is in the
 * device's hardware key (Device Parameters): FwLoaded, LastStep,
 * LastStatus, LmpSubverBefore/After, RomVersion, KeyId, FwBytes.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <ntddk.h>
#include <ntstrsafe.h>
#include <wdf.h>
#include <usb.h>
#include <wdfusb.h>

#include "rtkfw.h"

#define RTK_TAG             'tbkR'
#define RTK_TIMEOUT_MS      1000
#define RTK_EVT_MAX         (2 + 255)
#define RTK_FW_NAME         L"rtl8852bu_fw.bin"
#define RTK_CFG_NAME        L"rtl8852bu_config.bin"
#define RTK_FW_DIR_DEFAULT  L"\\SystemRoot\\System32\\drivers\\rtl_bt"

/* LastStep: how far the last start got */
enum {
    STEP_START = 1,         /* PrepareHardware entered */
    STEP_USB,               /* USB target, configuration, interrupt pipe */
    STEP_VERSION,           /* Read Local Version */
    STEP_ALREADY,           /* not the ROM: patched already, nothing to do */
    STEP_ROMVER,            /* 0xFC6D */
    STEP_KEYID,             /* 0xFC61 */
    STEP_FILES,             /* firmware files read */
    STEP_BUILD,             /* image built */
    STEP_DOWNLOAD,          /* 0xFC20 fragments */
    STEP_VERIFY,            /* Read Local Version after the download */
    STEP_DONE,              /* patched, device deconfigured */
    STEP_SKIPPED,           /* Enable = 0 */
};

typedef struct _RTK_CTX {
    WDFUSBDEVICE    usb;
    WDFUSBPIPE      evtPipe;
    ULONG           evtMax;
    PUCHAR          cmd;    /* nonpaged, 3 + 255 */
    PUCHAR          pkt;    /* nonpaged, one interrupt packet */
    UCHAR           evt[RTK_EVT_MAX];
} RTK_CTX, *PRTK_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RTK_CTX, RtkGetCtx)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD RtkDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE RtkPrepareHardware;
EVT_WDF_OBJECT_CONTEXT_CLEANUP RtkCleanup;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(PAGE, RtkDeviceAdd)
#pragma alloc_text(PAGE, RtkPrepareHardware)
#endif

/* ------------------------------------------------------------ registry */

static VOID
RtkSetDword(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_ ULONG Value)
{
    UNICODE_STRING n;

    if (Key != NULL) {
        RtlInitUnicodeString(&n, Name);
        (VOID)WdfRegistryAssignULong(Key, &n, Value);
    }
}

static ULONG
RtkGetDword(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_ ULONG Default)
{
    UNICODE_STRING n;
    ULONG v;

    if (Key == NULL) {
        return Default;
    }
    RtlInitUnicodeString(&n, Name);
    return NT_SUCCESS(WdfRegistryQueryULong(Key, &n, &v)) ? v : Default;
}

/* ------------------------------------------------------------ files */

static NTSTATUS
RtkLoadFile(_In_ PCUNICODE_STRING Dir, _In_ PCWSTR Name, _Outptr_result_bytebuffer_(*Length) PUCHAR *Data,
            _Out_ PULONG Length)
{
    DECLARE_UNICODE_STRING_SIZE(path, 300);
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    FILE_STANDARD_INFORMATION info;
    HANDLE file = NULL;
    PUCHAR buf = NULL;
    NTSTATUS status;

    *Data = NULL;
    *Length = 0;
    status = RtlUnicodeStringCopy(&path, Dir);
    if (NT_SUCCESS(status)) {
        status = RtlUnicodeStringCatString(&path, L"\\");
    }
    if (NT_SUCCESS(status)) {
        status = RtlUnicodeStringCatString(&path, Name);
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }
    InitializeObjectAttributes(&oa, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    status = ZwCreateFile(&file, GENERIC_READ | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL, 0);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = ZwQueryInformationFile(file, &iosb, &info, sizeof(info), FileStandardInformation);
    if (NT_SUCCESS(status) && (info.EndOfFile.QuadPart <= 0 || info.EndOfFile.QuadPart > RTK_FW_MAX_BYTES)) {
        status = STATUS_INVALID_IMAGE_FORMAT;
    }
    if (NT_SUCCESS(status)) {
        buf = (PUCHAR)ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)info.EndOfFile.QuadPart, RTK_TAG);
        if (buf == NULL) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    if (NT_SUCCESS(status)) {
        status = ZwReadFile(file, NULL, NULL, NULL, &iosb, buf, (ULONG)info.EndOfFile.QuadPart, NULL, NULL);
        if (NT_SUCCESS(status) && iosb.Information != (ULONG_PTR)info.EndOfFile.QuadPart) {
            status = STATUS_END_OF_FILE;
        }
        if (NT_SUCCESS(status)) {
            *Data = buf;
            *Length = (ULONG)info.EndOfFile.QuadPart;
        } else {
            ExFreePoolWithTag(buf, RTK_TAG);
        }
    }
    ZwClose(file);
    return status;
}

/* ------------------------------------------------------------ HCI over USB */

static NTSTATUS
RtkUsbOpen(_In_ WDFDEVICE Device, _In_ PRTK_CTX Ctx)
{
    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS cfg;
    WDF_USB_PIPE_INFORMATION pi;
    WDFUSBINTERFACE intf;
    NTSTATUS status;
    UCHAR i, n;

    if (Ctx->usb == NULL) {
        status = WdfUsbTargetDeviceCreate(Device, WDF_NO_OBJECT_ATTRIBUTES, &Ctx->usb);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }
    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_MULTIPLE_INTERFACES(&cfg, 0, NULL);
    status = WdfUsbTargetDeviceSelectConfig(Ctx->usb, WDF_NO_OBJECT_ATTRIBUTES, &cfg);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    Ctx->evtPipe = NULL;
    intf = WdfUsbTargetDeviceGetInterface(Ctx->usb, 0);
    if (intf == NULL) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    n = WdfUsbInterfaceGetNumConfiguredPipes(intf);
    for (i = 0; i < n; i++) {
        WDFUSBPIPE p;

        WDF_USB_PIPE_INFORMATION_INIT(&pi);
        p = WdfUsbInterfaceGetConfiguredPipe(intf, i, &pi);
        if (pi.PipeType == WdfUsbPipeTypeInterrupt && WdfUsbTargetPipeIsInEndpoint(p)) {
            Ctx->evtPipe = p;
            Ctx->evtMax = pi.MaximumPacketSize;
            break;
        }
    }
    if (Ctx->evtPipe == NULL || Ctx->evtMax == 0 || Ctx->evtMax > 64) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    return STATUS_SUCCESS;
}

static VOID
RtkUsbClose(_In_ PRTK_CTX Ctx)
{
    WDF_USB_DEVICE_SELECT_CONFIG_PARAMS cfg;

    if (Ctx->usb != NULL) {
        /* back to unconfigured: BthUsb selects its configuration itself */
        WDF_USB_DEVICE_SELECT_CONFIG_PARAMS_INIT_DECONFIG(&cfg);
        (VOID)WdfUsbTargetDeviceSelectConfig(Ctx->usb, WDF_NO_OBJECT_ATTRIBUTES, &cfg);
    }
    Ctx->evtPipe = NULL;
}

static NTSTATUS
RtkSendCmd(_In_ PRTK_CTX Ctx, _In_ USHORT Op, _In_reads_bytes_opt_(Len) const UCHAR *Param, _In_ UCHAR Len)
{
    WDF_USB_CONTROL_SETUP_PACKET setup;
    WDF_MEMORY_DESCRIPTOR md;
    WDF_REQUEST_SEND_OPTIONS opts;
    ULONG sent = 0;
    NTSTATUS status;

    Ctx->cmd[0] = (UCHAR)(Op & 0xFF);
    Ctx->cmd[1] = (UCHAR)(Op >> 8);
    Ctx->cmd[2] = Len;
    if (Len != 0) {
        RtlCopyMemory(Ctx->cmd + 3, Param, Len);
    }
    /* bmRequestType 0x20 (class, device), bRequest 0: the HCI command pipe */
    WDF_USB_CONTROL_SETUP_PACKET_INIT_CLASS(&setup, BmRequestHostToDevice, BmRequestToDevice, 0, 0, 0);
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&md, Ctx->cmd, 3u + Len);
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opts, WDF_REL_TIMEOUT_IN_MS(RTK_TIMEOUT_MS));
    status = WdfUsbTargetDeviceSendControlTransferSynchronously(Ctx->usb, NULL, &opts, &setup, &md, &sent);
    if (NT_SUCCESS(status) && sent != 3u + Len) {
        status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return status;
}

/* One whole HCI event into Ctx->evt, packet by packet; *Len its length. */
static NTSTATUS
RtkReadEvent(_In_ PRTK_CTX Ctx, _Out_ PULONG Len)
{
    WDF_MEMORY_DESCRIPTOR md;
    WDF_REQUEST_SEND_OPTIONS opts;
    ULONG have = 0, got, want = 2, empty = 0;
    NTSTATUS status;

    *Len = 0;
    while (have < want) {
        got = 0;
        WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&md, Ctx->pkt, Ctx->evtMax);
        WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
        WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opts, WDF_REL_TIMEOUT_IN_MS(RTK_TIMEOUT_MS));
        status = WdfUsbTargetPipeReadSynchronously(Ctx->evtPipe, NULL, &opts, &md, &got);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (got == 0) {
            if (++empty > 16) {
                return STATUS_DEVICE_PROTOCOL_ERROR;    /* nothing but empty packets */
            }
            continue;
        }
        if (have + got > sizeof(Ctx->evt)) {
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        RtlCopyMemory(Ctx->evt + have, Ctx->pkt, got);
        have += got;
        if (have >= 2) {
            want = 2u + Ctx->evt[1];
        }
    }
    if (have != want) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    *Len = have;
    return STATUS_SUCCESS;
}

/*
 * Sends a command and waits for its Command Complete. *Ret points at the
 * return parameters (status first, as btrtl's skb->data), *RetLen their
 * length. Other events in between are dropped; a Command Status for this
 * opcode with an error ends the wait.
 */
static NTSTATUS
RtkCmd(_In_ PRTK_CTX Ctx, _In_ USHORT Op, _In_reads_bytes_opt_(Len) const UCHAR *Param, _In_ UCHAR Len,
       _Outptr_result_bytebuffer_(*RetLen) const UCHAR **Ret, _Out_ PULONG RetLen)
{
    ULONG n, tries;
    NTSTATUS status;

    *Ret = NULL;
    *RetLen = 0;
    status = RtkSendCmd(Ctx, Op, Param, Len);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    for (tries = 0; tries < 8; tries++) {
        status = RtkReadEvent(Ctx, &n);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (Ctx->evt[0] == 0x0E && n >= 6 && Ctx->evt[3] == (UCHAR)(Op & 0xFF) && Ctx->evt[4] == (UCHAR)(Op >> 8)) {
            *Ret = Ctx->evt + 5;
            *RetLen = n - 5;
            return STATUS_SUCCESS;
        }
        /* Command Status: 0F 04 status ncmd opcode */
        if (Ctx->evt[0] == 0x0F && n >= 6 && Ctx->evt[4] == (UCHAR)(Op & 0xFF) && Ctx->evt[5] == (UCHAR)(Op >> 8)
            && Ctx->evt[2] != 0) {
            return STATUS_NOT_SUPPORTED;
        }
    }
    return STATUS_IO_TIMEOUT;
}

/* HCI Read Local Version: hci_ver, hci_rev, lmp_subver */
static NTSTATUS
RtkLocalVersion(_In_ PRTK_CTX Ctx, _Out_ PUCHAR HciVer, _Out_ PUSHORT HciRev, _Out_ PUSHORT LmpSubver)
{
    const UCHAR *r;
    ULONG rl;
    NTSTATUS status;

    *HciVer = 0;
    *HciRev = 0;
    *LmpSubver = 0;
    status = RtkCmd(Ctx, 0x1001, NULL, 0, &r, &rl);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    /* status, hci_ver, hci_rev(2), lmp_ver, manufacturer(2), lmp_subver(2) */
    if (rl != 9 || r[0] != 0) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    *HciVer = r[1];
    *HciRev = (USHORT)(r[2] | (r[3] << 8));
    *LmpSubver = (USHORT)(r[7] | (r[8] << 8));
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------ the download */

static NTSTATUS
RtkPatch(_In_ PRTK_CTX Ctx, _In_ WDFKEY Key)
{
    static const UCHAR secProj[5] = { 0x10, 0xA4, 0xAD, 0x00, 0xB0 }; /* btrtl RTL_SEC_PROJ */
    DECLARE_UNICODE_STRING_SIZE(dir, 200);
    UNICODE_STRING valueName;
    PUCHAR fw = NULL, cfg = NULL, img = NULL;
    ULONG fwLen = 0, cfgLen = 0, rl, i, count;
    rtk_u32 imgLen = 0, imgLen2 = 0;
    const UCHAR *r;
    UCHAR hciVer, rom, keyId;
    USHORT hciRev, subver;
    RTK_FW_INFO info;
    NTSTATUS status;
    int rc;

    RtkSetDword(Key, L"LastStep", STEP_VERSION);
    status = RtkLocalVersion(Ctx, &hciVer, &hciRev, &subver);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    RtkSetDword(Key, L"LmpSubverBefore", subver);
    RtkSetDword(Key, L"HciRevBefore", hciRev);
    /* btrtl's 8852B entry: lmp_subver 0x8852, hci_rev 0xb, hci_ver 0xb */
    if (subver != RTK_ROM_LMP_8852A || hciRev != 0xB || hciVer != 0xB) {
        RtkSetDword(Key, L"LastStep", STEP_ALREADY);
        RtkSetDword(Key, L"LmpSubverAfter", subver);
        RtkSetDword(Key, L"FwLoaded", subver != RTK_ROM_LMP_8852A ? 1 : 0);
        return STATUS_SUCCESS;
    }

    RtkSetDword(Key, L"LastStep", STEP_ROMVER);
    status = RtkCmd(Ctx, 0xFC6D, NULL, 0, &r, &rl);
    if (NT_SUCCESS(status) && (rl != 2 || r[0] != 0)) {
        status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }
    rom = r[1];
    RtkSetDword(Key, L"RomVersion", rom);

    RtkSetDword(Key, L"LastStep", STEP_KEYID);
    status = RtkCmd(Ctx, 0xFC61, secProj, sizeof(secProj), &r, &rl);
    if (NT_SUCCESS(status) && (rl != 3 || r[0] != 0)) {
        status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }
    keyId = r[1];
    RtkSetDword(Key, L"KeyId", keyId);

    RtkSetDword(Key, L"LastStep", STEP_FILES);
    RtlInitUnicodeString(&valueName, L"FirmwareDir");
    if (Key == NULL || !NT_SUCCESS(WdfRegistryQueryUnicodeString(Key, &valueName, NULL, &dir)) || dir.Length == 0) {
        RtlInitUnicodeString(&valueName, RTK_FW_DIR_DEFAULT);
        RtlCopyUnicodeString(&dir, &valueName);
    }
    status = RtkLoadFile(&dir, RTK_FW_NAME, &fw, &fwLen);
    if (!NT_SUCCESS(status)) {
        goto out;
    }
    /* optional, as in btrtl for the 8852B */
    if (!NT_SUCCESS(RtkLoadFile(&dir, RTK_CFG_NAME, &cfg, &cfgLen))) {
        cfg = NULL;
        cfgLen = 0;
    }

    RtkSetDword(Key, L"LastStep", STEP_BUILD);
    rc = rtk_fw_build(fw, fwLen, cfg, cfgLen, rom, keyId, NULL, 0, &imgLen, &info);
    if (rc == RTK_OK) {
        img = (PUCHAR)ExAllocatePool2(POOL_FLAG_PAGED, imgLen, RTK_TAG);
        rc = (img == NULL) ? RTK_E_SPACE : rtk_fw_build(fw, fwLen, cfg, cfgLen, rom, keyId, img, imgLen, &imgLen2, &info);
    }
    RtkSetDword(Key, L"FwBuildResult", (ULONG)rc);
    if (rc != RTK_OK || imgLen2 != imgLen) {
        status = STATUS_INVALID_IMAGE_FORMAT;
        goto out;
    }
    RtkSetDword(Key, L"FwBytes", imgLen);
    RtkSetDword(Key, L"FwVersion", info.fwVersion);

    RtkSetDword(Key, L"LastStep", STEP_DOWNLOAD);
    count = rtk_frag_count(imgLen);
    for (i = 0; i < count; i++) {
        UCHAR frag[1 + RTK_FRAG_LEN];
        rtk_u32 off, len;
        rtk_u8 idx;

        rtk_frag(imgLen, i, &idx, &off, &len);
        frag[0] = idx;
        if (len != 0) {
            RtlCopyMemory(frag + 1, img + off, len);
        }
        status = RtkCmd(Ctx, 0xFC20, frag, (UCHAR)(1 + len), &r, &rl);
        if (NT_SUCCESS(status) && (rl != 2 || r[0] != 0)) {
            status = STATUS_DEVICE_PROTOCOL_ERROR;
        }
        if (!NT_SUCCESS(status)) {
            RtkSetDword(Key, L"FailedFragment", i);
            goto out;
        }
    }

    RtkSetDword(Key, L"LastStep", STEP_VERIFY);
    status = RtkLocalVersion(Ctx, &hciVer, &hciRev, &subver);
    if (!NT_SUCCESS(status)) {
        goto out;
    }
    RtkSetDword(Key, L"LmpSubverAfter", subver);
    RtkSetDword(Key, L"HciRevAfter", hciRev);
    if (subver == RTK_ROM_LMP_8852A) {
        status = STATUS_DEVICE_PROTOCOL_ERROR;
        goto out;
    }
    RtkSetDword(Key, L"FwLoaded", 1);
    RtkSetDword(Key, L"LastStep", STEP_DONE);

out:
    if (img != NULL) {
        ExFreePoolWithTag(img, RTK_TAG);
    }
    if (cfg != NULL) {
        ExFreePoolWithTag(cfg, RTK_TAG);
    }
    if (fw != NULL) {
        ExFreePoolWithTag(fw, RTK_TAG);
    }
    return status;
}

/* ------------------------------------------------------------ WDF */

NTSTATUS
RtkPrepareHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Raw, _In_ WDFCMRESLIST Translated)
{
    PRTK_CTX ctx = RtkGetCtx(Device);
    WDFKEY key = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Translated);
    PAGED_CODE();

    (VOID)WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES,
                                   &key);
    RtkSetDword(key, L"FwLoaded", 0);
    RtkSetDword(key, L"LastStep", STEP_START);
    RtkSetDword(key, L"LastStatus", 0);
    if (RtkGetDword(key, L"Enable", 1) == 0) {
        RtkSetDword(key, L"LastStep", STEP_SKIPPED);
        goto done;
    }

    RtkSetDword(key, L"LastStep", STEP_USB);
    status = RtkUsbOpen(Device, ctx);
    if (NT_SUCCESS(status)) {
        status = RtkPatch(ctx, key);
    }
    RtkUsbClose(ctx);
    RtkSetDword(key, L"LastStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "rtkbtusb: patch not loaded, 0x%08x\n", status);
    }

done:
    if (key != NULL) {
        WdfRegistryClose(key);
    }
    /* BthUsb starts either way; on the ROM if the patch did not go in */
    return STATUS_SUCCESS;
}

VOID
RtkCleanup(_In_ WDFOBJECT Object)
{
    PRTK_CTX ctx = RtkGetCtx((WDFDEVICE)Object);

    if (ctx->cmd != NULL) {
        ExFreePoolWithTag(ctx->cmd, RTK_TAG);
        ctx->cmd = NULL;
    }
    if (ctx->pkt != NULL) {
        ExFreePoolWithTag(ctx->pkt, RTK_TAG);
        ctx->pkt = NULL;
    }
}

NTSTATUS
RtkDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDFDEVICE device;
    PRTK_CTX ctx;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);
    PAGED_CODE();

    WdfFdoInitSetFilter(Init);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = RtkPrepareHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, RTK_CTX);
    attr.EvtCleanupCallback = RtkCleanup;
    status = WdfDeviceCreate(&Init, &attr, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    ctx = RtkGetCtx(device);
    ctx->cmd = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, 3 + 255, RTK_TAG);
    ctx->pkt = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, 64, RTK_TAG);
    if (ctx->cmd == NULL || ctx->pkt == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;

    WDF_DRIVER_CONFIG_INIT(&config, RtkDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}
