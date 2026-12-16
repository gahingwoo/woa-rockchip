/*
 * probe.c - the read-only probe steps of rtw8852be, in the order
 * PrepareHardware runs them:
 *
 *   RtwProbePci        PCI IDs, BARs, capabilities, negotiated link
 *   RtwProbeResources  memory, I/O and interrupt resources; map BAR 2
 *   RtwProbeChip       chip cut and state registers (rtw89_read_chip_ver)
 *   RtwProbeDma        DMA enabler and four BD rings as common buffers
 *   RtwProbeFirmware   load rtw8852b_fw*.bin and parse it (rtwfw.c); the
 *                      file stays loaded for the download (w1.c)
 *
 * The only register write is the XTAL SI read command that rtw89 also
 * issues before power-on (XtalSiRead 0 under Device Parameters skips it).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <ntddk.h>
#include <initguid.h>
#include <wdmguid.h>    /* GUID_BUS_INTERFACE_STANDARD, defined in this file */

#include "rtw8852be.h"

#pragma alloc_text(PAGE, RtwProbePci)
#pragma alloc_text(PAGE, RtwProbeResources)
#pragma alloc_text(PAGE, RtwProbeChip)
#pragma alloc_text(PAGE, RtwProbeDma)
#pragma alloc_text(PAGE, RtwFreeDma)
#pragma alloc_text(PAGE, RtwProbeFirmware)
#pragma alloc_text(PAGE, RtwFreeFirmware)

/* ----------------------------------------------------------- PCI config */

static USHORT
Cfg16(_In_reads_(256) const UCHAR *Cfg, _In_ ULONG Off)
{
    return (USHORT)(Cfg[Off] | (Cfg[Off + 1] << 8));
}

static ULONG
Cfg32(_In_reads_(256) const UCHAR *Cfg, _In_ ULONG Off)
{
    return (ULONG)Cfg16(Cfg, Off) | ((ULONG)Cfg16(Cfg, Off + 2) << 16);
}

VOID
RtwProbePci(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    BUS_INTERFACE_STANDARD bus;
    UCHAR cfg[256];
    WCHAR caps[64];
    ULONG got, ptr, guard, linkCap = 0;
    USHORT linkSta = 0;
    BOOLEAN pcie = FALSE, msi = FALSE, msix = FALSE;
    NTSTATUS status;

    PAGED_CODE();

    RtlZeroMemory(cfg, sizeof(cfg));
    caps[0] = L'\0';
    status = WdfFdoQueryForInterface(Ctx->Device, &GUID_BUS_INTERFACE_STANDARD, (PINTERFACE)&bus,
                                     sizeof(bus), 1, NULL);
    RtwRegULong(Ctx, L"PciConfigStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        return;
    }
    got = bus.GetBusData(bus.Context, PCI_WHICHSPACE_CONFIG, cfg, 0, sizeof(cfg));
    bus.InterfaceDereference(bus.Context);
    RtwRegULong(Ctx, L"PciConfigBytes", got);
    if (got < 0x40) {
        return;
    }

    RtwRegString(Ctx, L"PciId", L"%04X:%04X rev %02X subsys %04X:%04X class %06X",
                 Cfg16(cfg, 0x00), Cfg16(cfg, 0x02), cfg[0x08], Cfg16(cfg, 0x2C), Cfg16(cfg, 0x2E),
                 Cfg32(cfg, 0x08) >> 8);
    RtwRegULong(Ctx, L"PciCommand", Cfg16(cfg, 0x04));
    RtwRegString(Ctx, L"PciBars", L"%08X %08X %08X %08X %08X %08X", Cfg32(cfg, 0x10), Cfg32(cfg, 0x14),
                 Cfg32(cfg, 0x18), Cfg32(cfg, 0x1C), Cfg32(cfg, 0x20), Cfg32(cfg, 0x24));

    /* Capability list (status bit 4). */
    if (Cfg16(cfg, 0x06) & 0x0010) {
        ptr = cfg[0x34] & 0xFC;
        for (guard = 0; guard < 48 && ptr >= 0x40 && ptr + 0x14 <= got; guard++) {
            UCHAR id = cfg[ptr];
            WCHAR one[8];

            if (NT_SUCCESS(RtlStringCchPrintfW(one, ARRAYSIZE(one), L"%s%02X", caps[0] ? L" " : L"", id))) {
                (VOID)RtlStringCchCatW(caps, ARRAYSIZE(caps), one);
            }
            if (id == 0x10) {
                pcie = TRUE;
                linkCap = Cfg32(cfg, ptr + 0x0C);
                linkSta = Cfg16(cfg, ptr + 0x12);
            } else if (id == 0x05) {
                msi = TRUE;
            } else if (id == 0x11) {
                msix = TRUE;
            }
            ptr = cfg[ptr + 1] & 0xFC;
        }
    }
    RtwRegString(Ctx, L"PciCaps", L"%s", caps);
    RtwRegString(Ctx, L"PciMsi", L"MSI %s, MSI-X %s", msi ? L"yes" : L"no", msix ? L"yes" : L"no");
    if (pcie) {
        /* Link status: speed 3:0 (1 Gen1, 2 Gen2, 3 Gen3), width 9:4. */
        RtwRegString(Ctx, L"PcieLink", L"Gen%u x%u (card supports Gen%u x%u)", linkSta & 0xF,
                     (linkSta >> 4) & 0x3F, linkCap & 0xF, (linkCap >> 4) & 0x3F);
    }
}

/* ------------------------------------------------------------ resources */

NTSTATUS
RtwProbeResources(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ WDFCMRESLIST Raw, _In_ WDFCMRESLIST Translated)
{
    WCHAR desc[320];
    ULONG i, n, mem = 0, io = 0, line = 0, msg = 0;
    ULONGLONG bestStart = 0, bestLen = 0;

    PAGED_CODE();

    desc[0] = L'\0';
    n = WdfCmResourceListGetCount(Translated);
    for (i = 0; i < n; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(Translated, i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r = WdfCmResourceListGetDescriptor(Raw, i);
        WCHAR one[80];
        ULONGLONG start = 0, len;

        one[0] = L'\0';
        if (d == NULL) {
            continue;
        }
        switch (d->Type) {
        case CmResourceTypeMemory:
        case CmResourceTypeMemoryLarge:
            len = RtlCmDecodeMemIoResource(d, &start);
            mem++;
            (VOID)RtlStringCchPrintfW(one, ARRAYSIZE(one), L"mem 0x%I64X+0x%I64X", start, len);
            /* BAR 2 is the 1 MiB register window; BAR 0 is I/O. */
            if (len > bestLen) {
                bestLen = len;
                bestStart = start;
            }
            break;
        case CmResourceTypePort:
            io++;
            len = RtlCmDecodeMemIoResource(d, &start);
            (VOID)RtlStringCchPrintfW(one, ARRAYSIZE(one), L"io 0x%I64X+0x%I64X", start, len);
            break;
        case CmResourceTypeInterrupt:
            if (d->Flags & CM_RESOURCE_INTERRUPT_MESSAGE) {
                msg++;
                (VOID)RtlStringCchPrintfW(one, ARRAYSIZE(one), L"msi x%u",
                                          r != NULL ? r->u.MessageInterrupt.Raw.MessageCount : 0);
            } else {
                line++;
                (VOID)RtlStringCchPrintfW(one, ARRAYSIZE(one), L"line %u %s",
                                          r != NULL ? r->u.Interrupt.Vector : 0,
                                          (d->Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? L"edge" : L"level");
            }
            break;
        default:
            (VOID)RtlStringCchPrintfW(one, ARRAYSIZE(one), L"type %u", d->Type);
            break;
        }
        if (one[0] != L'\0') {
            if (desc[0] != L'\0') {
                (VOID)RtlStringCchCatW(desc, ARRAYSIZE(desc), L"; ");
            }
            (VOID)RtlStringCchCatW(desc, ARRAYSIZE(desc), one);
        }
    }
    RtwRegString(Ctx, L"Resources", L"%s", desc);
    RtwRegString(Ctx, L"InterruptMode", L"%s",
                 msg ? L"message (MSI)" : (line ? L"line (INTx)" : L"none assigned"));

    if (bestLen == 0) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    Ctx->MmioPhys.QuadPart = (LONGLONG)bestStart;
    Ctx->MmioLength = (SIZE_T)bestLen;
    Ctx->Mmio = (PUCHAR)MmMapIoSpaceEx(Ctx->MmioPhys, Ctx->MmioLength, PAGE_READWRITE | PAGE_NOCACHE);
    if (Ctx->Mmio == NULL) {
        Ctx->MmioLength = 0;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtwRegString(Ctx, L"Mmio", L"0x%I64X+0x%I64X", bestStart, bestLen);
    return STATUS_SUCCESS;
}

/* ----------------------------------------------------------------- chip */

static ULONG
Rd32(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ ULONG Off)
{
    if (Ctx->Mmio == NULL || (SIZE_T)Off + 4 > Ctx->MmioLength) {
        return 0xFFFFFFFF;
    }
    return READ_REGISTER_ULONG((volatile ULONG *)(Ctx->Mmio + Off));
}

static VOID
Wr32(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ ULONG Off, _In_ ULONG Value)
{
    if (Ctx->Mmio != NULL && (SIZE_T)Off + 4 <= Ctx->MmioLength) {
        WRITE_REGISTER_ULONG((volatile ULONG *)(Ctx->Mmio + Off), Value);
    }
}

static PCWSTR
HciName(_In_ ULONG Sel)
{
    switch (Sel) {
    case 0: return L"SDIO+UART";
    case 1: return L"multi USB";
    case 2: return L"PCIe+UART";
    case 3: return L"PCIe+USB";
    case 4: return L"multi SDIO";
    default: return L"?";
    }
}

VOID
RtwProbeChip(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    ULONG cfg1, st1, fwctrl, boot, v = 0, i, xtal = 1;
    ULONG acv = 0xFF;
    NTSTATUS xs = STATUS_NOT_SUPPORTED;

    PAGED_CODE();

    cfg1 = Rd32(Ctx, R_AX_SYS_CFG1);
    st1 = Rd32(Ctx, R_AX_SYS_STATUS1);
    fwctrl = Rd32(Ctx, R_AX_WCPU_FW_CTRL);
    boot = (Rd32(Ctx, R_AX_BOOT_REASON & ~3u) >> 16) & 0x7;

    RtwRegULong(Ctx, L"SysIsoCtrl", Rd32(Ctx, R_AX_SYS_ISO_CTRL));
    RtwRegULong(Ctx, L"SysPwCtrl", Rd32(Ctx, R_AX_SYS_PW_CTRL));
    RtwRegULong(Ctx, L"PlatformEnable", Rd32(Ctx, R_AX_PLATFORM_ENABLE));
    RtwRegULong(Ctx, L"SysCfg1", cfg1);
    RtwRegULong(Ctx, L"SysStatus1", st1);
    RtwRegULong(Ctx, L"WcpuFwCtrl", fwctrl);
    RtwRegULong(Ctx, L"BootReason", boot);
    RtwRegULong(Ctx, L"HciFuncEn", Rd32(Ctx, R_AX_HCI_FUNC_EN));

    Ctx->ChipAlive = (cfg1 != 0xFFFFFFFF && cfg1 != RTW89_R32_DEAD);
    if (!Ctx->ChipAlive) {
        RtwRegString(Ctx, L"Chip", L"registers read 0x%08X: not readable", cfg1);
        return;
    }
    Ctx->ChipCv = (cfg1 & B_AX_CHIP_VER_MASK) >> B_AX_CHIP_VER_SHIFT;
    RtwRegULong(Ctx, L"ChipCv", Ctx->ChipCv);

    /* The analog cut, through the XTAL SI indirect read (rtw89_mac_read_xtal_si_ax). */
    if (!NT_SUCCESS(RtwRegQueryULong(Ctx, L"XtalSiRead", &xtal))) {
        xtal = 1;
    }
    if (xtal) {
        Wr32(Ctx, R_AX_WLAN_XTAL_SI_CTRL,
             XTAL_SI_CV | ((ULONG)XTAL_SI_NORMAL_READ << B_AX_WL_XTAL_SI_MODE_SHIFT) | B_AX_WL_XTAL_SI_CMD_POLL);
        xs = STATUS_IO_TIMEOUT;
        for (i = 0; i < 1000; i++) { /* 50 ms, as rtw89 */
            KeStallExecutionProcessor(50);
            v = Rd32(Ctx, R_AX_WLAN_XTAL_SI_CTRL);
            if (!(v & B_AX_WL_XTAL_SI_CMD_POLL)) {
                xs = ((v & B_AX_WL_XTAL_SI_ADDR_MASK) == XTAL_SI_CV) ? STATUS_SUCCESS : STATUS_DEVICE_DATA_ERROR;
                acv = ((v >> B_AX_WL_XTAL_SI_DATA_SHIFT) & 0xFF) & XTAL_SI_ACV_MASK;
                break;
            }
        }
        RtwRegULong(Ctx, L"XtalSiStatus", (ULONG)xs);
        RtwRegULong(Ctx, L"XtalSiCtrl", v);
        if (NT_SUCCESS(xs)) {
            RtwRegULong(Ctx, L"ChipAcv", acv);
        }
    }

    RtwRegString(Ctx, L"Chip", L"RTL8852B cut %c (cv %lu)%s, HCI %s, FWDL status %lu, boot reason %lu",
                 (WCHAR)(L'A' + (Ctx->ChipCv & 0xF)), Ctx->ChipCv,
                 NT_SUCCESS(xs) ? L", analog cut read" : L"",
                 HciName((st1 & B_AX_PAD_HCI_SEL_V2_MASK) >> B_AX_PAD_HCI_SEL_V2_SHIFT),
                 (fwctrl & B_AX_WCPU_FWDL_STS_MASK) >> B_AX_WCPU_FWDL_STS_SHIFT, boot);
}

/* ------------------------------------------------------------------ DMA */

VOID
RtwProbeDma(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    static const PCWSTR names[RTW_RING_COUNT] = { L"ACH0", L"CH12", L"RXQ", L"RPQ" };
    WDF_DMA_ENABLER_CONFIG cfg;
    PHYSICAL_ADDRESS la[RTW_RING_COUNT];
    ULONG bits = 32, i, size, below4g = 1, aligned = 1, readback = 1;
    NTSTATUS status = STATUS_SUCCESS;

    PAGED_CODE();

    RtlZeroMemory(la, sizeof(la));
    if (Ctx->Dma == NULL) {
        /*
         * 32-bit by default. DmaAddressBits 36 (what rtw89 asks for) selects
         * the 64-bit profile: RK3588 DRAM ends below 2^36, so no buffer can
         * land above what the chip can address.
         */
        if (!NT_SUCCESS(RtwRegQueryULong(Ctx, L"DmaAddressBits", &bits)) || bits < 32 || bits > 64) {
            bits = 32;
        }
        WDF_DMA_ENABLER_CONFIG_INIT(&cfg, bits > 32 ? WdfDmaProfileScatterGather64 : WdfDmaProfileScatterGather,
                                    0x10000);
        Ctx->DmaStatus = WdfDmaEnablerCreate(Ctx->Device, &cfg, WDF_NO_OBJECT_ATTRIBUTES, &Ctx->Dma);
        RtwRegULong(Ctx, L"DmaAddressBits", bits);
        RtwRegULong(Ctx, L"DmaEnablerStatus", (ULONG)Ctx->DmaStatus);
        if (!NT_SUCCESS(Ctx->DmaStatus)) {
            Ctx->Dma = NULL;
            return;
        }
    }

    for (i = 0; i < RTW_RING_COUNT; i++) {
        PULONG va;

        size = (i <= RTW_RING_CH12 ? RTW_TXBD_NUM : RTW_RXBD_NUM) * RTW_BD_SIZE;
        status = WdfCommonBufferCreate(Ctx->Dma, size, WDF_NO_OBJECT_ATTRIBUTES, &Ctx->Ring[i]);
        if (!NT_SUCCESS(status)) {
            Ctx->Ring[i] = NULL;
            break;
        }
        va = (PULONG)WdfCommonBufferGetAlignedVirtualAddress(Ctx->Ring[i]);
        la[i] = WdfCommonBufferGetAlignedLogicalAddress(Ctx->Ring[i]);
        /* rtw89 programs a ring base as low/high halves; keep it 256-byte aligned. */
        if (la[i].QuadPart & 0xFF) {
            aligned = 0;
        }
        if ((ULONGLONG)la[i].QuadPart + size > 0x100000000ull) {
            below4g = 0;
        }
        RtlZeroMemory(va, size);
        WRITE_REGISTER_ULONG((volatile ULONG *)&va[0], 0x5A5AA5A5);
        if (READ_REGISTER_ULONG((volatile ULONG *)&va[0]) != 0x5A5AA5A5) {
            readback = 0;
        }
        va[0] = 0;
    }

    RtwRegULong(Ctx, L"DmaRingsStatus", (ULONG)status);
    RtwRegString(Ctx, L"DmaRings", L"%s 0x%I64X, %s 0x%I64X, %s 0x%I64X, %s 0x%I64X (%u BDs of %u bytes each)",
                 names[0], la[0].QuadPart, names[1], la[1].QuadPart, names[2], la[2].QuadPart, names[3],
                 la[3].QuadPart, RTW_TXBD_NUM, RTW_BD_SIZE);
    RtwRegULong(Ctx, L"DmaBelow4G", below4g);
    RtwRegULong(Ctx, L"DmaAligned256", aligned);
    RtwRegULong(Ctx, L"DmaReadback", readback);
}

VOID
RtwFreeDma(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    ULONG i;

    PAGED_CODE();

    for (i = 0; i < RTW_RING_COUNT; i++) {
        if (Ctx->Ring[i] != NULL) {
            WdfObjectDelete(Ctx->Ring[i]);
            Ctx->Ring[i] = NULL;
        }
    }
}

/* ------------------------------------------------------------- firmware */

static NTSTATUS
RtwLoadFile(_In_ PCUNICODE_STRING Path, _Outptr_result_bytebuffer_(*Length) PUCHAR *Data, _Out_ PULONG Length)
{
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    FILE_STANDARD_INFORMATION info;
    HANDLE file = NULL;
    PUCHAR buf = NULL;
    NTSTATUS status;

    *Data = NULL;
    *Length = 0;

    InitializeObjectAttributes(&oa, (PUNICODE_STRING)Path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    status = ZwCreateFile(&file, GENERIC_READ | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL, 0);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = ZwQueryInformationFile(file, &iosb, &info, sizeof(info), FileStandardInformation);
    if (NT_SUCCESS(status) && (info.EndOfFile.QuadPart <= 0 || info.EndOfFile.QuadPart > RTW_FW_MAX_BYTES)) {
        status = STATUS_INVALID_IMAGE_FORMAT;
    }
    if (NT_SUCCESS(status)) {
        buf = (PUCHAR)ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)info.EndOfFile.QuadPart, RTW_POOL_TAG);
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
            ExFreePoolWithTag(buf, RTW_POOL_TAG);
        }
    }
    ZwClose(file);
    return status;
}

VOID
RtwProbeFirmware(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    /* rtw89 tries the highest format first (RTW8852B_FW_FORMAT_MAX 2). */
    static const PCWSTR names[] = { L"rtw8852b_fw-2.bin", L"rtw8852b_fw-1.bin", L"rtw8852b_fw.bin" };
    DECLARE_UNICODE_STRING_SIZE(dir, 200);
    DECLARE_UNICODE_STRING_SIZE(path, 300);
    UNICODE_STRING valueName;
    WDFKEY key;
    PUCHAR data = NULL;
    ULONG len = 0, i;
    NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;
    rtwfw_info *info;

    PAGED_CODE();

    if (NT_SUCCESS(WdfDeviceOpenRegistryKey(Ctx->Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ,
                                            WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        RtlInitUnicodeString(&valueName, L"FirmwareDir");
        if (!NT_SUCCESS(WdfRegistryQueryUnicodeString(key, &valueName, NULL, &dir))) {
            dir.Length = 0;
        }
        WdfRegistryClose(key);
    }
    if (dir.Length == 0) {
        (VOID)RtlUnicodeStringCopyString(&dir, RTW_DEFAULT_FW_DIR);
    }

    for (i = 0; i < ARRAYSIZE(names); i++) {
        path.Length = 0;
        if (!NT_SUCCESS(RtlUnicodeStringPrintf(&path, L"%wZ\\%ws", &dir, names[i]))) {
            continue;
        }
        status = RtwLoadFile(&path, &data, &len);
        if (NT_SUCCESS(status)) {
            break;
        }
    }
    RtwRegULong(Ctx, L"FwOpenStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        RtwRegString(Ctx, L"FwFile", L"none of rtw8852b_fw-2.bin, -1.bin, .bin in %wZ", &dir);
        return;
    }
    RtwRegString(Ctx, L"FwFile", L"%wZ", &path);
    RtwRegULong(Ctx, L"FwFileSize", len);

    info = (rtwfw_info *)ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*info), RTW_POOL_TAG);
    if (info == NULL) {
        ExFreePoolWithTag(data, RTW_POOL_TAG);
        return;
    }
    /* Without a readable chip, assume cut B (the first production cut). */
    (VOID)rtwfw_parse(data, len, Ctx->ChipAlive ? Ctx->ChipCv : CHIP_CBV, info);

    RtwRegULong(Ctx, L"FwParseStatus", (ULONG)info->err);
    RtwRegString(Ctx, L"FwContainer", L"%s, version %u.%u.%u.%u, %u entries",
                 info->is_mfw ? L"multi-firmware" : L"legacy", info->mfw_ver[0], info->mfw_ver[1],
                 info->mfw_ver[2], info->mfw_ver[3], info->entries);
    if (info->selected >= 0) {
        const rtwfw_entry *e = &info->entry[info->selected];
        RtwRegString(Ctx, L"FwSelected", L"entry %d: cv %u type %u (%s), offset 0x%X, %u bytes", info->selected,
                     e->cv, e->type, e->type == RTWFW_TYPE_NORMAL_CE ? L"normal CE" : L"normal", e->shift, e->size);
    }
    RtwRegString(Ctx, L"FwVersion", L"%u.%u.%u.%u", info->ver_major, info->ver_minor, info->ver_sub, info->ver_idx);
    (VOID)RtlStringCchPrintfA(Ctx->FwVer, sizeof(Ctx->FwVer), "%u.%u.%u.%u", info->ver_major, info->ver_minor,
                              info->ver_sub, info->ver_idx);
    RtwRegULong(Ctx, L"FwCommit", info->commit);
    RtwRegString(Ctx, L"FwBuilt", L"%04u-%02u-%02u %02u:%02u, header v%u, %u sections", info->year, info->month,
                 info->day, info->hour, info->minute, info->hdr_ver, info->sections);
    RtwRegULong(Ctx, L"FwElements", info->elements);
    RtwRegULong(Ctx, L"FwElementBitmap", info->element_bitmap);
    RtwRegULong(Ctx, L"FwElementsMissing", RTWFW_8852B_NEEDED_ELEMENTS & ~info->element_bitmap);

    /* Keep the file for the firmware download (and later the BB/RF elements). */
    RtwFreeFirmware(Ctx);
    Ctx->FwFile = data;
    Ctx->FwFileLen = len;
    Ctx->FwSelected = (info->err == RTWFW_OK && info->selected >= 0);
    Ctx->FwImageOffset = info->image_offset;
    Ctx->FwImageLen = info->image_size;
    ExFreePoolWithTag(info, RTW_POOL_TAG);
}

VOID
RtwFreeFirmware(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    PAGED_CODE();

    if (Ctx->FwFile != NULL) {
        ExFreePoolWithTag(Ctx->FwFile, RTW_POOL_TAG);
        Ctx->FwFile = NULL;
        Ctx->FwFileLen = 0;
        Ctx->FwSelected = FALSE;
    }
}
