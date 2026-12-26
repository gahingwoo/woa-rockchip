/*++

Copyright (c) 2002-2014  Microsoft Corporation
Copyright (c) 2014 Greg Garbern (greggar)
Copyright (c) 2023 Mario Bălănică <mariobalanica02@gmail.com>

Module Name:

    dwcsdhc.c

Abstract:

    This file contains the code that interfaces with standard host controller
    implementations.

Environment:

    Kernel mode only.

--*/

#include "precomp.h"
#pragma hdrstop
#include <acpiutil.hpp>
#include <ntimage.h>
#include <ntstrsafe.h>

#include "dwcsdhc.h"
#include "rk_emmc_soc.h"
#include "../../include/rk_soc_km.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

static PDRIVER_OBJECT s_pDriverObject;

//
// The eMMC card clock select in the CRU (rk_emmc_soc.h). One controller, so
// one mapping for the driver's lifetime. Never mapped in crashdump mode: that copy runs at
// HIGH_LEVEL, where the memory manager is off limits, and borrows this
// mapping from the running copy through s_CrashdumpShare instead.
//
static volatile ULONG *s_CruClkSel;

//
// Filled in by the running driver once s_CruClkSel is mapped and the chain
// the dump copy will walk has been checked. Read, never written, by the dump
// copy, at the same offset in the running driver's image.
//
static DWCSDHC_CRASHDUMP_SHARE s_CrashdumpShare;

//
// Parameters\CrashDump of the service key, read once by the running driver.
// Off unless set to 1: then the dump copy is refused before it touches the
// controller, exactly as if the share had never been published.
//
static BOOLEAN s_CrashdumpEnabled;

//
// Parameters\Hs200 of the service key, read once by the running driver. 1
// asks for HS200 the way the firmware's EHS2 does, for firmware without that
// setup option. Windows RE and Windows PE have a registry of their own and so
// start without it.
//
static BOOLEAN s_Hs200Parameter;

//
// HS200 was tried and did not hold in this boot: every later power up of the
// card goes straight to 52 MHz. Never cleared; the next boot tries again.
//
static BOOLEAN s_Hs200Failed;

//
// After a bus error in HS200 the sampling point is looked for again, this
// often in one boot, before the card goes back to 52 MHz. sdport does not do
// that by itself: it tunes once, when the card is powered up. On the
// TaishanPi 3M an error comes about once in 10000 commands in the first
// minute of Windows, up to 20 in one start, and hardly ever after that; the
// TaishanPi 4M has none.
//
#define HS200_MAX_RETUNES   200

//
// The tries for one error. When data was still moving at the error the first
// one can fail and the second works.
//
#define HS200_RETUNE_TRIES  4
static ULONG s_Hs200Retunes;
static BOOLEAN s_Hs200Retuning;

//
// Parameters\NoHs400 = 1 keeps HS200 as it is and never goes on to HS400,
// to compare the two.
//
static BOOLEAN s_NoHs400;

//
// The first bytes of the bus test pattern (CMD19), for the answer (CMD14).
//
static UCHAR s_BusTest[2];

//
// Errors in HS400 in this start; after the last one HS200 takes over.
//
#define HS400_MAX_ERRORS    5
static ULONG s_Hs400Errors;

//
// Parameters\NoFastEmmc = 1 leaves the eMMC at 52 MHz on a chip where the
// driver goes on to HS400 by itself (RK_EMMC_SOC FastDefault).
//
static BOOLEAN s_NoFastEmmc;

//
// The board FastDefault is for: the TaishanPi 3M, on which it was run. The
// chip has other boards, and their eMMC waits for Parameters\Hs200.
//
static BOOLEAN s_FastBoard;

//
// Trace build: everything on the way of a start goes to the debug UART.
//
static ULONG s_TraceLeft = 160;
static ULONG s_ErrorsLeft = 60;
static volatile ULONG *s_Uart;

static
VOID
SdhcSerial(
    _In_z_ PCWSTR Text
    )
{
    ULONG Index;
    ULONG Wait;
    WCHAR Char;

    if (s_Uart == NULL) {
        return;
    }

    for (Index = 0; Index < 120; Index++) {
        Char = Text[Index];
        if (Char == L'\0') {
            break;
        }

        for (Wait = 0; Wait < 200; Wait++) {
            if ((READ_REGISTER_ULONG(&s_Uart[5]) & 0x20) != 0) {
                break;
            }

            KeStallExecutionProcessor(1);
        }

        WRITE_REGISTER_ULONG(&s_Uart[0], (ULONG)Char & 0x7F);
    }

    for (Index = 0; Index < 2; Index++) {
        for (Wait = 0; Wait < 200; Wait++) {
            if ((READ_REGISTER_ULONG(&s_Uart[5]) & 0x20) != 0) {
                break;
            }

            KeStallExecutionProcessor(1);
        }

        WRITE_REGISTER_ULONG(&s_Uart[0], (Index == 0) ? 13 : 10);
    }
}

static
VOID
SdhcTrace(
    _In_ PCWSTR What,
    _In_ ULONG A,
    _In_ ULONG B,
    _In_ ULONG C
    )
{
    WCHAR Text[96];

    (VOID)RtlStringCchPrintfW(Text, ARRAYSIZE(Text), L"mmc %ws %08X %08X %08X t=%u",
                              What, A, B, C,
                              (ULONG)(KeQueryInterruptTime() / 10000));
    SdhcSerial(Text);
}

//
// HS400 was tried and did not work in this boot: HS200 it is until the next.
//
static BOOLEAN s_Hs400Failed;

//
// A request failed in HS400. When sdport then identifies the card again, it
// could not get along with HS400, and HS200 it is for the rest of this start.
//
static BOOLEAN s_Hs400Error;

//
// The command and address of the last request that failed in HS400. The same
// one failing again is no passing disturbance: the disk driver gives a
// request up after a few tries, so HS400 has to go before that.
//
static ULONG s_Hs400LastIndex;
static ULONG s_Hs400LastArgument;
static BOOLEAN s_Hs400Again;

INIT_SEGMENT_BEGIN; //======================================================

static
BOOLEAN
SdhcReadParameter(
    _In_ PUNICODE_STRING RegistryPath,
    _In_ PCWSTR Name
    )

/*++

Routine Description:

    Running driver only, at PASSIVE_LEVEL from DriverEntry. Read a switch,
    the DWORD Name under the service key's Parameters subkey. Anything other
    than a REG_DWORD of 1, including a missing key, means off.

--*/

{
    UCHAR Buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    OBJECT_ATTRIBUTES Attributes;
    BOOLEAN Enabled;
    PKEY_VALUE_PARTIAL_INFORMATION Info;
    HANDLE ParametersKey;
    UNICODE_STRING ParametersName;
    ULONG ResultLength;
    HANDLE ServiceKey;
    NTSTATUS Status;
    UNICODE_STRING ValueName;

    Enabled = FALSE;
    if ((RegistryPath == NULL) || (RegistryPath->Buffer == NULL)) {
        return FALSE;
    }

    InitializeObjectAttributes(&Attributes,
                               RegistryPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    Status = ZwOpenKey(&ServiceKey, KEY_READ, &Attributes);
    if (!NT_SUCCESS(Status)) {
        return FALSE;
    }

    RtlInitUnicodeString(&ParametersName, L"Parameters");
    InitializeObjectAttributes(&Attributes,
                               &ParametersName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               ServiceKey,
                               NULL);

    Status = ZwOpenKey(&ParametersKey, KEY_READ, &Attributes);
    if (NT_SUCCESS(Status)) {
        RtlInitUnicodeString(&ValueName, Name);
        RtlZeroMemory(Buffer, sizeof(Buffer));
        Status = ZwQueryValueKey(ParametersKey,
                                 &ValueName,
                                 KeyValuePartialInformation,
                                 Buffer,
                                 sizeof(Buffer),
                                 &ResultLength);

        Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
        if (NT_SUCCESS(Status) &&
            (Info->Type == REG_DWORD) &&
            (Info->DataLength == sizeof(ULONG)) &&
            (*(UNALIGNED ULONG *)Info->Data == 1)) {

            Enabled = TRUE;
        }

        ZwClose(ParametersKey);
    }

    ZwClose(ServiceKey);
    return Enabled;
}

//
// A REG_SZ of up to 127 characters, always with a zero at its end.
//
typedef struct _SDHC_REG_STRING {
    KEY_VALUE_PARTIAL_INFORMATION Info;
    WCHAR Room[128];
} SDHC_REG_STRING;

static
PCWSTR
SdhcReadString(
    _In_opt_ HANDLE Root,
    _In_ PCWSTR Path,
    _In_ PCWSTR Name,
    _Out_ SDHC_REG_STRING *Value
    )

/*++

Routine Description:

    PASSIVE_LEVEL only. The string Name in the key Path, below Root or
    absolute. NULL when it is not there or not a string.

--*/

{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Key;
    UNICODE_STRING KeyName;
    ULONG ResultLength;
    NTSTATUS Status;
    UNICODE_STRING ValueName;

    RtlZeroMemory(Value, sizeof(*Value));
    RtlInitUnicodeString(&KeyName, Path);
    InitializeObjectAttributes(&Attributes,
                               &KeyName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               Root,
                               NULL);

    Status = ZwOpenKey(&Key, KEY_READ, &Attributes);
    if (!NT_SUCCESS(Status)) {
        return NULL;
    }

    //
    // One character less than there is room for: the zero stays.
    //

    RtlInitUnicodeString(&ValueName, Name);
    Status = ZwQueryValueKey(Key,
                             &ValueName,
                             KeyValuePartialInformation,
                             Value,
                             sizeof(*Value) - sizeof(WCHAR),
                             &ResultLength);
    ZwClose(Key);
    if (!NT_SUCCESS(Status) || (Value->Info.Type != REG_SZ)) {
        return NULL;
    }

    return (PCWSTR)Value->Info.Data;
}

static
BOOLEAN
SdhcIsFastBoard(
    VOID
    )

/*++

Routine Description:

    Running driver only, at PASSIVE_LEVEL from DriverEntry. Whether the
    firmware's product name has "TaishanPi 3M" in it.

    Windows fills HARDWARE\DESCRIPTION\System\BIOS in after the boot drivers
    have started. SYSTEM\HardwareConfig has the name from the last start, in
    the key that LastConfig names. At the first start of a new Windows there
    is neither, and the eMMC runs at 52 MHz once.

--*/

{
    static const WCHAR Config[] =
        L"\\Registry\\Machine\\System\\HardwareConfig";
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING ConfigName;
    HANDLE ConfigKey;
    SDHC_REG_STRING Last;
    PCWSTR LastConfig;
    SDHC_REG_STRING Value;
    PCWSTR Product;

    Product = SdhcReadString(NULL,
                             L"\\Registry\\Machine\\Hardware\\Description\\System\\BIOS",
                             L"SystemProductName",
                             &Value);

    if (Product == NULL) {
        LastConfig = SdhcReadString(NULL, Config, L"LastConfig", &Last);
        if ((LastConfig == NULL) || (LastConfig[0] == L'\0')) {
            return FALSE;
        }

        RtlInitUnicodeString(&ConfigName, Config);
        InitializeObjectAttributes(&Attributes,
                                   &ConfigName,
                                   OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                                   NULL,
                                   NULL);

        if (!NT_SUCCESS(ZwOpenKey(&ConfigKey, KEY_READ, &Attributes))) {
            return FALSE;
        }

        Product = SdhcReadString(ConfigKey, LastConfig, L"SystemProductName", &Value);
        ZwClose(ConfigKey);
    }

    return (Product != NULL) && (wcsstr(Product, L"TaishanPi 3M") != NULL);
}

//-----------------------------------------------------------------------------
// SlotExtension routines.
//-----------------------------------------------------------------------------

NTSTATUS
DriverEntry(
    _In_ PVOID DriverObject,
    _In_ PVOID RegistryPath
    )

/*++

Routine Description:

    This routine is the entry point for the standard sdhsot miniport driver.

Arguments:

    DriverObject - DriverObject for the standard host controller.

    RegistryPath - Registry path for this standard host controller.

Return Value:

    NTSTATUS

--*/

{
    s_pDriverObject = (PDRIVER_OBJECT)DriverObject;

    //
    // The crash dump copy of this driver is entered at bugcheck time, at
    // HIGH_LEVEL. ExInitializeDriverRuntime calls RtlGetVersion,
    // MmGetSystemRoutineAddress and NtQuerySystemInformation, which are
    // PASSIVE_LEVEL routines: running them there bugchecks again inside the
    // dump, and no dump is written. Nothing in this driver allocates pool,
    // so the dump copy loses nothing by skipping it.
    //

    if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
        ExInitializeDriverRuntime(0);
        s_CrashdumpEnabled =
            SdhcReadParameter((PUNICODE_STRING)RegistryPath, L"CrashDump");

        s_Hs200Parameter =
            SdhcReadParameter((PUNICODE_STRING)RegistryPath, L"Hs200");

        s_NoHs400 =
            SdhcReadParameter((PUNICODE_STRING)RegistryPath, L"NoHs400");

        s_NoFastEmmc =
            SdhcReadParameter((PUNICODE_STRING)RegistryPath, L"NoFastEmmc");

        s_FastBoard = SdhcIsFastBoard();
    }

    SDPORT_INITIALIZATION_DATA InitializationData;

    RtlZeroMemory(&InitializationData, sizeof(InitializationData));
    InitializationData.StructureSize = sizeof(InitializationData);

    //
    // Initialize the entry points/callbacks for the miniport interface.
    //

    InitializationData.GetSlotCount = SdhcGetSlotCount;
    InitializationData.GetSlotCapabilities = SdhcGetSlotCapabilities;
    InitializationData.Initialize = SdhcSlotInitialize;
    InitializationData.IssueBusOperation = SdhcSlotIssueBusOperation;
    InitializationData.GetCardDetectState = SdhcSlotGetCardDetectState;
    InitializationData.GetWriteProtectState = SdhcSlotGetWriteProtectState;
    InitializationData.Interrupt = SdhcSlotInterrupt;
    InitializationData.IssueRequest = SdhcSlotIssueRequest;
    InitializationData.GetResponse = SdhcSlotGetResponse;
    InitializationData.ToggleEvents = SdhcSlotToggleEvents;
    InitializationData.ClearEvents = SdhcSlotClearEvents;
    InitializationData.RequestDpc = SdhcRequestDpc;
    InitializationData.SaveContext = SdhcSaveContext;
    InitializationData.RestoreContext = SdhcRestoreContext;
    InitializationData.PowerControlCallback = SdhcPoFxPowerControlCallback;
    InitializationData.Cleanup = SdhcCleanup;

    //
    // Provide the number of slots and their size.
    //

    InitializationData.PrivateExtensionSize = sizeof(SDHC_EXTENSION);
    InitializationData.CrashdumpSupported = TRUE;

    //
    // Hook up the IRP dispatch routines.
    //
    
    return SdPortInitialize(DriverObject, RegistryPath, &InitializationData);
}

INIT_SEGMENT_END; //======================================================
NONPAGED_SEGMENT_BEGIN; //======================================================

//-----------------------------------------------------------------------------
// Crash dump support.
//
// dumpsdport (the sdport of the dump stack) re-runs the whole eMMC power-up
// from SdhcSlotInitialize on: ResetHw, ResetHost(All), 3.3 V, SetClock(400),
// CMD0, CMD1, CMD2, CMD3, CMD7, EXT_CSD, bus width and speed, then the
// operating clock. Everything after Initialize is polled: dumpsdport calls
// SdhcSlotInterrupt and SdhcRequestDpc itself, with interrupts disabled.
// What it cannot do is change the card clock, because on this controller
// only the CRU can, and the CRU is outside the device's registers.
//
// None of this runs in the normal path except SdhcCrashdumpPublish, which
// only records a pointer.
//-----------------------------------------------------------------------------

static
PDRIVER_OBJECT
SdhcMiniportDriverObject(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Find the driver object of the running miniport from a slot's private
    extension: slot extension (sdport.h) -> SD_MINIPORT ->
    ConfigurationInfo.DeviceObject, which sdport sets to the FDO it created
    for this miniport, -> DriverObject.

    In the dump copy, dumpsdport hands the miniport a copy of the running
    SD_MINIPORT, so DeviceObject is still the running FDO and DriverObject is
    the running driver's.

Return value:

    The driver object, or NULL if anything on the way does not look like what
    it should be.

--*/

{
    PSDPORT_SLOT_EXTENSION Slot;
    PSD_MINIPORT Miniport;
    PDEVICE_OBJECT Fdo;
    PDRIVER_OBJECT DriverObject;

    Slot = CONTAINING_RECORD(PrivateExtension,
                             SDPORT_SLOT_EXTENSION,
                             PrivateExtension);

    Miniport = Slot->Miniport;
    if (Miniport == NULL) {
        return NULL;
    }

    Fdo = (PDEVICE_OBJECT)Miniport->ConfigurationInfo.DeviceObject;
    if ((Fdo == NULL) || (Fdo->Type != IO_TYPE_DEVICE)) {
        return NULL;
    }

    DriverObject = Fdo->DriverObject;
    if ((DriverObject == NULL) || (DriverObject->Type != IO_TYPE_DRIVER)) {
        return NULL;
    }

    return DriverObject;
}

static
PIMAGE_NT_HEADERS
SdhcImageNtHeaders(
    _In_ PUCHAR ImageBase
    )

{
    PIMAGE_DOS_HEADER DosHeader;
    PIMAGE_NT_HEADERS NtHeaders;

    DosHeader = (PIMAGE_DOS_HEADER)ImageBase;
    if ((DosHeader->e_magic != IMAGE_DOS_SIGNATURE) ||
        (DosHeader->e_lfanew <= 0) ||
        (DosHeader->e_lfanew > (LONG)(PAGE_SIZE - sizeof(IMAGE_NT_HEADERS)))) {

        return NULL;
    }

    NtHeaders = (PIMAGE_NT_HEADERS)(ImageBase + DosHeader->e_lfanew);
    if (NtHeaders->Signature != IMAGE_NT_SIGNATURE) {
        return NULL;
    }

    return NtHeaders;
}

static
VOID
SdhcCrashdumpPublish(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Running driver only. Leave the CRU mapping where the dump copy will look
    for it, after checking that the path the dump copy takes to get here
    really leads to this driver on this Windows build. If it does not, or
    Parameters\CrashDump is not 1, publish nothing: the dump copy then
    refuses to initialise and the dump is abandoned before the controller
    is touched.

--*/

{
    PDRIVER_OBJECT DriverObject;

    if (!s_CrashdumpEnabled ||
        (s_CruClkSel == NULL) ||
        (s_CrashdumpShare.Magic == DWCSDHC_CRASHDUMP_SHARE_MAGIC)) {

        return;
    }

    DriverObject = SdhcMiniportDriverObject(PrivateExtension);
    if ((DriverObject == NULL) ||
        (DriverObject != s_pDriverObject) ||
        (DriverObject->DriverStart != (PVOID)&__ImageBase)) {

        return;
    }

    if (((PSDHC_EXTENSION)PrivateExtension)->RkEmmc == NULL) {
        return;
    }

    s_CrashdumpShare.Version = DWCSDHC_CRASHDUMP_SHARE_VERSION;
    s_CrashdumpShare.CruPhysical = ((PSDHC_EXTENSION)PrivateExtension)->RkEmmc->ClkSelPa;
    s_CrashdumpShare.CruClkSel = s_CruClkSel;
    s_CrashdumpShare.SocIndex =
        (ULONG)(((PSDHC_EXTENSION)PrivateExtension)->RkEmmc - RkEmmcSocTable);
    s_CrashdumpShare.Self = &s_CrashdumpShare;
    s_CrashdumpShare.Uart = s_Uart;
    KeMemoryBarrier();
    s_CrashdumpShare.Magic = DWCSDHC_CRASHDUMP_SHARE_MAGIC;
}

static
volatile ULONG *
SdhcCrashdumpBorrowCru(
    _In_ PVOID PrivateExtension,
    _Out_ const RK_EMMC_SOC **RkEmmc
    )

/*++

Routine Description:

    Dump copy only, at HIGH_LEVEL. Find the running driver's image through
    its driver object, check that it is the same build as this copy (so
    s_CrashdumpShare is at the same offset in both), and take the CRU mapping
    it published. Reads only; nothing is mapped, allocated or locked.

    *RkEmmc is set to this copy's entry for the same controller (same build,
    same table), or NULL.

Return value:

    The running driver's mapping of the eMMC clock select, or NULL.

--*/

{
    PUCHAR Base;
    PDRIVER_OBJECT DriverObject;
    PIMAGE_NT_HEADERS OtherHeaders;
    PUCHAR OwnBase;
    PIMAGE_NT_HEADERS OwnHeaders;
    ULONG_PTR Offset;
    const volatile DWCSDHC_CRASHDUMP_SHARE *Share;
    ULONG SocIndex;

    *RkEmmc = NULL;
    DriverObject = SdhcMiniportDriverObject(PrivateExtension);
    if (DriverObject == NULL) {
        return NULL;
    }

    OwnBase = (PUCHAR)&__ImageBase;
    Base = (PUCHAR)DriverObject->DriverStart;
    if ((Base == NULL) || (Base == OwnBase)) {
        return NULL;
    }

    OwnHeaders = SdhcImageNtHeaders(OwnBase);
    OtherHeaders = SdhcImageNtHeaders(Base);
    if ((OwnHeaders == NULL) ||
        (OtherHeaders == NULL) ||
        (OwnHeaders->FileHeader.TimeDateStamp !=
         OtherHeaders->FileHeader.TimeDateStamp) ||
        (OwnHeaders->OptionalHeader.SizeOfImage !=
         OtherHeaders->OptionalHeader.SizeOfImage) ||
        (OwnHeaders->OptionalHeader.CheckSum !=
         OtherHeaders->OptionalHeader.CheckSum)) {

        return NULL;
    }

    Offset = (ULONG_PTR)((PUCHAR)&s_CrashdumpShare - OwnBase);
    if ((Offset + sizeof(DWCSDHC_CRASHDUMP_SHARE)) >
        OwnHeaders->OptionalHeader.SizeOfImage) {

        return NULL;
    }

    Share = (const volatile DWCSDHC_CRASHDUMP_SHARE *)(Base + Offset);
    if (Share->Magic == DWCSDHC_CRASHDUMP_SHARE_MAGIC) {
        s_Uart = Share->Uart;
    }

    SdhcTrace(L"dump copy found the driver", Share->Magic, Share->Version, Share->SocIndex);
    if ((Share->Magic != DWCSDHC_CRASHDUMP_SHARE_MAGIC) ||
        (Share->Version != DWCSDHC_CRASHDUMP_SHARE_VERSION) ||
        (Share->Self != (const DWCSDHC_CRASHDUMP_SHARE *)(Base + Offset))) {

        return NULL;
    }

    SocIndex = Share->SocIndex;
    if ((SocIndex >= RK_EMMC_SOC_COUNT) ||
        (Share->CruPhysical != RkEmmcSocTable[SocIndex].ClkSelPa)) {

        return NULL;
    }

    *RkEmmc = &RkEmmcSocTable[SocIndex];
    return Share->CruClkSel;
}

static
BOOLEAN
SdhcCrashdumpCommandAllowed(
    _In_ const SDPORT_COMMAND *Command
    )

/*++

Routine Description:

    The dump copy writes the dump to the user area and nothing else. A
    power-up through CMD0 already selects the user area (PARTITION_ACCESS is
    cleared by CMD0), so refuse anything that could move it, or that erases,
    locks or rewrites the card's permanent state. A dump needs none of
    these: the CMD6 writes of an eMMC power-up go to POWER_CLASS (187, the
    one CMD6 argument dumpsdport.sys 10.0.22621 holds as a constant),
    BUS_WIDTH (183) and HS_TIMING (185).

--*/

{
    UCHAR ExtCsdIndex;

    if (Command->Class == SdCommandClassApp) {
        return TRUE;
    }

    switch (Command->Index) {
    case 26:    // PROGRAM_CID
    case 27:    // PROGRAM_CSD
    case 28:    // SET_WRITE_PROT
    case 29:    // CLR_WRITE_PROT
    case 35:    // ERASE_GROUP_START
    case 36:    // ERASE_GROUP_END
    case 38:    // ERASE
    case 42:    // LOCK_UNLOCK
        return FALSE;

    case 6:     // SWITCH
        ExtCsdIndex = (UCHAR)(Command->Argument >> 16);
        if ((ExtCsdIndex >= 136) && (ExtCsdIndex <= 155)) {

            //
            // Enhanced area, GP partition sizes, partition attributes,
            // PARTITION_SETTING_COMPLETED: one-time programmable.
            //

            return FALSE;
        }

        switch (ExtCsdIndex) {
        case 162:   // RST_n_FUNCTION
        case 167:   // WR_REL_SET
        case 171:   // USER_WP
        case 173:   // BOOT_WP
        case 177:   // BOOT_BUS_CONDITIONS
        case 178:   // BOOT_CONFIG_PROT
        case 179:   // PARTITION_CONFIG
            return FALSE;

        default:
            break;
        }

        break;

    default:
        break;
    }

    return TRUE;
}

NTSTATUS
SdhcGetSlotCount(
    _In_ PSD_MINIPORT Miniport,
    _Out_ PUCHAR SlotCount
    )

/*++

Routine Description:

    Return the number of slots present on this controller.

Arguments:

    Argument - Functional device object for this controller.

Return value:

    STATUS_UNSUCCESSFUL - PCI config space was unable to be queried.

    STATUS_INVALID_PARAMETER - Invalid underlying bus type for the miniport.

    STATUS_SUCCESS - SlotCount returned properly.

--*/

{

    SDPORT_BUS_TYPE BusType;
    UCHAR Data;
    NTSTATUS Status;

    *SlotCount = 0;
    BusType = Miniport->ConfigurationInfo.BusType;
    switch (BusType) {
    case SdBusTypeAcpi:

        //
        // We don't currently have a mechanism to query the slot count for ACPI
        // enumerated host controllers. Default to one slot.
        //

        *SlotCount = 1;
        Status = STATUS_SUCCESS;
        break;

    case SdBusTypePci:
        Data = 0;
        Status = SdPortGetPciConfigSpace(Miniport, 
                                         SDHC_PCICFG_SLOT_INFORMATION,
                                         &Data,
                                         sizeof(Data));

        if (!NT_SUCCESS(Status)) {
            return Status;
        }

        *SlotCount = (Data >> 4) + 1;
        if ((*SlotCount) > 6) {

            NT_ASSERT((*SlotCount) <= 6);

            Status = STATUS_UNSUCCESSFUL;
        }

        SdhcInitializePciConfigSpace(Miniport);
        Status = STATUS_SUCCESS;
        break;

    default:

        NT_ASSERT((BusType == SdBusTypeAcpi) || (BusType == SdBusTypePci));

        *SlotCount = 1;
        Status = STATUS_INVALID_PARAMETER;
        break;
    }

    return Status;
}

VOID
SdhcGetSlotCapabilities(
    _In_ PVOID PrivateExtension,
    _Out_ PSDPORT_CAPABILITIES Capabilities
    )

/*++

Routine Description:

    Override for miniport to provide host register mapping information if the
    memory range provideed by the underlying bus isn't sufficient.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    Capabilities - Miniport provided capabilities.

Return value:

    STATUS_SUCCESS - Capabilities returned successfully.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    RtlCopyMemory(Capabilities, 
                  &SdhcExtension->Capabilities,
                  sizeof(SdhcExtension->Capabilities));
}

static
const RK_EMMC_SOC *
SdhcIdentifyController(
    _In_ PVOID PrivateExtension,
    _In_ PHYSICAL_ADDRESS PhysicalBase
    )

/*++

Routine Description:

    Running driver only, at PASSIVE_LEVEL, before anything outside the
    controller's own registers is mapped. Find this controller in
    rk_emmc_soc.h from its ACPI hardware ID (which says the SoC) and its
    register base. A controller that is not there is refused, with the
    reason in the System event log: this driver would otherwise write the
    clock select of a SoC it is not running on, which on another SoC can
    be DRAM.

Return value:

    The table entry, or NULL.

--*/

{
    WCHAR Ids[RK_SOC_HWID_CHARS];
    ULONG IdChars;
    WCHAR Text[160];
    PSDPORT_SLOT_EXTENSION Slot;
    PDEVICE_OBJECT Fdo;
    const RK_EMMC_SOC *Entry;
    NTSTATUS Status;
    int Hid;

    Slot = CONTAINING_RECORD(PrivateExtension,
                             SDPORT_SLOT_EXTENSION,
                             PrivateExtension);

    Fdo = (Slot->Miniport != NULL) ?
        (PDEVICE_OBJECT)Slot->Miniport->ConfigurationInfo.DeviceObject : NULL;

    Status = RkSocQueryHardwareIds(Fdo, Ids, &IdChars);
    Hid = NT_SUCCESS(Status) ?
        RkSocMatchHid((const RK_SOC_WCHAR *)Ids, IdChars, RkEmmcSocHids,
                      (unsigned int)ARRAYSIZE(RkEmmcSocHids)) : -1;

    if (Hid < 0) {
        (VOID)RtlStringCchPrintfW(Text, ARRAYSIZE(Text),
            L"dwcsdhc: not started: hardware ID %ws (0x%08X) names no eMMC "
            L"controller this driver knows, so the SoC is unknown",
            NT_SUCCESS(Status) ? Ids : L"?", Status);
        RkSocLogRefusal(Fdo, STATUS_NOT_SUPPORTED, Text);
        return NULL;
    }

    Entry = RkEmmcSocFind(RkEmmcSocHids[Hid], (ULONGLONG)PhysicalBase.QuadPart);
    if (Entry == NULL) {
        (VOID)RtlStringCchPrintfW(Text, ARRAYSIZE(Text),
            L"dwcsdhc: not started: %S at 0x%I64X is not an eMMC controller "
            L"this driver knows; nothing outside its registers was touched",
            RkEmmcSocHids[Hid], PhysicalBase.QuadPart);
        RkSocLogRefusal(Fdo, STATUS_NOT_SUPPORTED, Text);
        return NULL;
    }

    return Entry;
}

static
BOOLEAN
SdhcHs200Enabled(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Running driver only, at PASSIVE_LEVEL. Whether the firmware asks for
    HS200: the integer EHS2 in the controller's ACPI device, which a setup
    option sets to 1. Firmware without it, a value other than 1 and any
    failure to read it all mean no.

--*/

{
    ACPI_EVAL_INPUT_BUFFER Input;
    ACPI_EVAL_OUTPUT_BUFFER UNALIGNED *Output;
    BOOLEAN Enabled;
    PDEVICE_OBJECT Pdo;
    PSDPORT_SLOT_EXTENSION Slot;
    NTSTATUS Status;

    Slot = CONTAINING_RECORD(PrivateExtension,
                             SDPORT_SLOT_EXTENSION,
                             PrivateExtension);

    Pdo = (Slot->Miniport != NULL) ?
        (PDEVICE_OBJECT)Slot->Miniport->ConfigurationInfo.DeviceObject : NULL;

    if (Pdo == NULL) {
        return FALSE;
    }

    while ((Pdo->DeviceObjectExtension != NULL) &&
           (Pdo->DeviceObjectExtension->AttachedTo != NULL)) {

        Pdo = Pdo->DeviceObjectExtension->AttachedTo;
    }

    RtlZeroMemory(&Input, sizeof(Input));
    Input.Signature = ACPI_EVAL_INPUT_BUFFER_SIGNATURE;
    Input.MethodNameAsUlong = ACPI_METHOD_ULONG_EHS2;
    Output = NULL;
    Status = AcpiEvaluateMethod(Pdo, &Input, sizeof(Input), &Output);
    if (!NT_SUCCESS(Status) || (Output == NULL)) {
        return FALSE;
    }

    Enabled = (BOOLEAN)((Output->Signature == ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE) &&
                        (Output->Count >= 1) &&
                        (Output->Argument[0].Type == ACPI_METHOD_ARGUMENT_INTEGER) &&
                        (Output->Argument[0].Argument == 1));

    ExFreePoolWithTag((PVOID)Output, ACPI_TAG_EVAL_OUTPUT_BUFFER);
    return Enabled;
}

NTSTATUS
SdhcSlotInitialize(
    _In_ PVOID PrivateExtension,
    _In_ PHYSICAL_ADDRESS PhysicalBase,
    _In_ PVOID VirtualBase,
    _In_ ULONG Length,
    _In_ BOOLEAN CrashdumpMode
    )

/*++

Routine Description:

    Initialize the miniport for standard host controllers.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    PhysicalBase - Physical base address of the host controller register space.

    VirtualBase - Mapped register space.

    Length - Length of the host register set in bytes.

    CrashdumpMode - whether this miniport is being used for crashdump.

Return value:

    NTSTATUS

--*/

{

    PSDPORT_CAPABILITIES Capabilities;
    SDHC_CAPABILITIES_REGISTER CapabilitiesReg;
    SDHC_CAPABILITIES2_REGISTER Capabilities2Reg;
    ULONG CurrentLimits;
    ULONG CurrentLimitMax;
    ULONG CurrentLimitMask;
    ULONG CurrentLimitShift;
    PSDHC_EXTENSION SdhcExtension;
    USHORT SpecVersion;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;

    //
    // Initialize the SDHC_EXTENSION register space.
    //

    SdhcExtension->PhysicalBaseAddress = PhysicalBase;
    SdhcExtension->BaseAddress = VirtualBase;
    SdhcExtension->BaseAddressSpaceSize = Length;
    SdhcExtension->BaseAddressDebug = 
        (PSD_HOST_CONTROLLER_REGISTERS) VirtualBase;

    //
    // Check whether the driver is in crashdump mode.
    //

    SdhcExtension->CrashdumpMode = CrashdumpMode;
    SdhcExtension->Hs200Allowed = FALSE;
    SdhcExtension->Hs400Card = FALSE;
    SdhcExtension->Hs200Requested = FALSE;
    SdhcExtension->Hs200Active = FALSE;
    SdhcExtension->Hs200Error = FALSE;
    SdhcExtension->Rca = 0;

    //
    // Which SoC, which controller: refuse one the table does not know before
    // anything outside its registers is mapped. The dump copy cannot ask
    // (HIGH_LEVEL) and takes the running driver's answer below.
    //

    if (!CrashdumpMode) {
        SdhcExtension->RkEmmc = SdhcIdentifyController(PrivateExtension, PhysicalBase);
        if (SdhcExtension->RkEmmc == NULL) {
            return STATUS_NOT_SUPPORTED;
        }
    }

    //
    // Map the card clock select. It lies outside this device's _CRS, and
    // sdport gives a miniport no way to evaluate the _DSM that would set it.
    //

    if (!CrashdumpMode && (s_CruClkSel == NULL)) {
        PHYSICAL_ADDRESS CruClkSel;

        CruClkSel.QuadPart = (LONGLONG)SdhcExtension->RkEmmc->ClkSelPa;
        s_CruClkSel = (volatile ULONG *)MmMapIoSpaceEx(CruClkSel,
                                                       sizeof(ULONG),
                                                       PAGE_READWRITE | PAGE_NOCACHE);
        if (s_CruClkSel == NULL) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    if (!CrashdumpMode) {
        SdhcExtension->CruClkSel = s_CruClkSel;
        if ((s_Uart == NULL) && (SdhcExtension->RkEmmc->Soc == RkSocRk3576)) {
            PHYSICAL_ADDRESS Uart;

            Uart.QuadPart = 0x2AD40000;
            s_Uart = (volatile ULONG *)MmMapIoSpaceEx(Uart, 0x100,
                                                      PAGE_READWRITE | PAGE_NOCACHE);
        }

        SdhcCrashdumpPublish(PrivateExtension);
        SdhcTrace(L"dump published", s_CrashdumpEnabled, s_CrashdumpShare.Magic, (ULONG)(ULONG_PTR)SdhcMiniportDriverObject(PrivateExtension));
        SdhcTrace(L"init", s_FastBoard, s_NoFastEmmc,
                  SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE));

    } else {
        ULONG EmmcControl;

        SdhcExtension->CruClkSel = SdhcCrashdumpBorrowCru(PrivateExtension,
                                                          &SdhcExtension->RkEmmc);

        if ((SdhcExtension->RkEmmc == NULL) ||
            (SdhcExtension->RkEmmc->ControllerBase !=
             (ULONGLONG)PhysicalBase.QuadPart)) {

            SdhcExtension->CruClkSel = NULL;
        }

        //
        // Nothing published: crash dumps are off (Parameters\CrashDump is
        // not 1), or the running driver could not be found or is another
        // build. Without the CRU the card clock cannot be set, so the
        // identification would run at the operating rate. Give up before
        // writing a single register; Windows then records a failed dump
        // and the card is left as the crash found it.
        //

        SdhcTrace(L"dump init", (ULONG)PhysicalBase.QuadPart, SdhcExtension->CruClkSel != NULL,
                  SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE));
        if (SdhcExtension->CruClkSel == NULL) {
            return STATUS_NOT_SUPPORTED;
        }

        //
        // Polled from here on: nothing may reach the GIC. dumpsdport also
        // disables the events and resets the host before it starts, so this
        // only covers the time in between.
        //

        SdhcWriteRegisterUshort(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE, 0);
        SdhcWriteRegisterUshort(SdhcExtension, SDHC_ERROR_SIGNAL_ENABLE, 0);

        //
        // EMMC_RST_N survives a controller reset and the firmware leaves it
        // released, so this should never fire. If the card is held in
        // hardware reset, nothing below can reach it: release it and give
        // it tRSCA (200 us) before dumpsdport's CMD0.
        //

        EmmcControl = SdhcReadRegisterUlong(SdhcExtension, DWCMSHC_EMMC_CONTROL);
        if ((EmmcControl & DWCMSHC_EMMC_RST_N) == 0) {
            SdhcWriteRegisterUlong(SdhcExtension,
                                   DWCMSHC_EMMC_CONTROL,
                                   EmmcControl | DWCMSHC_EMMC_RST_N);

            SdPortWait(1000);
        }
    }

    //
    // Initialize host capabilities.
    //

    Capabilities = (PSDPORT_CAPABILITIES) &SdhcExtension->Capabilities;
    CapabilitiesReg.AsUlong =
        SdhcReadRegisterUlong(SdhcExtension, SDHC_CAPABILITIES);

    Capabilities2Reg.AsUlong =
        SdhcReadRegisterUlong(SdhcExtension, SDHC_CAPABILITIES2);

    SpecVersion = SdhcReadRegisterUshort(SdhcExtension, SDHC_VERSION);
    Capabilities->SpecVersion = SpecVersion & 0xFF;
    Capabilities->MaximumOutstandingRequests = SDHC_MAX_OUTSTANDING_REQUESTS;
    Capabilities->MaximumBlockSize =
        (USHORT)(512 << CapabilitiesReg.MaxBlockLength);

    Capabilities->MaximumBlockCount = 0xFFFF;
    Capabilities->BaseClockFrequencyKhz =
        CapabilitiesReg.BaseClockFrequency * 1000;

    Capabilities->DmaDescriptorSize =
        sizeof(SDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY) +
        (CapabilitiesReg.SystemBus64Support ?
        sizeof(ULONGLONG) : sizeof(ULONG));

    Capabilities->AlignmentRequirement = 
        (CapabilitiesReg.SystemBus64Support ? 
            sizeof(ULONGLONG) : sizeof(ULONG)) - 1;

    //
    // For small transfers (SDIO) we want to use PIO for performance,
    // for both reads and writes <= 64 bytes.
    //

    Capabilities->PioTransferMaxThreshold = 64;
    Capabilities->Flags.UsePioForRead = TRUE;
    Capabilities->Flags.UsePioForWrite = TRUE;

    if (CapabilitiesReg.Adma2Support) {
        Capabilities->Supported.ScatterGatherDma = 1;
    }

    if (CapabilitiesReg.SystemBus64Support) {
        Capabilities->Supported.Address64Bit = 1;
    }

    if (CapabilitiesReg.Support8BitBus) {
        Capabilities->Supported.BusWidth8Bit = 1;
    }

    if (CapabilitiesReg.HighSpeedSupport) {
        Capabilities->Supported.HighSpeed = 1;
    }

    if (Capabilities2Reg.SDR50Support) {
        Capabilities->Supported.SDR50 = 1;
        Capabilities->Supported.SignalingVoltage18V = 1;
    }

    if (Capabilities2Reg.DDR50Support) {
        Capabilities->Supported.DDR50 = 1;
        Capabilities->Supported.SignalingVoltage18V = 1;
    }

    if (Capabilities2Reg.SDR104Support) {
        Capabilities->Supported.SDR104 = 1;
        Capabilities->Supported.SignalingVoltage18V = 1;
    }

    Capabilities->Supported.HS200 = 0;
    Capabilities->Supported.HS400 = 0;

    //
    // HS200 only where the table says this driver can set the delay lines
    // up, and only when the firmware's setup option or Parameters\Hs200 asks
    // for it.
    //

    if (!CrashdumpMode &&
        SdhcExtension->RkEmmc->Hs200 &&
        Capabilities->Supported.BusWidth8Bit &&
        !s_Hs200Failed &&
        ((SdhcExtension->RkEmmc->FastDefault && s_FastBoard && !s_NoFastEmmc) ||
         s_Hs200Parameter || SdhcHs200Enabled(PrivateExtension))) {

        SdhcExtension->Hs200Allowed = TRUE;
        Capabilities->Supported.HS200 = 1;
    }

    //
    // The dump copy gets the one mode the running driver is known to run
    // the eMMC in, high speed at 52 MHz. dumpsdport chooses its speed from
    // these bits without the running stack's history (the SD driver next
    // door, dwcmshc, saw it pick UHS-I modes with no voltage switch), and
    // a dump is the wrong place to find out how DDR52 behaves here.
    //

    if (CrashdumpMode) {
        Capabilities->Supported.SDR50 = 0;
        Capabilities->Supported.DDR50 = 0;
        Capabilities->Supported.SDR104 = 0;
    }

    //
    // A SoC whose table entry says high speed only (rk_emmc_soc.h).
    //

    if (SdhcExtension->RkEmmc->NoUhs) {
        Capabilities->Supported.SDR50 = 0;
        Capabilities->Supported.DDR50 = 0;
        Capabilities->Supported.SDR104 = 0;
    }

    if (Capabilities2Reg.DriverTypeA) {
        Capabilities->Supported.DriverTypeA = 1;
    }

    if (Capabilities2Reg.DriverTypeC) {
        Capabilities->Supported.DriverTypeC = 1;
    }

    if (Capabilities2Reg.DriverTypeD) {
        Capabilities->Supported.DriverTypeD = 1;
    }

    Capabilities->Supported.DriverTypeB = 1;

    if (Capabilities2Reg.UseTuningForSDR50 && !CrashdumpMode) {
        Capabilities->Supported.TuningForSDR50 = 1;
    }

    if (Capabilities2Reg.RetuningTimerCount != 0) {
        Capabilities->TuningTimerCountInSeconds =
            (1 << (Capabilities2Reg.RetuningTimerCount - 1));
    }

    if (Capabilities2Reg.RetuningModes == 0) {
        Capabilities->Supported.SoftwareTuning = 1;
    }

    Capabilities->Supported.AutoCmd12 = 1;
    if (SpecVersion >= SDHC_SPEC_VERSION_3) {
        Capabilities->Supported.AutoCmd23 = 1;
    }

    if (CapabilitiesReg.Voltage18) {
        Capabilities->Supported.Voltage18V;
    }

    if (CapabilitiesReg.Voltage30) {
        Capabilities->Supported.Voltage30V;
    }

    if (CapabilitiesReg.Voltage33) {
        Capabilities->Supported.Voltage33V;
    }

    //
    // Find the current limits suppported by the controller.
    //

    CurrentLimitMask = 0;
    CurrentLimitShift = 0;
    if (Capabilities->Supported.Voltage33V) {
        CurrentLimitMask = 0xFF;
        CurrentLimitShift = 0;

    } else if (Capabilities->Supported.Voltage30V) {
        CurrentLimitMask = 0xFF00;
        CurrentLimitShift = 8;

    } else if (Capabilities->Supported.Voltage18V) {
        CurrentLimitMask = 0xFF0000;
        CurrentLimitShift = 16;
    }

    CurrentLimits = SdhcReadRegisterUlong(SdhcExtension, SDHC_MAXIMUM_CURRENT);
    CurrentLimitMax = 
        ((CurrentLimits & CurrentLimitMask) >> CurrentLimitShift) * 4;

    if (CurrentLimitMax >= 800) {
        Capabilities->Supported.Limit800mA;
    }

    if (CurrentLimitMax >= 600) {
        Capabilities->Supported.Limit600mA;
    }

    if (CurrentLimitMax >= 400) {
        Capabilities->Supported.Limit400mA;
    }

    if (CurrentLimitMax >= 200) {
        Capabilities->Supported.Limit200mA;
    }

    //
    // The bugcheck may have caught the controller in the middle of a
    // command or an ADMA transfer that will never be completed. Stop both
    // state machines now, so nothing runs between here and dumpsdport's own
    // ResetHost(All). CMD and DAT resets keep the vendor bits (ResetHost
    // restores MISC_INTCLK_EN anyway) and leave the card alone; dumpsdport's
    // CMD0 then returns the card to idle from whatever state it was left in.
    //

    if (CrashdumpMode) {
        NTSTATUS Status;

        Status = SdhcResetHost(SdhcExtension, SdResetTypeDat);
        if (NT_SUCCESS(Status)) {
            Status = SdhcResetHost(SdhcExtension, SdResetTypeCmd);
        }

        if (!NT_SUCCESS(Status)) {
            return Status;
        }
    }

    //
    // The single active request.
    //

    SdhcExtension->OutstandingRequest = NULL;

    return STATUS_SUCCESS;
}

NTSTATUS
SdhcSlotIssueBusOperation(
    _In_ PVOID PrivateExtension,
    _In_ PSDPORT_BUS_OPERATION BusOperation
    )

/*++

Routine Description:

    Issue host bus operation specified by BusOperation.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    BusOperation - Bus operation to perform.

Return value:

    NTSTATUS - Return value of the bus operation performed.

--*/

{

    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    Status = STATUS_INVALID_PARAMETER;
    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    switch (BusOperation->Type) {
    case SdResetHost:
        Status = SdhcResetHost(SdhcExtension, 
                               BusOperation->Parameters.ResetType);

        break;

    case SdSetClock:
        Status = SdhcSetClock(SdhcExtension,
                              BusOperation->Parameters.FrequencyKhz);

        break;

    case SdSetVoltage:
        Status = SdhcSetVoltage(SdhcExtension,
                                BusOperation->Parameters.Voltage);

        break;

    case SdSetBusWidth:
        Status = SdhcSetBusWidth(SdhcExtension,
                                 BusOperation->Parameters.BusWidth);

        break;

    case SdSetBusSpeed:
        Status = SdhcSetSpeed(SdhcExtension, BusOperation->Parameters.BusSpeed);
        break;

    case SdSetSignalingVoltage:
        Status = 
            SdhcSetSignaling(
                SdhcExtension, 
                (BOOLEAN)(BusOperation->Parameters.SignalingVoltage == 
                          SdSignalingVoltage18));

        break;

    case SdSetDriveStrength:
        //Status = SdhcSetDriveStrength(SdhcExtension,
        //                            BusOperation->Parameters.DriveStrength);
        break;

    case SdSetDriverType:
        //Status = SdhcSetDriverType(SdhcExtension,
        //                         BusOperation->Parameters.DriverType);

        break;

    case SdSetPresetValue:
        Status = SdhcSetPresetValue(
                    SdhcExtension,
                    BusOperation->Parameters.PresetValueEnabled);

        break;

    case SdSetBlockGapInterrupt:
        Status = SdhcEnableBlockGapInterrupt(
                    SdhcExtension,
                    BusOperation->Parameters.BlockGapIntEnabled);

        break;

    case SdExecuteTuning:
        Status = SdhcExecuteTuning(SdhcExtension);
        break;

    default:
        Status = STATUS_INVALID_PARAMETER;
        break; 
    }

    return Status;
}

BOOLEAN
SdhcSlotGetCardDetectState(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Determine whether a card is inserted in the slot.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    TRUE - Card is inserted.

    FALSE - Slot is empty.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    return SdhcIsCardInserted(SdhcExtension);
}

BOOLEAN
SdhcSlotGetWriteProtectState(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Determine whether the slot write protection is engaged.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    TRUE - Slot is write protected.

    FALSE - Slot is writable.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    return SdhcIsWriteProtected(SdhcExtension);
}

BOOLEAN
SdhcSlotInterrupt(
    _In_ PVOID PrivateExtension,
    _Out_ PULONG Events,
    _Out_ PULONG Errors,
    _Out_ PBOOLEAN CardChange,
    _Out_ PBOOLEAN SdioInterrupt,
    _Out_ PBOOLEAN Tuning
    )

/*++

Routine Description:

    Level triggered DIRQL interrupt handler (ISR) for this controller.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    Whether the interrupt is handled.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    *Events = (ULONG) SdhcGetInterruptStatus(SdhcExtension);

    *Errors = 0;
    *CardChange = FALSE;
    *SdioInterrupt = FALSE;
    *Tuning = FALSE;

    //
    // If there aren't any events to handle, then we don't need to
    // process anything.
    //

    if (*Events == 0) {
        return FALSE;
    }

    if (*Events & SDHC_IS_ERROR_INTERRUPT) {
        *Errors = (ULONG) SdhcGetErrorStatus(SdhcExtension);
    }

    //
    // If a card has changed, notify the port driver.
    //

    if (*Events & SDHC_IS_CARD_DETECT) {
        *CardChange = TRUE;
    }

    //
    // If we have an external SDIO interrupt, notify the port driver.
    //
    
    if (*Events & SDHC_IS_CARD_INTERRUPT) {
        *SdioInterrupt = TRUE; 
    }

    //
    // If there's a tuning request, notify the port driver.
    //

    if (*Events & SDHC_IS_TUNING_INTERRUPT) {
        *Tuning = TRUE;
    }

    //
    // Acknowledge/clear interrupt status. Request completions will occur in
    // the port driver's slot completion DPC. We need to make the members of 
    // SDPORT_REQUEST that only the port driver uses opaque to the miniport.
    // See how Storport does this (if it does).
    //

    SdhcAcknowledgeInterrupts(SdhcExtension, (USHORT) *Events);
    *Events &= ~(SDHC_IS_CARD_DETECT |
                 SDHC_IS_CARD_INTERRUPT |
                 SDHC_IS_TUNING_INTERRUPT);

    return (BOOLEAN)((*Events != 0) || (*CardChange) || (*SdioInterrupt) || (*Tuning));
}

NTSTATUS
SdhcSlotIssueRequest(
    _In_ PVOID PrivateExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Issue hardware request specified by Request.

Arguments:

    PrivateExtension - This driver's device extension (SdhcExtension).

    Request - Request operation to perform.

Return value:

    NTSTATUS - Return value of the request performed.

--*/

{
    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;

    if (SdhcExtension->CrashdumpMode &&
        (Request->Type != SdRequestTypeStartTransfer) &&
        !SdhcCrashdumpCommandAllowed(&Request->Command)) {

        return STATUS_INVALID_DEVICE_REQUEST;
    }

    //
    // Mark the current request as being outstanding.
    //

    if (InterlockedExchangePointer(
        (void *volatile *) & SdhcExtension->OutstandingRequest, Request) != NULL) {
        // Previous request in progress.
    }

    if ((s_TraceLeft != 0) && (Request->Type != SdRequestTypeStartTransfer)) {
        s_TraceLeft -= 1;
        SdhcTrace(L"cmd", Request->Command.Index, Request->Command.Argument,
                  Request->Command.BlockCount);
    }

    //
    // Dispatch the request based off of the request type.
    //

    switch (Request->Type) {
    case SdRequestTypeCommandNoTransfer:
    case SdRequestTypeCommandWithTransfer:
        Status = SdhcSendCommand(SdhcExtension, Request);
        break;

    case SdRequestTypeStartTransfer:
        Status = SdhcStartTransfer(SdhcExtension, Request);
        break;

    default:
        Status = STATUS_NOT_SUPPORTED;
        break;
    }

    return Status;
}

VOID
SdhcSlotGetResponse(
    _In_ PVOID PrivateExtension,
    _In_ PSDPORT_COMMAND Command,
    _Out_ PVOID ResponseBuffer
    )

/*++

Routine Description:

    Return the response data for a given command back to the port driver.

Arguments:

    PrivateExtension - This driver's device extension (SdhcExtension).

    Command - Command for which we're getting the response.

    ResponseBuffer - Response data for the given command.

Return value:

    None.

--*/

{

    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    Status = SdhcGetResponse(SdhcExtension, Command, ResponseBuffer);
    NT_ASSERT(NT_SUCCESS(Status));
}

VOID
SdhcRequestDpc(
    _In_ PVOID PrivateExtension,
    _Inout_ PSDPORT_REQUEST Request,
    _In_ ULONG Events,
    _In_ ULONG Errors
    )

/*++

Routine Description:

    DPC for interrupts associated with the given request.

Arguments:

    PrivateExtension - This driver's device extension (SdhcExtension).

    Request - Request operation to perform.

Return value:

    NTSTATUS - Return value of the request performed.

--*/

{
    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    SdhcExtension = (PSDHC_EXTENSION)PrivateExtension;

    //
    // Save current events, since we may not be waiting for them
    // at this stage, but we may be on the next phase of the command 
    // processing.
    // For instance with short data read requests, the transfer is probably
    // completed by the time the command is done.
    // If that case if we wait for that events after it has already arrived,
    // we will fail with timeout.
    //

    InterlockedOr((PLONG)&SdhcExtension->CurrentEvents, Events);

    //
    // Check for out of sequence call?
    // SDPORT does not maintain a request state, so we may get a request that
    // has not been issued yet!
    //

    if (InterlockedExchangePointer(
        (void *volatile *) & SdhcExtension->OutstandingRequest, 
        SdhcExtension->OutstandingRequest) == NULL) {
        return;
    }

    //
    // Clear the request's required events if they have completed.
    //

    Request->RequiredEvents &= ~Events;

    //
    // If there are errors, we need to fail whatever outstanding request
    // was on the bus. Otherwise, the request succeeded.
    // 

    if (Errors) {
        if (s_ErrorsLeft != 0) {
            s_ErrorsLeft -= 1;
            SdhcTrace(SdhcExtension->Hs400Card ? L"ERROR hs400" : L"ERROR",
                      Errors, Request->Command.Index, Request->Command.Argument);
        }

        if (SdhcExtension->Hs200Active) {
            SdhcExtension->Hs200Error = TRUE;
            if (SdhcExtension->Hs400Card) {
                if (s_Hs400Error &&
                    (s_Hs400LastIndex == Request->Command.Index) &&
                    (s_Hs400LastArgument == Request->Command.Argument)) {

                    s_Hs400Again = TRUE;
                }

                s_Hs400LastIndex = Request->Command.Index;
                s_Hs400LastArgument = Request->Command.Argument;
                s_Hs400Error = TRUE;
            }
        }

        Request->RequiredEvents = 0;
        InterlockedAnd((PLONG)&SdhcExtension->CurrentEvents, 0);
        Status = SdhcConvertErrorToStatus((USHORT) Errors);
        SdhcCompleteRequest(SdhcExtension, Request, Status);

    } else if (Request->RequiredEvents == 0) {
        if (Request->Status != STATUS_MORE_PROCESSING_REQUIRED) {
            Request->Status = STATUS_SUCCESS;
        }

        SdhcCompleteRequest(SdhcExtension, Request, Request->Status);
    }
}

VOID
SdhcSlotToggleEvents(
    _In_ PVOID PrivateExtension,
    _In_ ULONG EventMask,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Enable or disable the given event mask.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    Events - The event mask to toggle.

    Enable - TRUE to enable, FALSE to disable.

Return value:

    None.

--*/

{

    USHORT InterruptMask;
    PSDHC_EXTENSION SdhcExtension;

    InterruptMask = SdhcConvertEventsToHwMask(EventMask);
    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    if (Enable) {
        SdhcEnableInterrupt(SdhcExtension, 
                            InterruptMask);

    } else {
        SdhcDisableInterrupt(SdhcExtension, 
                             InterruptMask);
    }
}

VOID
SdhcSlotClearEvents(
    _In_ PVOID PrivateExtension,
    _In_ ULONG EventMask
    )

{

    USHORT Interrupts;
    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    Interrupts = SdhcConvertEventsToHwMask(EventMask);
    SdhcAcknowledgeInterrupts(SdhcExtension, Interrupts);
}

VOID
SdhcSaveContext(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Save slot register context.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    None.

--*/

{
    UNREFERENCED_PARAMETER(PrivateExtension);
}

VOID
SdhcRestoreContext(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Restore slot register context from a previously saved context.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    None.

--*/

{
    UNREFERENCED_PARAMETER(PrivateExtension);
}

NTSTATUS
SdhcPoFxPowerControlCallback(
    _In_ PSD_MINIPORT Miniport,
    _In_ LPCGUID PowerControlCode,
    _In_reads_bytes_opt_(InputBufferSize) PVOID InputBuffer,
    _In_ SIZE_T InputBufferSize,
    _Out_writes_bytes_opt_(OutputBufferSize) PVOID OutputBuffer,
    _In_ SIZE_T OutputBufferSize,
    _Out_opt_ PSIZE_T BytesReturned
    )

/*++

Routine Description:

    Handle any PoFxPowerControl callbacks.

Arguments:

    Miniport - Miniport interface for the controller.

    PowerControlCode - GUID defining a platform-specific PoFxPowerControl
                       method.

    InputBuffer - Buffer containing any input arguments.

    InputBufferSize - Size of InputBuffer in bytes.

    OutputBuffer - Buffer containing any output results.

    OutputBufferSize - Size of OutputBuffer in bytes.

    BytesReturned - Number of bytes returned.

Return value:

    NTSTATUS

--*/

{

    UNREFERENCED_PARAMETER(Miniport);
    UNREFERENCED_PARAMETER(PowerControlCode);
    UNREFERENCED_PARAMETER(InputBuffer);
    UNREFERENCED_PARAMETER(InputBufferSize);
    UNREFERENCED_PARAMETER(OutputBuffer);
    UNREFERENCED_PARAMETER(OutputBufferSize);
    UNREFERENCED_PARAMETER(BytesReturned);

    return STATUS_NOT_IMPLEMENTED;
}

VOID
SdhcCleanup(
    _In_ PSD_MINIPORT Miniport
    )

/*++

Routine Description:

    Cleanup any memory allocations done during the lifetime of the driver.

Arguments:

    Miniport - Miniport interface for the controller.

Return value:

    NTSTATUS

--*/

{
    UNREFERENCED_PARAMETER(Miniport);

    if (s_CruClkSel != NULL) {

        //
        // Withdraw the mapping from the dump copy before it goes away.
        //

        s_CrashdumpShare.Magic = 0;
        KeMemoryBarrier();
        MmUnmapIoSpace((PVOID)s_CruClkSel, sizeof(ULONG));
        s_CruClkSel = NULL;
    }

    s_pDriverObject = NULL;
}

//-----------------------------------------------------------------------------
// Host routine implementations.
//-----------------------------------------------------------------------------

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcResetHost(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ SDPORT_RESET_TYPE ResetType
    )

/*++

Routine Description:

    Execute a soft reset to the socket specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    ResetType - Either full, CMD, or DAT reset.

Return value:

    STATUS_SUCCESS - Reset succeeded.

    STATUS_INVALID_PARAMETER - Invalid reset type chosen.

--*/

{

    UCHAR HostControl;
    UCHAR Reset;
    UCHAR Retries;
    UCHAR Mask;
    ULONG MiscCon;
    ULONG EmmcControl;
    BOOLEAN Aborted;

    switch (ResetType) {
    case SdResetTypeAll:
        Mask = SDHC_RESET_ALL;
        break;

    case SdResetTypeCmd:
        Mask = SDHC_RESET_CMD;
        break;

    case SdResetTypeDat:
        Mask = SDHC_RESET_DAT;
        break;

    default:
        return STATUS_INVALID_PARAMETER;
    }

    Aborted = FALSE;
    if (InterlockedExchangePointer(
        (void *volatile *) & SdhcExtension->OutstandingRequest, NULL) != NULL) {
        // Aborted previous request.
        Aborted = TRUE;
    }

    //
    // A reset clears Rockchip vendor bits that no standard SDHCI path knows
    // to set again. Read the one mainline preserves before it goes.
    //

    MiscCon = SdhcReadRegisterUlong(SdhcExtension, DWCMSHC_EMMC_MISC_CON);

    //
    // Reset the host controller.
    //

    Retries = 100;
    SdhcWriteRegisterUchar(SdhcExtension, SDHC_RESET, Mask);
    do {
        Retries -= 1;
        if (Retries == 0) {
            return STATUS_IO_TIMEOUT;
        }

        Reset = SdhcReadRegisterUchar(SdhcExtension, SDHC_RESET);

        if ((Reset & Mask) != 0) {
            SdPortWait(1000);
        }

    } while ((Reset & Mask) != 0);

    //
    // MISC_INTCLK_EN keeps the controller's internal clock running. As
    // mainline rk35xx_sdhci_reset() does, write it back together with the
    // pre-reset value after every reset, whatever the reset type.
    //

    SdhcWriteRegisterUlong(SdhcExtension,
                           DWCMSHC_EMMC_MISC_CON,
                           MiscCon | DWCMSHC_MISC_INTCLK_EN);

    if (Mask == SDHC_RESET_ALL) {

        //
        // CARD_IS_EMMC was measured cleared by RESET_ALL on RK3576
        // (EMMC_RST_N was not). This controller only ever drives eMMC.
        //

        EmmcControl = SdhcReadRegisterUlong(SdhcExtension, DWCMSHC_EMMC_CONTROL);
        SdhcWriteRegisterUlong(SdhcExtension,
                               DWCMSHC_EMMC_CONTROL,
                               (EmmcControl & ~DWCMSHC_ENHANCED_STROBE) |
                               DWCMSHC_CARD_IS_EMMC);
    }

    //
    // Set the max HW timeout for bus operations.
    //

    SdhcWriteRegisterUchar(SdhcExtension,
                           SDHC_TIMEOUT_CONTROL,
                           SDHC_TC_MAX_DATA_TIMEOUT);

    //
    // Clear detection interrupt after reset, we will pick up the
    // status from the present state register
    //

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_STATUS,
                            0xFFFF);

    //
    // Initialize DMA if the controller supports it.
    //

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    HostControl &= ~SDHC_HC_DMA_SELECT_MASK;
    if (SdhcExtension->Capabilities.Supported.ScatterGatherDma) {
        if (SdhcExtension->Capabilities.Supported.Address64Bit) {
            HostControl |= SDHC_HC_DMA_SELECT_ADMA64;

        } else {
            HostControl |= SDHC_HC_DMA_SELECT_ADMA32;
        }
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);

    SdhcTrace(L"reset", Mask, Aborted,
              SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE));

    if (Mask == SDHC_RESET_ALL) {

        //
        // The card is identified again from here, at 400 kHz.
        //

        SdhcHs200Leave(SdhcExtension);
        SdhcExtension->Hs200Requested = FALSE;
        SdhcExtension->Hs200Error = FALSE;
        SdhcExtension->Hs400Card = FALSE;
        if (s_Hs400Error) {
            s_Hs400Failed = TRUE;
        }

    } else if (SdhcExtension->Hs200Active) {

        //
        // sdport resets the command line (and the data lines) after a
        // request failed or timed out. sdport never tunes again, so that is
        // done here; when it does not help, whatever follows runs at 52 MHz.
        // The failed request is still completed with its error, and the disk
        // class driver sends it again.
        //

        if (Aborted) {
            SdhcExtension->Hs200Error = TRUE;
            if (SdhcExtension->Hs400Card) {
                s_Hs400Error = TRUE;
            }
        }

        if (SdhcExtension->Hs200Error &&
            !s_Hs200Retuning &&
            (KeGetCurrentIrql() == PASSIVE_LEVEL)) {

            if (SdhcHs200Retune(SdhcExtension)) {
                return STATUS_SUCCESS;
            }

            return SdhcHs200Fallback(SdhcExtension, L"bus error");
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS
DwcSdhcRkConfigurePhy(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG Frequency
    )
{
    if (Frequency < 100000000) {
        SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_CTRL, 0);
        SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_RXCLK, 0);
        SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_TXCLK, 0);
        SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_STRBIN,
            DWCMSHC_EMMC_DLL_STRBIN_DLYENA | DWCMSHC_EMMC_DLL_STRBIN_DELAY_NUM_SEL
            | DWCMSHC_EMMC_DLL_STRBIN_DELAY_NUM_DEFAULT << DWCMSHC_EMMC_DLL_STRBIN_DELAY_NUM_SHIFT);
        SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_CMDOUT, 0);

        return STATUS_SUCCESS;
    }
    else {
        return STATUS_NOT_SUPPORTED;
    }
}

NTSTATUS
DwcSdhcRkSetClock(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG TargetFrequencyKhz
    )
{
    ULONG FrequencyHz;
    ULONG Value;

    FrequencyHz = TargetFrequencyKhz * 1000;
    if (FrequencyHz == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    //
    // In crashdump mode this is the running driver's mapping, borrowed;
    // SdhcSlotInitialize refuses the dump copy when it could not be found,
    // so NULL here only happens in the running driver if mapping failed.
    //

    if ((SdhcExtension->CruClkSel != NULL) && (SdhcExtension->RkEmmc != NULL)) {

        //
        // Take the parent that gets closest to the requested rate without
        // going over it, rounding each divider up so the card is never
        // clocked faster than asked (RkEmmcClockSelect). RK3576: 52 MHz
        // gives GPLL / 23 = 51.65 MHz, 200 MHz gives CPLL / 5, and 400 kHz
        // gives xin24m / 60. RK3566 has fixed taps: 52 MHz gives cpll_50m,
        // 400 kHz the 375 kHz one. RK3588: 52 MHz gives CPLL / 29, 200 MHz
        // GPLL / 6. Nothing reaches a rate this low: the slowest clock
        // there is.
        //

        Value = RkEmmcClockSelect(SdhcExtension->RkEmmc, FrequencyHz);
        WRITE_REGISTER_ULONG((volatile ULONG *)SdhcExtension->CruClkSel, Value);
    }

    //
    // DwcSdhcRkConfigurePhy compares against a rate in Hz.
    //

    return DwcSdhcRkConfigurePhy(SdhcExtension, FrequencyHz);
}

//
// HS200
//
// Off unless the firmware (SdhcHs200Enabled) or Parameters\Hs200 asks. sdport switches the
// card to HS200 timing at 400 kHz, then sets 200 MHz, then asks for tuning,
// and gives the disk up if either fails; it never tunes again. So nothing
// here may fail as long as the card can still be reached: whatever goes wrong
// ends in SdhcHs200Fallback, which switches the card back to high speed
// timing and carries on at 52 MHz.
//

typedef struct _SDHC_EVENT_STATE {
    USHORT InterruptStatusEnable;
    USHORT ErrorStatusEnable;
    USHORT InterruptSignalEnable;
    USHORT ErrorSignalEnable;
} SDHC_EVENT_STATE, *PSDHC_EVENT_STATE;

static
VOID
SdhcPolledClearStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )
{
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS, 0xFFFF);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_INTERRUPT_STATUS, 0x7FFF);
}

static
VOID
SdhcPolledBegin(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _Out_ PSDHC_EVENT_STATE State
    )

/*++

Routine Description:

    Take the interrupt away from sdport while this driver issues commands of
    its own: status bits still latch, nothing is signalled.

--*/

{
    State->InterruptStatusEnable =
        SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_STATUS_ENABLE);
    State->ErrorStatusEnable =
        SdhcReadRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS_ENABLE);
    State->InterruptSignalEnable =
        SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE);
    State->ErrorSignalEnable =
        SdhcReadRegisterUshort(SdhcExtension, SDHC_ERROR_SIGNAL_ENABLE);

    SdhcWriteRegisterUshort(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE, 0);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_ERROR_SIGNAL_ENABLE, 0);
    SdhcPolledClearStatus(SdhcExtension);
    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_STATUS_ENABLE,
                            SDHC_IS_CMD_COMPLETE |
                            SDHC_IS_TRANSFER_COMPLETE |
                            SDHC_IS_BUFFER_READ_READY);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS_ENABLE, 0xFFFF);
}

static
VOID
SdhcPolledEnd(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ const SDHC_EVENT_STATE *State
    )
{
    SdhcPolledClearStatus(SdhcExtension);
    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_STATUS_ENABLE,
                            State->InterruptStatusEnable);
    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_ERROR_STATUS_ENABLE,
                            State->ErrorStatusEnable);
    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_SIGNAL_ENABLE,
                            State->InterruptSignalEnable);
    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_ERROR_SIGNAL_ENABLE,
                            State->ErrorSignalEnable);
}

static
BOOLEAN
SdhcPolledWaitIdle(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG InhibitMask
    )
{
    ULONG Loop;

    for (Loop = 0; Loop < 5000; Loop++) {
        if ((SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE) &
             InhibitMask) == 0) {

            return TRUE;
        }

        KeStallExecutionProcessor(10);
    }

    return FALSE;
}

static
NTSTATUS
SdhcPolledCommand(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ USHORT Command,
    _In_ ULONG Argument,
    _In_ ULONG InhibitMask,
    _Out_opt_ PULONG Response
    )

/*++

Routine Description:

    One command without data and with a 48 bit response, polled. Command is
    the whole command register value. Busy after an R1b response is left to
    the caller, who asks the card (SdhcPolledWaitTransfer).

--*/

{
    USHORT Error;
    USHORT Events;
    ULONG Loop;

    if (Response != NULL) {
        *Response = 0;
    }

    if (!SdhcPolledWaitIdle(SdhcExtension, InhibitMask)) {
        return STATUS_IO_TIMEOUT;
    }

    SdhcPolledClearStatus(SdhcExtension);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_ARGUMENT, Argument);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_TRANSFER_MODE, 0);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_COMMAND, Command);

    //
    // 96 bits at 400 kHz are 240 us; the controller reports a missing
    // response by itself.
    //

    for (Loop = 0; Loop < 1000; Loop++) {
        Events = SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_STATUS);
        if ((Events & SDHC_IS_ERROR_INTERRUPT) != 0) {
            Error = SdhcReadRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS);
            SdhcPolledClearStatus(SdhcExtension);
            return (Error != 0) ?
                SdhcConvertErrorToStatus(Error) : STATUS_IO_DEVICE_ERROR;
        }

        if ((Events & SDHC_IS_CMD_COMPLETE) != 0) {
            if (Response != NULL) {
                *Response = SdhcReadRegisterUlong(SdhcExtension, SDHC_RESPONSE);
            }

            return STATUS_SUCCESS;
        }

        KeStallExecutionProcessor(10);
    }

    return STATUS_IO_TIMEOUT;
}

#define SDHC_POLLED_R1      (SDHC_CMD_RESPONSE_48BIT_NOBUSY |   \
                             SDHC_CMD_CRC_CHECK_ENABLE |        \
                             SDHC_CMD_INDEX_CHECK_ENABLE)

#define SDHC_POLLED_R1B     (SDHC_CMD_RESPONSE_48BIT_WBUSY |    \
                             SDHC_CMD_CRC_CHECK_ENABLE |        \
                             SDHC_CMD_INDEX_CHECK_ENABLE)

// The card's status (JESD84-B51 6.13): state, ready for data, switch error
#define SDHC_CARD_STATE(R)          (((R) >> 9) & 0xF)
#define SDHC_CARD_STATE_TRAN        4
#define SDHC_CARD_STATE_DATA        5
#define SDHC_CARD_STATE_RCV         6
#define SDHC_CARD_READY_FOR_DATA    0x00000100
#define SDHC_CARD_SWITCH_ERROR      0x00000080

// The longest one wait for the card's transfer state, and the longest the
// whole way back from HS200 may keep trying, in 100 ns. A switch (CMD6) that
// works takes well under a second.
#define SDHC_POLLED_BUSY_100NS      (2ULL * 10 * 1000 * 1000)
#define SDHC_FALLBACK_100NS         (5ULL * 10 * 1000 * 1000)

// The clock after a way back that failed. The card may still be in HS200
// timing then, where the sampling point matters at speed; at 26 MHz a data
// bit stands for 38 ns, far longer than the card's output delay.
#define SDHC_FALLBACK_FAILED_KHZ    26000

static
NTSTATUS
SdhcPolledWaitTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _Out_ PULONG CardStatus
    )

/*++

Routine Description:

    Bring the card to its transfer state: stop a data transfer it still
    waits for (CMD12), then ask with CMD13 until it has finished programming.
    The status returned collects the error bits of every answer, which the
    card clears as it reports them.

    Gives up after SDHC_POLLED_BUSY_100NS whatever the card and the
    controller answer: the loop count alone does not say how long a round
    takes.

--*/

{
    ULONGLONG Deadline;
    ULONG Loop;
    ULONG Response;
    ULONG Seen;
    ULONG State;
    NTSTATUS Status;

    Seen = 0;
    *CardStatus = 0;
    Status = STATUS_IO_TIMEOUT;
    Deadline = KeQueryInterruptTime() + SDHC_POLLED_BUSY_100NS;
    for (Loop = 0; Loop < 2000; Loop++) {
        if (KeQueryInterruptTime() >= Deadline) {
            return STATUS_IO_TIMEOUT;
        }

        Status = SdhcPolledCommand(SdhcExtension,
                                   (13 << 8) | SDHC_POLLED_R1,
                                   (ULONG)SdhcExtension->Rca << 16,
                                   SDHC_PS_CMD_INHIBIT,
                                   &Response);

        if (NT_SUCCESS(Status)) {
            Seen |= Response;
            State = SDHC_CARD_STATE(Response);
            if ((State == SDHC_CARD_STATE_TRAN) &&
                ((Response & SDHC_CARD_READY_FOR_DATA) != 0)) {

                *CardStatus = Seen;
                return STATUS_SUCCESS;
            }

            if ((State == SDHC_CARD_STATE_DATA) ||
                (State == SDHC_CARD_STATE_RCV)) {

                (VOID)SdhcPolledCommand(SdhcExtension,
                                        (12 << 8) |
                                        SDHC_CMD_TYPE_ABORT |
                                        SDHC_POLLED_R1B,
                                        0,
                                        SDHC_PS_CMD_INHIBIT,
                                        NULL);
            }

            Status = STATUS_IO_TIMEOUT;

        } else {

            //
            // No usable answer: the command line's state machine has to be
            // reset before it takes another command.
            //

            (VOID)SdhcResetHost(SdhcExtension, SdResetTypeCmd);
            if (Loop > 20) {
                return Status;
            }
        }

        SdPortWait(1000);
    }

    return Status;
}

// CMD6 arguments: write one byte of the extended CSD (JESD84-B51 6.6.1)
#define SDHC_SWITCH(Index, Value)   (0x03000000 | ((Index) << 16) | ((Value) << 8))
#define SDHC_SWITCH_8BIT            SDHC_SWITCH(183, 0x02)
#define SDHC_SWITCH_8BIT_DDR_STROBE SDHC_SWITCH(183, 0x86)
#define SDHC_SWITCH_HIGH_SPEED      SDHC_SWITCH(185, 1)
#define SDHC_SWITCH_HS200           SDHC_SWITCH(185, 2)
#define SDHC_SWITCH_HS400           SDHC_SWITCH(185, 3)

// Bytes of the extended CSD
#define SDHC_EXT_CSD_BYTES          512
#define SDHC_EXT_CSD_STROBE         184     // bit 0: enhanced strobe
#define SDHC_EXT_CSD_HS_TIMING      185
#define SDHC_EXT_CSD_CARD_TYPE      196     // bit 6: HS400 at 1.8 V

static
NTSTATUS
SdhcPolledSwitch(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG Argument
    )

/*++

Routine Description:

    One CMD6, between SdhcPolledBegin and SdhcPolledEnd: wait until the card
    can take it, send it, wait until it is done and look at its verdict.

--*/

{
    ULONG CardStatus;
    NTSTATUS Status;

    Status = SdhcPolledWaitTransfer(SdhcExtension, &CardStatus);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    Status = SdhcPolledCommand(SdhcExtension,
                               (6 << 8) | SDHC_POLLED_R1B,
                               Argument,
                               SDHC_PS_CMD_INHIBIT | SDHC_PS_DAT_INHIBIT,
                               NULL);

    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    Status = SdhcPolledWaitTransfer(SdhcExtension, &CardStatus);
    if (NT_SUCCESS(Status) && ((CardStatus & SDHC_CARD_SWITCH_ERROR) != 0)) {
        Status = STATUS_IO_DEVICE_ERROR;
    }

    return Status;
}

static
NTSTATUS
SdhcPolledReadExtCsd(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _Out_writes_(SDHC_EXT_CSD_BYTES / sizeof(ULONG)) PULONG Data
    )

/*++

Routine Description:

    CMD8, between SdhcPolledBegin and SdhcPolledEnd: the 512 bytes of the
    extended CSD through the data port. The controller checks the CRC.

--*/

{
    USHORT Error;
    USHORT Events;
    ULONG Index;
    ULONG Loop;
    USHORT Wanted;

    RtlZeroMemory(Data, SDHC_EXT_CSD_BYTES);
    if (!SdhcPolledWaitIdle(SdhcExtension,
                            SDHC_PS_CMD_INHIBIT | SDHC_PS_DAT_INHIBIT)) {

        return STATUS_IO_TIMEOUT;
    }

    SdhcPolledClearStatus(SdhcExtension);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_SIZE, SDHC_EXT_CSD_BYTES);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_COUNT, 1);
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_ARGUMENT, 0);
    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_TRANSFER_MODE,
                            SDHC_TM_TRANSFER_READ);

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_COMMAND,
                            (8 << 8) | SDHC_CMD_DATA_PRESENT | SDHC_POLLED_R1);

    //
    // First the data in the buffer, then the end of the transfer.
    //

    Wanted = SDHC_IS_BUFFER_READ_READY;
    for (Loop = 0; Loop < 10000; Loop++) {
        Events = SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_STATUS);
        if ((Events & SDHC_IS_ERROR_INTERRUPT) != 0) {
            Error = SdhcReadRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS);
            SdhcPolledClearStatus(SdhcExtension);
            return (Error != 0) ?
                SdhcConvertErrorToStatus(Error) : STATUS_IO_DEVICE_ERROR;
        }

        if ((Events & Wanted) != 0) {
            if (Wanted == SDHC_IS_TRANSFER_COMPLETE) {
                return STATUS_SUCCESS;
            }

            for (Index = 0; Index < SDHC_EXT_CSD_BYTES / sizeof(ULONG); Index++) {
                Data[Index] = SdhcReadRegisterUlong(SdhcExtension, SDHC_DATA_PORT);
            }

            Wanted = SDHC_IS_TRANSFER_COMPLETE;
            continue;
        }

        KeStallExecutionProcessor(10);
    }

    return STATUS_IO_TIMEOUT;
}

static
NTSTATUS
SdhcHs200StopCard(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    400 kHz with the controller in its plain mode, where the timing the card
    is in does not matter for commands, and the card in its transfer state.

    After a failed transfer the card may still be sending or receiving. The
    controller takes that for a transfer of its own as soon as the clock
    runs, and the next command with data then never starts: so its data line
    is reset once more after the card has been stopped.

--*/

{
    ULONG CardStatus;
    SDHC_EVENT_STATE State;
    NTSTATUS Status;

    SdhcHs200Leave(SdhcExtension);
    (VOID)SdhcResetHost(SdhcExtension, SdResetTypeCmd);
    (VOID)SdhcResetHost(SdhcExtension, SdResetTypeDat);
    Status = SdhcSetClock(SdhcExtension, 400);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    SdhcPolledBegin(SdhcExtension, &State);
    Status = SdhcPolledWaitTransfer(SdhcExtension, &CardStatus);
    SdhcPolledEnd(SdhcExtension, &State);
    SdhcTrace(L"stopped", Status, CardStatus,
              SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE));
    (VOID)SdhcResetHost(SdhcExtension, SdResetTypeCmd);
    (VOID)SdhcResetHost(SdhcExtension, SdResetTypeDat);
    return Status;
}

static
VOID
SdhcHs200SetHostMode(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ USHORT Mode
    )

/*++

Routine Description:

    Write the UHS mode and 1.8 V bits, and drop the tuning result. The card
    clock must be off. The bits only select the controller's timing: the
    eMMC's I/O supply is fixed.

--*/

{
    USHORT HostControl2;

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);
    HostControl2 &= ~(SDHC_HC2_UHS_MODES |
                      SDHC_HC2_1_8V_SIGNALING |
                      SDHC_HC2_EXECUTE_TUNING |
                      SDHC_HC2_SELECT_SAMPLING_CLOCK);

    HostControl2 |= Mode;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
}

VOID
SdhcHs200Leave(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    The controller's side of leaving HS200: clock off, mode bits and vendor
    registers as they were. SdhcSetClock turns the delay lines off and the
    clock on again. Does nothing when HS200 is not active.

--*/

{
    USHORT ClockControl;

    if (!SdhcExtension->Hs200Active) {
        return;
    }

    SdhcExtension->Hs200Active = FALSE;
    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdhcHs200SetHostMode(SdhcExtension, 0);
    SdhcWriteRegisterUlong(SdhcExtension,
                           DWCMSHC_EMMC_CONTROL,
                           SdhcReadRegisterUlong(SdhcExtension,
                                                 DWCMSHC_EMMC_CONTROL) &
                           ~DWCMSHC_ENHANCED_STROBE);

    SdhcWriteRegisterUlong(SdhcExtension,
                           DWCMSHC_HOST_CTRL3,
                           SdhcExtension->Hs200SavedHostCtrl3);

    SdhcWriteRegisterUlong(SdhcExtension,
                           DWCMSHC_EMMC_ATCTRL,
                           SdhcExtension->Hs200SavedAtCtrl);
}

static
BOOLEAN
SdhcHs200LockDll(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    Start the delay lines for the clock the CRU now delivers and set the
    transmit tap. The card clock must be off.

Return value:

    FALSE if the DLL did not lock.

--*/

{
    ULONG CmdOut;
    ULONG Locked;
    ULONG Loop;
    ULONG RxClk;
    ULONG StrbIn;
    ULONG TxClk;
    ULONG Value;

    SdhcWriteRegisterUlong(SdhcExtension,
                           DWCMSHC_EMMC_DLL_CTRL,
                           DWCMSHC_DLL_CTRL_RESET);

    KeStallExecutionProcessor(1);
    SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_CTRL, 0);
    SdhcWriteRegisterUlong(SdhcExtension,
                           DWCMSHC_EMMC_DLL_RXCLK,
                           DWCMSHC_DLL_DLYENA);

    SdhcWriteRegisterUlong(SdhcExtension,
                           DWCMSHC_EMMC_DLL_CTRL,
                           DWCMSHC_DLL_CTRL_START);

    for (Loop = 0; ; Loop++) {
        Value = SdhcReadRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_STATUS0);
        if (((Value & DWCMSHC_DLL_STATUS0_LOCKED) != 0) &&
            ((Value & DWCMSHC_DLL_STATUS0_TIMEOUT) == 0)) {

            break;
        }

        if (Loop >= 500) {
            return FALSE;
        }

        if (Loop < 100) {
            KeStallExecutionProcessor(10);

        } else {
            SdPortWait(1000);
        }
    }

    SdhcWriteRegisterUlong(SdhcExtension,
                           DWCMSHC_EMMC_ATCTRL,
                           DWCMSHC_ATCTRL_TUNING);

    RxClk = DWCMSHC_DLL_DLYENA;
    TxClk = DWCMSHC_DLL_DLYENA |
            DWCMSHC_DLL_TAPNUM_FROM_SW |
            DWCMSHC_DLL_TXCLK_NO_INVERTER;

    StrbIn = DWCMSHC_DLL_DLYENA | DWCMSHC_DLL_TAPNUM_FROM_SW;
    CmdOut = 0;
    Locked = 0;
    if ((SdhcExtension->RkEmmc->Soc == RkSocRk3576) &&
        SdhcExtension->Hs400Card) {

        Locked = DWCMSHC_DLL_TAP_VALUE_SEL | DWCMSHC_DLL_TAP_VALUE(Value);
    }

    if (!SdhcExtension->Hs400Card) {
        TxClk |= DWCMSHC_DLL_TXCLK_TAPNUM;
        StrbIn |= DWCMSHC_DLL_STRBIN_TAPNUM;

    } else if (SdhcExtension->RkEmmc->Soc == RkSocRk3576) {
        TxClk |= DWCMSHC_DLL_TXCLK_TAPNUM_HS400_RK3576;
        StrbIn |= DWCMSHC_DLL_STRBIN_TAPNUM_HS400_RK3576;
        CmdOut = DWCMSHC_DLL_CMDOUT_HS400_RK3576 | Locked;

    } else {
        TxClk |= DWCMSHC_DLL_TXCLK_TAPNUM_HS400;
        StrbIn |= DWCMSHC_DLL_STRBIN_TAPNUM;
        CmdOut = DWCMSHC_DLL_CMDOUT_HS400;
    }

    SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_RXCLK, RxClk | Locked);
    SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_CMDOUT, CmdOut);
    SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_TXCLK, TxClk | Locked);
    SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_EMMC_DLL_STRBIN, StrbIn | Locked);

    return TRUE;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcHs200Start(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG FrequencyKhz
    )

/*++

Routine Description:

    sdport's 200 MHz clock request for a card in HS200 timing. A failure
    here goes back to 52 MHz and is not reported.

--*/

{
    USHORT ClockControl;
    ULONG Loop;
    ULONG Value;

    if (s_Hs200Failed ||
        (SdhcExtension->CruClkSel == NULL) ||
        (SdhcExtension->RkEmmc == NULL)) {

        return SdhcHs200Fallback(SdhcExtension, NULL);
    }

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~(SDHC_CC_CLOCK_ENABLE | SDHC_CC_INTERNAL_CLOCK_ENABLE);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);

    if (!SdhcExtension->Hs200Active) {
        SdhcExtension->Hs200SavedHostCtrl3 =
            SdhcReadRegisterUlong(SdhcExtension, DWCMSHC_HOST_CTRL3);
        SdhcExtension->Hs200SavedAtCtrl =
            SdhcReadRegisterUlong(SdhcExtension, DWCMSHC_EMMC_ATCTRL);
    }

    SdhcExtension->Hs200Error = FALSE;
    SdhcExtension->Hs200Active = TRUE;

    WRITE_REGISTER_ULONG(SdhcExtension->CruClkSel,
                         RkEmmcClockSelect(SdhcExtension->RkEmmc,
                                           FrequencyKhz * 1000));

    //
    // This controller takes HS200 as the SDR104 mode, and has a mode of its
    // own for HS400. With enhanced strobe the card sends a clock along with
    // its responses and its data, and nothing has to be tuned.
    //

    SdhcHs200SetHostMode(SdhcExtension,
                         (SdhcExtension->Hs400Card ?
                              SDHC_HC2_DWC_HS400 : SDHC_HC2_SDR104) |
                         SDHC_HC2_1_8V_SIGNALING);

    if (SdhcExtension->Hs400Card) {
        SdhcWriteRegisterUlong(SdhcExtension,
                               DWCMSHC_EMMC_CONTROL,
                               SdhcReadRegisterUlong(SdhcExtension,
                                                     DWCMSHC_EMMC_CONTROL) |
                               DWCMSHC_CARD_IS_EMMC |
                               DWCMSHC_ENHANCED_STROBE);
    }

    Value = SdhcReadRegisterUlong(SdhcExtension, DWCMSHC_HOST_CTRL3);
    Value &= ~DWCMSHC_HOST_CTRL3_CMD_CONFLICT;
    Value |= DWCMSHC_HOST_CTRL3_NO_CLK_GATE;
    SdhcWriteRegisterUlong(SdhcExtension, DWCMSHC_HOST_CTRL3, Value);

    if (!SdhcHs200LockDll(SdhcExtension)) {
        return SdhcHs200Fallback(SdhcExtension, L"delay line did not lock");
    }

    ClockControl |= SDHC_CC_INTERNAL_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    for (Loop = 0; ; Loop++) {
        ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
        if ((ClockControl & SDHC_CC_CLOCK_STABLE) != 0) {
            break;
        }

        if (Loop >= 100) {
            return SdhcHs200Fallback(SdhcExtension, L"clock not stable");
        }

        SdPortWait(1000);
    }

    ClockControl |= SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(50);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcHs200Tune(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    The SD host specification's tuning procedure with the eMMC's CMD21: set
    Execute Tuning and send the command until the controller clears the bit.
    The controller compares the block itself and only ever raises Buffer Read
    Ready, so errors on the way are expected and not looked at.

Return value:

    STATUS_SUCCESS - the controller found a sampling point.

--*/

{
    USHORT BlockSize;
    USHORT HostControl2;
    ULONG Loop;
    SDHC_EVENT_STATE State;
    NTSTATUS Status;
    ULONG Wait;

    BlockSize = 64;
    if ((SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL) &
         SDHC_HC_DATA_WIDTH_8BIT) != 0) {

        BlockSize = 128;
    }

    SdhcPolledBegin(SdhcExtension, &State);
    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);
    HostControl2 &= ~SDHC_HC2_SELECT_SAMPLING_CLOCK;
    HostControl2 |= SDHC_HC2_EXECUTE_TUNING;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);

    Status = STATUS_IO_TIMEOUT;
    for (Loop = 0; Loop < 128; Loop++) {
        if (!SdhcPolledWaitIdle(SdhcExtension,
                                SDHC_PS_CMD_INHIBIT | SDHC_PS_DAT_INHIBIT)) {

            break;
        }

        SdhcPolledClearStatus(SdhcExtension);
        SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_SIZE, BlockSize);
        SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_COUNT, 1);
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_ARGUMENT, 0);
        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_TRANSFER_MODE,
                                SDHC_TM_TRANSFER_READ);

        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_COMMAND,
                                (21 << 8) |
                                SDHC_CMD_DATA_PRESENT |
                                SDHC_POLLED_R1);

        for (Wait = 0; Wait < 5000; Wait++) {
            if ((SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_STATUS) &
                 SDHC_IS_BUFFER_READ_READY) != 0) {

                break;
            }

            KeStallExecutionProcessor(10);
        }

        if (Wait == 5000) {
            break;
        }

        HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);
        if ((HostControl2 & SDHC_HC2_EXECUTE_TUNING) == 0) {
            Status = ((HostControl2 & SDHC_HC2_SELECT_SAMPLING_CLOCK) != 0) ?
                STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;

            break;
        }
    }

    SdhcPolledEnd(SdhcExtension, &State);
    return Status;
}

static
BOOLEAN
SdhcFastByDefault(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    Nobody asked for HS200: the driver went there on its own, on the way to
    HS400. Without HS400 the card then runs at 52 MHz, not in HS200.

--*/

{
    return (BOOLEAN)(SdhcExtension->RkEmmc->FastDefault && !s_Hs200Parameter);
}

static
VOID
SdhcHs400Log(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ NTSTATUS Status,
    _In_z_ PCWSTR Text
    )
{
    PSDPORT_SLOT_EXTENSION Slot;

    Slot = CONTAINING_RECORD(SdhcExtension,
                             SDPORT_SLOT_EXTENSION,
                             PrivateExtension);

    RkSocLogRefusal((Slot->Miniport != NULL) ?
                        Slot->Miniport->ConfigurationInfo.DeviceObject : NULL,
                    Status,
                    Text);
}

// The extended CSD as read in HS200, and as read in HS400 to check it
static ULONG s_ExtCsd[SDHC_EXT_CSD_BYTES / sizeof(ULONG)];
static ULONG s_ExtCsdCheck[SDHC_EXT_CSD_BYTES / sizeof(ULONG)];

// The bytes the card never changes: its properties
#define SDHC_EXT_CSD_FIXED_FIRST    192
#define SDHC_EXT_CSD_FIXED_BYTES    64

static
NTSTATUS
SdhcHs400Check(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    Whether HS400 works: the card answers at 200 MHz, says it is in HS400,
    and sends the same properties as in HS200, several times over.

--*/

{
    ULONG CardStatus;
    ULONG Loop;
    SDHC_EVENT_STATE State;
    NTSTATUS Status;

    SdhcPolledBegin(SdhcExtension, &State);
    Status = SdhcPolledWaitTransfer(SdhcExtension, &CardStatus);
    for (Loop = 0; NT_SUCCESS(Status) && (Loop < 8); Loop++) {
        Status = SdhcPolledReadExtCsd(SdhcExtension, s_ExtCsdCheck);
        if (NT_SUCCESS(Status) &&
            (((((PUCHAR)s_ExtCsdCheck)[SDHC_EXT_CSD_HS_TIMING] & 0xF) != 3) ||
             (RtlCompareMemory((PUCHAR)s_ExtCsdCheck + SDHC_EXT_CSD_FIXED_FIRST,
                               (PUCHAR)s_ExtCsd + SDHC_EXT_CSD_FIXED_FIRST,
                               SDHC_EXT_CSD_FIXED_BYTES) !=
              SDHC_EXT_CSD_FIXED_BYTES))) {

            Status = STATUS_DATA_ERROR;
        }
    }

    SdhcPolledEnd(SdhcExtension, &State);
    SdhcTrace(L"check", Status, Loop,
              ((PUCHAR)s_ExtCsdCheck)[SDHC_EXT_CSD_HS_TIMING]);

    return Status;
}

static
NTSTATUS
SdhcHs400Back(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ NTSTATUS Status
    )

/*++

Routine Description:

    Back to HS200, and tuned again; no HS400 until the next start.

--*/

{
    SDHC_EVENT_STATE State;
    WCHAR Text[96];

    s_Hs200Retuning = TRUE;
    s_Hs400Failed = TRUE;
    (VOID)RtlStringCchPrintfW(Text, ARRAYSIZE(Text),
        L"dwcsdhc: HS400 did not work (0x%08X), back to HS200", Status);

    SdhcHs400Log(SdhcExtension, Status, Text);
    Status = SdhcHs200StopCard(SdhcExtension);
    if (NT_SUCCESS(Status)) {
        SdhcPolledBegin(SdhcExtension, &State);
        Status = SdhcPolledSwitch(SdhcExtension, SDHC_SWITCH_HIGH_SPEED);
        if (NT_SUCCESS(Status)) {
            Status = SdhcPolledSwitch(SdhcExtension, SDHC_SWITCH_8BIT);
        }

        if (NT_SUCCESS(Status)) {
            SdhcExtension->Hs400Card = FALSE;
            Status = SdhcPolledSwitch(SdhcExtension, SDHC_SWITCH_HS200);
        }

        SdhcPolledEnd(SdhcExtension, &State);
    }

    if (NT_SUCCESS(Status)) {
        Status = SdhcHs200Start(SdhcExtension, 200000);
        if (s_Hs200Failed) {
            s_Hs200Retuning = FALSE;
            return Status;
        }
    }

    if (NT_SUCCESS(Status)) {
        Status = SdhcHs200Tune(SdhcExtension);
    }

    s_Hs200Retuning = FALSE;
    SdhcExtension->Hs200Error = FALSE;
    if (!NT_SUCCESS(Status)) {
        return SdhcHs200Fallback(SdhcExtension, L"HS400 and HS200 failed");
    }

    if (SdhcFastByDefault(SdhcExtension)) {
        return SdhcHs200Fallback(SdhcExtension, L"no HS400");
    }

    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcHs400Enter(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    From a tuned HS200 on to HS400 with enhanced strobe, which sdport does
    not know. Mainline runs these boards' eMMC in this mode. In HS200 the
    controller samples at a point found once; on the TaishanPi 3M responses
    and data blocks are then lost now and again while Windows starts. With
    enhanced strobe the card clocks them itself.

    The order is mainline's mmc_select_hs400es(): high speed timing, 8 bit
    DDR with strobe, HS400 timing, all at 400 kHz here.

Return value:

    STATUS_SUCCESS - The card can be used: in HS400, in HS200 when it has no
    enhanced strobe or HS400 did not work, or at 52 MHz after the way back.

--*/

{
    SDHC_EVENT_STATE State;
    NTSTATUS Status;

    if (s_NoHs400 || s_Hs400Failed || SdhcExtension->CrashdumpMode ||
        ((SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL) &
          SDHC_HC_DATA_WIDTH_8BIT) == 0)) {

        return STATUS_SUCCESS;
    }

    SdhcPolledBegin(SdhcExtension, &State);
    Status = SdhcPolledReadExtCsd(SdhcExtension, s_ExtCsd);
    SdhcPolledEnd(SdhcExtension, &State);
    SdhcTrace(L"extcsd", Status, s_ExtCsd[46], s_ExtCsd[49]);
    if (!NT_SUCCESS(Status)) {
        (VOID)SdhcResetHost(SdhcExtension, SdResetTypeCmd);
        (VOID)SdhcResetHost(SdhcExtension, SdResetTypeDat);
        return STATUS_SUCCESS;
    }

    if (((((PUCHAR)s_ExtCsd)[SDHC_EXT_CSD_STROBE] & 0x01) == 0) ||
        ((((PUCHAR)s_ExtCsd)[SDHC_EXT_CSD_CARD_TYPE] & 0x40) == 0)) {

        return STATUS_SUCCESS;
    }

    s_Hs200Retuning = TRUE;
    Status = SdhcHs200StopCard(SdhcExtension);
    if (NT_SUCCESS(Status)) {
        SdhcPolledBegin(SdhcExtension, &State);
        Status = SdhcPolledSwitch(SdhcExtension, SDHC_SWITCH_HIGH_SPEED);
        if (NT_SUCCESS(Status)) {
            SdhcExtension->Hs400Card = TRUE;
            Status = SdhcPolledSwitch(SdhcExtension, SDHC_SWITCH_8BIT_DDR_STROBE);
        }

        if (NT_SUCCESS(Status)) {
            Status = SdhcPolledSwitch(SdhcExtension, SDHC_SWITCH_HS400);
        }

        SdhcPolledEnd(SdhcExtension, &State);
    }

    if (NT_SUCCESS(Status)) {
        Status = SdhcHs200Start(SdhcExtension, 200000);
        if (s_Hs200Failed) {
            s_Hs200Retuning = FALSE;
            return Status;
        }
    }

    if (NT_SUCCESS(Status)) {
        Status = SdhcHs400Check(SdhcExtension);
    }

    if (NT_SUCCESS(Status)) {
        s_Hs200Retuning = FALSE;
        SdhcExtension->Hs200Error = FALSE;

        //
        // Nothing in the event log: its entries are errors to the reader.
        //

        return STATUS_SUCCESS;
    }

    return SdhcHs400Back(SdhcExtension, Status);
}

_IRQL_requires_max_(PASSIVE_LEVEL)
BOOLEAN
SdhcHs200Retune(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    After a bus error in HS200: stop whatever the card is doing at 400 kHz,
    where the sampling point does not matter, and set 200 MHz up and tune
    again, as sdport does when the card is powered up. The card stays in
    HS200 timing all the time.

Return value:

    TRUE - The card runs in HS200 again, or the way back to 52 MHz has been
    taken already.

    FALSE - It does not, or it was tried too often in this boot. The caller
    goes back to 52 MHz.

--*/

{
    PSDPORT_SLOT_EXTENSION Slot;
    NTSTATUS Status;
    WCHAR Text[96];
    ULONG Try;

    if (s_Hs200Failed || (s_Hs200Retunes >= HS200_MAX_RETUNES)) {
        return FALSE;
    }

    s_Hs200Retunes += 1;
    if (SdhcExtension->Hs400Card) {
        s_Hs400Errors += 1;
        if (s_Hs400Again || (s_Hs400Errors > HS400_MAX_ERRORS)) {
            return NT_SUCCESS(SdhcHs400Back(SdhcExtension, STATUS_IO_DEVICE_ERROR));
        }
    }

    s_Hs200Retuning = TRUE;
    Status = STATUS_IO_DEVICE_ERROR;
    for (Try = 0; Try < HS200_RETUNE_TRIES; Try++) {
        Status = SdhcHs200StopCard(SdhcExtension);
        if (NT_SUCCESS(Status)) {
            Status = SdhcHs200Start(SdhcExtension, 200000);

            //
            // SdhcHs200Start went back to 52 MHz by itself: that is final.
            //

            if (s_Hs200Failed) {
                break;
            }
        }

        if (NT_SUCCESS(Status)) {
            Status = SdhcExtension->Hs400Card ?
                SdhcHs400Check(SdhcExtension) : SdhcHs200Tune(SdhcExtension);
        }

        if (NT_SUCCESS(Status)) {
            break;
        }
    }

    if (s_Hs200Failed) {
        SdhcExtension->Hs200Error = FALSE;
        s_Hs200Retuning = FALSE;
        return TRUE;
    }

    SdhcExtension->Hs200Error = FALSE;
    s_Hs200Retuning = FALSE;
    if (!NT_SUCCESS(Status)) {
        return FALSE;
    }

    //
    // One line for the 1st, 2nd, 4th, 8th and so on: the disk class driver
    // writes its own for every request it sends again.
    //

    if ((s_Hs200Retunes & (s_Hs200Retunes - 1)) != 0) {
        return TRUE;
    }

    Slot = CONTAINING_RECORD(SdhcExtension,
                             SDPORT_SLOT_EXTENSION,
                             PrivateExtension);

    (VOID)RtlStringCchPrintfW(Text, ARRAYSIZE(Text),
        L"dwcsdhc: %ws set up again after a bus error, %u of %u",
        SdhcExtension->Hs400Card ? L"HS400" : L"HS200",
        s_Hs200Retunes, HS200_MAX_RETUNES);

    RkSocLogRefusal((Slot->Miniport != NULL) ?
                        Slot->Miniport->ConfigurationInfo.DeviceObject : NULL,
                    STATUS_SUCCESS,
                    Text);

    return TRUE;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcHs200Fallback(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_opt_z_ PCWSTR Reason
    )

/*++

Routine Description:

    Give HS200 up for this boot: stop whatever the card is doing, switch it
    back to high speed timing (CMD6) at 400 kHz, where the sampling point
    does not matter, and go on at 52 MHz.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Reason - For the event log; NULL when it has been written before.

Return value:

    STATUS_SUCCESS - The card runs in high speed mode at 52 MHz.

    Otherwise the card did not answer or refused the switch. The clock is
    SDHC_FALLBACK_FAILED_KHZ then: a card still in HS200 timing must not be
    read untuned at speed, but at 400 kHz the system disk is so slow that the
    start looks frozen and nothing gets as far as reporting the error.

    Bounded by SDHC_FALLBACK_100NS plus one round.

--*/

{
    ULONGLONG Deadline;
    PSDPORT_SLOT_EXTENSION Slot;
    SDHC_EVENT_STATE State;
    NTSTATUS Status;
    WCHAR Text[96];
    ULONG Try;

    s_Hs200Failed = TRUE;
    SdhcExtension->Hs200Requested = FALSE;
    SdhcExtension->Hs200Error = FALSE;
    Status = SdhcHs200StopCard(SdhcExtension);
    if (NT_SUCCESS(Status)) {
        SdhcPolledBegin(SdhcExtension, &State);
        Deadline = KeQueryInterruptTime() + SDHC_FALLBACK_100NS;
        for (Try = 0; Try < 3; Try++) {
            if ((Try != 0) && (KeQueryInterruptTime() >= Deadline)) {
                Status = STATUS_IO_TIMEOUT;
                break;
            }

            //
            // High speed timing first, and after HS400 the plain 8 bit bus.
            //

            Status = SdhcPolledSwitch(SdhcExtension, SDHC_SWITCH_HIGH_SPEED);
            if (NT_SUCCESS(Status) && SdhcExtension->Hs400Card) {
                Status = SdhcPolledSwitch(SdhcExtension, SDHC_SWITCH_8BIT);
            }

            if (NT_SUCCESS(Status)) {
                SdhcExtension->Hs400Card = FALSE;
                break;
            }

            (VOID)SdhcResetHost(SdhcExtension, SdResetTypeCmd);
            (VOID)SdhcResetHost(SdhcExtension, SdResetTypeDat);
        }

        SdhcPolledEnd(SdhcExtension, &State);
    }

    if (NT_SUCCESS(Status)) {
        (VOID)SdhcSetHighSpeed(SdhcExtension, TRUE);
        Status = SdhcSetClock(SdhcExtension, 52000);

    } else {

        //
        // The error is still returned; only the clock is not left at
        // 400 kHz.
        //

        (VOID)SdhcSetClock(SdhcExtension, SDHC_FALLBACK_FAILED_KHZ);
    }

    SdhcTrace(L"FALLBACK 52 MHz", Status, SdhcExtension->Hs400Card,
              SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE));

    if (Reason != NULL) {
        Slot = CONTAINING_RECORD(SdhcExtension,
                                 SDPORT_SLOT_EXTENSION,
                                 PrivateExtension);

        (VOID)RtlStringCchPrintfW(Text, ARRAYSIZE(Text),
            L"dwcsdhc: HS200 off, %ws; back to 52 MHz: 0x%08X",
            Reason, Status);

        RkSocLogRefusal((Slot->Miniport != NULL) ?
                            Slot->Miniport->ConfigurationInfo.DeviceObject : NULL,
                        Status,
                        Text);
    }

    return Status;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetClock(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG Frequency
    )

/*++

Routine Description:

    Set the clock to a given frequency.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Frequency - The target frequency.

Return value:

    STATUS_SUCCESS - The clock was successfuly set.

    STATUS_IO_TIMEOUT - The clock did not stabilize in time.

--*/

{

    //ULONG ActualFrequency;
    USHORT ClockControl;
    ULONG Delay;
    USHORT Mask;
    UCHAR Retries;
    NTSTATUS Status;

    SdhcTrace(L"clock", Frequency, SdhcExtension->Hs200Requested,
              s_Hs200Failed);

    if (SdhcExtension->CrashdumpMode && (Frequency > SDHC_CRASHDUMP_MAX_KHZ)) {
        Frequency = SDHC_CRASHDUMP_MAX_KHZ;
    }

    if (SdhcExtension->Hs200Requested && (Frequency >= SDHC_HS200_MIN_KHZ)) {
        return SdhcHs200Start(SdhcExtension, Frequency);
    }

    if (Frequency != 0) {
        SdhcHs200Leave(SdhcExtension);
    }

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~(SDHC_CC_CLOCK_ENABLE | SDHC_CC_INTERNAL_CLOCK_ENABLE);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);

    //
    // RKCP0D40:
    // The clock divider is broken on this implementation of the controller.
    // 

    // ClockControl = SdhcCalcClockFrequency(SdhcExtension,
    //                                       Frequency,
    //                                       &ActualFrequency);

    Status = DwcSdhcRkSetClock(SdhcExtension, Frequency);

    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    ClockControl |= SDHC_CC_INTERNAL_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);

    //
    // Now the frequency is set, delay a few times to wait for it to become
    // stable.
    //

    Retries = 100;
    Mask = SDHC_CC_CLOCK_STABLE;
    do {
        Retries -= 1;
        if (Retries == 0) {
            return STATUS_IO_TIMEOUT;
        }

        ClockControl = 
            SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
        
        if ((ClockControl & Mask) == 0) {
            SdPortWait(1000);
        }

    } while ((ClockControl & Mask) == 0);

    //
    // Clock is now stable, now enable it.
    //

    ClockControl |= SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);

    //
    // Some hardware need more time here to stabilize, but minimize latency
    // for fixed eMMC devices during runtime Dx transitions.
    //

    Delay = (SdhcExtension->Removable) ? (10 * 1000) : 50;
    SdPortWait(Delay);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetVoltage(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ SDPORT_BUS_VOLTAGE Voltage
    )

/*++

Routine Description:

    Set the slot's voltage profile.

Arguments:

    SdhcExtension - Host controller specific driver context.

    VoltageProfile - Indicates which power voltage to use. If 0, turn off the
                     power

Return value:

    STATUS_SUCCESS - The bus voltage was successfully switched.

    STATUS_INVALID_PARAMETER - The voltage profile provided was invalid.

    STATUS_IO_TIMEOUT - The bus voltage did not stabilize in time.

--*/

{

    ULONG Delay;
    UCHAR Mask;
    UCHAR PowerControl;
    UCHAR PowerControlCheck;
    UCHAR Retries;

    //
    // Wait 10ms if the slot is removable; otherwise, only wait 50us.
    //

    Delay = (SdhcExtension->Removable) ? (10*  1000) : 50;
    SdPortWait(Delay);

    //
    // Use the highest voltage capable.
    //

    switch (Voltage) {
    case SdBusVoltage33:
        PowerControl = SDHC_PC_3_3V;
        break;

    case SdBusVoltage30:
        PowerControl = SDHC_PC_3_0V;
        break;

    case SdBusVoltage18:
        PowerControl = SDHC_PC_1_8V;
        break;

    case SdBusVoltageOff:
        PowerControl = 0;
        break;

    default:

        NT_ASSERTMSG("SDHC - Voltage profile invalid.", FALSE);

        return STATUS_INVALID_PARAMETER;
    }

    Retries = 100;
    Mask = SDHC_PC_VOLTAGE_MASK;
    do {
        Retries -= 1;
        if (Retries == 0) {
            return STATUS_IO_TIMEOUT;
        }

        SdhcWriteRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL, PowerControl);
        PowerControlCheck = 
            SdhcReadRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL);
        
        if ((PowerControlCheck & Mask) != PowerControl) {
            SdPortWait(1000);
        }

    } while ((PowerControlCheck & Mask) != PowerControl);

    PowerControl |= SDHC_PC_BUS_POWER;
    SdhcWriteRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL, PowerControl);
    SdPortWait(Delay);

    Retries = 100;
    Mask = SDHC_PC_VOLTAGE_MASK | SDHC_PC_BUS_POWER;
    do {
        Retries -= 1;
        if (Retries == 0) {
            return STATUS_IO_TIMEOUT;
        }

        SdhcWriteRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL, PowerControl);
        PowerControlCheck = 
            SdhcReadRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL);
        
        if ((PowerControlCheck & Mask) != PowerControl) {
            SdPortWait(1000);
        }

    } while ((PowerControlCheck & Mask) != PowerControl);

    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetBusWidth(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ SDPORT_BUS_WIDTH Width
    )

/*++

Routine Description:

    Set bus width for host controller.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Width - The data bus width of the slot.

Return value:

    STATUS_SUCCESS - The bus width was properly changed.

--*/

{

    UCHAR HostControl;

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    HostControl &= ~(SDHC_HC_DATA_WIDTH_4BIT | SDHC_HC_DATA_WIDTH_8BIT);
    switch (Width) {
    case 1:
        break;

    case 4:
        HostControl |= SDHC_HC_DATA_WIDTH_4BIT;
        break;
    case 8:
        HostControl |= SDHC_HC_DATA_WIDTH_8BIT;
        break;

    default:

        NT_ASSERTMSG("SDHC - Provided bus width is invalid", FALSE);

        break;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);
    return STATUS_SUCCESS;
}

NTSTATUS
SdhcSetSpeed(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ SDPORT_BUS_SPEED Speed
    )

/*++

Routine Description:

    Based on the capabilities of card and host, turns on the maximum performing
    speed mode for the host. Caller is expected to know the capabilities of the
    card before setting the speed mode.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Speed - Bus speed to set.

Return value:

    STATUS_SUCCESS - The selected speed mode was successfully set.

    STATUS_INVALID_PARAMETER - The speed mode selected is not valid.

--*/

{

    NTSTATUS Status;
    USHORT UhsMode;

    //
    // The card is still at 400 kHz here: the mode bits and the delay lines
    // follow with the 200 MHz clock (SdhcHs200Start).
    //

    SdhcExtension->Hs200Requested =
        (BOOLEAN)(SdhcExtension->Hs200Allowed && (Speed == SdBusSpeedHS200));

    if (SdhcExtension->Hs200Requested ||
        (SdhcExtension->CrashdumpMode &&
         ((Speed == SdBusSpeedHS200) || (Speed == SdBusSpeedHS400)))) {

        return SdhcSetHighSpeed(SdhcExtension, TRUE);
    }

    switch (Speed) {
    case SdBusSpeedNormal:
        Status = SdhcSetHighSpeed(SdhcExtension, FALSE);
        break;

    case SdBusSpeedHigh:
        Status = SdhcSetHighSpeed(SdhcExtension, TRUE);
        break;

    case SdBusSpeedSDR12:
    case SdBusSpeedSDR25:
    case SdBusSpeedSDR50:
    case SdBusSpeedDDR50:
    case SdBusSpeedSDR104:
    case SdBusSpeedHS200:
    case SdBusSpeedHS400:
        UhsMode = SdhcGetHwUhsMode(Speed);
        Status = SdhcSetUhsMode(SdhcExtension, UhsMode);
        break;

    default:

        NT_ASSERTMSG("SDHC - Invalid speed mode selected.", FALSE);

        Status = STATUS_INVALID_PARAMETER;
        break;
    }

    return Status;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetHighSpeed(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Based on the capabilities of card and host, enables or disables high speed.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - TRUE to enable high speed, FALSE to disable.

Return value:

    STATUS_SUCCESS - High speed was successfully enabled.

--*/

{

    UCHAR HostControl;

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    HostControl &= ~SDHC_HC_ENABLE_HIGH_SPEED;
    if (Enable) {
        HostControl |= SDHC_HC_ENABLE_HIGH_SPEED;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetUhsMode(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ USHORT Mode
    )

/*++

Routine Description:

    Based on the capabilities of card and host, turns on the maximum performing
    speed mode for the host. Caller is expected to know the capabilities of the
    card before setting the speed mode.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Mode - UHS mode to set.

Return value:

    STATUS_SUCCESS - Mode requested is set on the controller.

    STATUS_INVALID_PARAMETER - The mode selected is not a UHS mode.

--*/

{
    
    USHORT ClockControl;
    USHORT HostControl2;

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    //
    // If we're already in the requested mode, return.
    //

    if ((HostControl2 & SDHC_HC2_UHS_MODES) == Mode) {
        return STATUS_SUCCESS;
    }

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10 * 1000);

    //
    // Set the UHS mode.
    //

    HostControl2 &= ~SDHC_HC2_UHS_MODES;
    HostControl2 |= Mode;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl |= SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10 * 1000);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetSignaling(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Set signaling voltage (1.8V or 3.3V).

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - TRUE for 1.8V signaling, FALSE for default 3.3V.

Return value:

    STATUS_SUCCESS - Signaling voltage switch successful.

    STATUS_UNSUCCESSFUL - Signaling voltage switch unsuccessful.

--*/

{

    USHORT ClockControl;
    ULONG DatLines;
    USHORT HostControl2;
    USHORT Mask;

    //
    // Disable the bus clock.
    //

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10000);

    //
    // DAT[3:0] must be all zeroes.
    //

    DatLines = 0;
    DatLines = 
        SDHC_PS_DAT_3_0 &
        SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE);

    if (DatLines != 0) {
        return STATUS_UNSUCCESSFUL;
    }

    //
    // Set the signaling voltage.
    //

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);
    Mask = SDHC_HC2_1_8V_SIGNALING;
    if (Enable) {
        HostControl2 |= Mask;

    } else {
        HostControl2 &= ~Mask;
    }

    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
    SdPortWait(5000);
    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    //
    // Make sure the signaling voltage latched.
    //

    if (Enable) {
        if ((HostControl2 & Mask) == 0) {
            return STATUS_UNSUCCESSFUL;
        }
        
    } else {
        if ((HostControl2 & Mask) != 0) {
            return STATUS_UNSUCCESSFUL;
        }
    }

    //
    // Reenable the bus clock.
    //

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl |= SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10000);

    //
    // DAT[3:0] must be all ones.
    //

    DatLines = 0;
    DatLines =
        SDHC_PS_DAT_3_0 &
        SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE);

    if (DatLines != SDHC_PS_DAT_3_0) {
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcExecuteTuning(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    Tune the bus sampling point due to variations in voltage,
    temperature, and time.

    Caller guarantees that the bus is in a UHS mode that
    requires tuning.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    STATUS_SUCCESS - Tuning successful.

--*/

{

    USHORT HostControl2;
    //UCHAR Retries;
    SDPORT_REQUEST TuningRequest;

    //
    // The dump copy runs at 52 MHz (SdhcSetClock): nothing to tune.
    //

    if (SdhcExtension->CrashdumpMode) {
        return STATUS_SUCCESS;
    }

    //
    // Allowed but not active means SdhcSetClock already went back to 52 MHz,
    // which needs no tuning.
    //

    SdhcTrace(L"tune", SdhcExtension->Hs200Allowed, SdhcExtension->Hs200Active, 0);
    if (SdhcExtension->Hs200Allowed) {
        if (!SdhcExtension->Hs200Active) {
            return STATUS_SUCCESS;
        }

        if (NT_SUCCESS(SdhcHs200Tune(SdhcExtension))) {
            NTSTATUS Status = SdhcHs400Enter(SdhcExtension);

            SdhcTrace(L"enter done", Status, SdhcExtension->Hs400Card, s_Hs400Failed);

            if (NT_SUCCESS(Status) && SdhcExtension->Hs200Active &&
                !SdhcExtension->Hs400Card && SdhcFastByDefault(SdhcExtension)) {

                return SdhcHs200Fallback(SdhcExtension, L"no HS400");
            }

            return Status;
        }

        return SdhcHs200Fallback(SdhcExtension, L"tuning failed");
    }

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    NT_ASSERT((HostControl2 & SDHC_HC2_EXECUTE_TUNING) == 0);

    //
    // Disable controller events
    //
    // Technically, all controller events should be disabled at tuning execute
    // time, but some controllers do not follow this requirement.
    //

    if ((HostControl2 & SDHC_HC2_EXECUTE_TUNING) == 0) {
        HostControl2 |= SDHC_HC2_EXECUTE_TUNING;
        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_HOST_CONTROL2,
                                HostControl2);
    }

    RtlZeroMemory(&TuningRequest, sizeof(TuningRequest));
    TuningRequest.Command.TransferType = SdTransferTypeSingleBlock;
    TuningRequest.Command.TransferDirection = SdTransferDirectionRead;
    TuningRequest.Command.Class = SdCommandClassStandard;
    TuningRequest.Command.ResponseType = SdResponseTypeR1;
    if (SdhcExtension->SpeedMode == SdhcSpeedModeSDR104) {
        TuningRequest.Command.Index = 19;
        TuningRequest.Command.BlockSize = 64;

    } else {
        TuningRequest.Command.Index = 21;
        TuningRequest.Command.BlockSize = 128;
    }

    //
    // TODO: Implement rest of tuning logic as described in
    // SD Host Controller Specification. This is needed for
    // SDR104, HS200, and HS400 modes, and sometimes for SDR50.
    //

    //
    // Execute the data transfer.
    //

    //Status = SdhcBuildTransfer()

    return STATUS_SUCCESS;
}

VOID
SdhcSetLed(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Turn the controller activity LED on/off.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - Indicate whether to enable or disable the LED.

Return value:

    None.

--*/

{

    UCHAR HostControl;

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    if (Enable) {
        HostControl |= SDHC_HC_LED_POWER;

    } else {
        HostControl &= ~SDHC_HC_LED_POWER;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);
}

NTSTATUS
SdhcSetPresetValue(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Enable or disable setting of preset values. Caller must
    ensure that the controller supports preset value.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - Indicate whether to enable or disable preset values.

Return value:

    None.

--*/

{

    USHORT HostControl2;

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    NT_ASSERT((HostControl2 & SDHC_HC2_ENABLE_PRESET_VALUE) != 0);

    HostControl2 &= ~SDHC_HC2_ENABLE_PRESET_VALUE;
    if (Enable) {
        HostControl2 |= SDHC_HC2_ENABLE_PRESET_VALUE;
    }

    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
    return STATUS_SUCCESS;
}

NTSTATUS
SdhcEnableBlockGapInterrupt(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Enables block gap interrupts for SDIO cards in 4-bit mode.
    Caller has responsibility to make sure this is only called for
    appropriate devices.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - Enable or disable block gap interrupts.

Return value:

    None.

--*/

{

    UCHAR Control;

    Control = SdhcReadRegisterUchar(SdhcExtension, SDHC_BLOCKGAP_CONTROL);
    if (Enable) {
        Control |= SDHC_BGC_INTERRUPT_ENABLE;

    } else {
        Control &= ~SDHC_BGC_INTERRUPT_ENABLE;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_BLOCKGAP_CONTROL, Control);
    return STATUS_SUCCESS;
}

VOID
SdhcSetBlockGapControl(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Continue,
    _In_ BOOLEAN RequestStop
    )

/*++

Routine Description:

    Enable block gap interrupt requests.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Continue - Continue after the next block gap.

    RequestStop - Request the block gap interrupt request.

Return value:

    None.

--*/

{

    UCHAR BlockGapControl;

    BlockGapControl = SdhcReadRegisterUchar(SdhcExtension,
                                            SDHC_BLOCKGAP_CONTROL);

    BlockGapControl &= ~SDHC_BGC_CONTINUE;
    BlockGapControl &= ~SDHC_BGC_STOP_NEXT_GAP;  
    if (Continue) {
        BlockGapControl |= SDHC_BGC_CONTINUE;
    }

    if (RequestStop) {
        BlockGapControl |= SDHC_BGC_STOP_NEXT_GAP;
    }
}

VOID
SdhcEnableInterrupt(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG NormalInterruptMask
    )

/*++

Routine Description:

    Set the host event mask to the new value specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    NormalInterruptMask - The new normal events to set.

Return value:

    None.

--*/

{

    USHORT InterruptEnable;

    InterruptEnable =
        SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE);

    InterruptEnable |= NormalInterruptMask;

    //
    // Enable the interrupt signals from controller to OS.
    //

    if (!SdhcExtension->CrashdumpMode) {
        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_INTERRUPT_SIGNAL_ENABLE,
                                InterruptEnable);

        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_ERROR_SIGNAL_ENABLE,
                                0xFFFF);
    }

    //
    // Enable the interrupt signals on the controller.
    //

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_STATUS_ENABLE,
                            InterruptEnable);

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_ERROR_STATUS_ENABLE,
                            0xFFFF);
}

VOID
SdhcDisableInterrupt(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG NormalInterruptMask
    )

/*++

Routine Description:

    Set the host event mask to the new value specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    NormalInterruptMask - Normal Interrupts to disable.

Return value:

    None.

--*/

{

    USHORT InterruptDisable;

    InterruptDisable =
        SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE);

    InterruptDisable &= ~NormalInterruptMask;

    //
    // Disable the interrupt signals on the controller.
    //
    
    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_STATUS_ENABLE,
                            InterruptDisable);

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_ERROR_STATUS_ENABLE,
                            0);

    //
    // Disable the interrupt signals from controller to OS.
    //

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_SIGNAL_ENABLE,
                            InterruptDisable);

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_ERROR_SIGNAL_ENABLE,
                            0);
}

__forceinline
USHORT
SdhcGetInterruptStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    Get current pending events from the interrupt status. This function does
    not acknowledge the interrupt. The caller should acknowledge or disable
    the corresponding events.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The event mask.

--*/

{

    USHORT InterruptStatus;

    InterruptStatus = 
        SdhcReadRegisterUshort(SdhcExtension, SDHC_INTERRUPT_STATUS);

    //
    // 0xFFFF means HC is no longer accessible. This interrupt does not belong
    // to us.
    //

    if (InterruptStatus == 0xFFFF) {
        return 0;
    }

    return InterruptStatus;
}

__forceinline
USHORT
SdhcGetErrorStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    This routine returns the current error status, if any.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The error interrupt status.

--*/

{

    return SdhcReadRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS);
}

__forceinline
USHORT
SdhcGetAutoCmd12ErrorStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    This routine returns the current Auto CMD12 error status, if any.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The Auto CMD12 error status.

--*/

{

    return SdhcReadRegisterUshort(SdhcExtension, SDHC_AUTO_CMD12_ERROR_STATUS);
}

USHORT
SdhcGetAdmaErrorStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    This routine returns the current ADMA error status, if any.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The ADMA error status.

--*/

{

    return SdhcReadRegisterUshort(SdhcExtension, SDHC_ADMA_ERROR_STATUS);
}

VOID
SdhcAcknowledgeInterrupts(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ USHORT Interrupts
    )

/*++

Routine Description:

    Acknowlege the interrupts specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Interrupts - event mask to acknowledge (single event only)

Return value:

    None.

--*/

{

    if ((Interrupts & SDHC_IS_ERROR_INTERRUPT) != 0) {

        //
        // The Auto CMD12 error interrupt status bit of some Ricoh controllers
        // can't get cleared by writing to the error status register alone.
        // Write all-ones and all-zeroes to the Auto CMD12 error status register
        // first to work around this issue. This write should have no effect on
        // other types of controllers since the register should be read-only
        // according to the spec.
        //

        SdhcWriteRegisterUshort(SdhcExtension, 
                                SDHC_AUTO_CMD12_ERROR_STATUS,
                                0xFFFF);

        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_AUTO_CMD12_ERROR_STATUS,
                                0x0);

        //
        // Clear the error interrupt by writing all-ones.
        //

        SdhcWriteRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS, 0xFFFF);
        Interrupts &= ~SDHC_IS_ERROR_INTERRUPT;
    }

    //
    // Clear other interrupts in the interrupt status register.
    //

    SdhcWriteRegisterUshort(SdhcExtension, SDHC_INTERRUPT_STATUS, Interrupts);
}

BOOLEAN
SdhcIsCardInserted(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    To detect whether there is a card in the socket.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    BOOLEAN value to indicate whether there is a card in the socket.

--*/

{

    ULONG PresentState;

    PresentState = SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE);
    return (BOOLEAN) ((PresentState & SDHC_PS_CARD_INSERTED) != 0);
}

BOOLEAN
SdhcIsWriteProtected(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    To detect whether the card is write protected.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    BOOLEAN value to indicate whether the card is write protected.

--*/

{
    UNREFERENCED_PARAMETER(SdhcExtension);

    //
    // RKCP0D40:
    // SDHC_PS_WRITE_PROTECT in SDHC_PRESENT_STATE seems to be always 0 (read-only).
    //
    return FALSE;
}

static
BOOLEAN
SdhcIsBusTest(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ const SDPORT_COMMAND *Command
    )

/*++

Routine Description:

    sdport finds the width of the bus out with the eMMC's bus test: a pattern
    to the card (CMD19), which sends it back inverted (CMD14). The card gives
    no CRC status for the pattern, so CMD19 always ends in a data timeout.
    Now and then that timeout did not come. sdport then waited ten seconds,
    CMD14 got no data either, and the start ended with
    INACCESSIBLE_BOOT_DEVICE (TaishanPi 3M, one start in about 25).

    Every board has all eight lines wired. The test is therefore not sent:
    CMD13 takes the place of both commands, and SdhcStartPioTransfer gives
    the answer of a card on the width that was asked for.

--*/

{
    return !SdhcExtension->CrashdumpMode &&
           ((Command->Index == 19) || (Command->Index == 14)) &&
           (Command->Class == SdCommandClassStandard) &&
           (Command->TransferMethod == SdTransferMethodPio) &&
           (Command->BlockCount == 1) &&
           ((Command->BlockSize == 8) || (Command->BlockSize == 4)) &&
           (SdhcExtension->Rca != 0);
}

NTSTATUS
SdhcSendCommand(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    This routine takes the SD command package and writes it to the appropriate
    registers on the host controller. It also computes the proper flag
    settings.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - Supplies the descriptor for this SD command

Return value:

    STATUS_SUCCESS - Command successfully sent.

    STATUS_INVALID_PARAMETER - Invalid command response type specified.

--*/

{

    PSDPORT_COMMAND Command;
    ULONG Argument;
    USHORT CommandType;
    USHORT CommandReg;
    BOOLEAN BusTest;
    UCHAR Index;
    NTSTATUS Status;
    USHORT TransferMode;

    //
    // Initialize transfer parameters if this command is a data command.
    //

    Command = &Request->Command;

    //
    // SdhcHs200Fallback talks to the card itself and needs its address.
    //

    if ((Command->Index == 7) && ((Command->Argument >> 16) != 0)) {
        SdhcExtension->Rca = (USHORT)(Command->Argument >> 16);
    }

    BusTest = SdhcIsBusTest(SdhcExtension, Command);
    if (!BusTest &&
        (Command->TransferType != SdTransferTypeNone) &&
        (Command->TransferType != SdTransferTypeUndefined)) {

        Status = SdhcBuildTransfer(SdhcExtension, Request);
        if (!NT_SUCCESS(Status)) {
            return Status;
        }
    }

    //
    // Set the response parameters based off the given response type.
    //

    Argument = Command->Argument;
    Index = (UCHAR)Command->Index;

    //
    // sdport sets the block length (CMD16, 512 bytes) once the card is up.
    // On a DDR bus that command is illegal: the length is fixed at 512 and
    // the card does not answer, and sdport powers it up again until it gives
    // the disk up. Ask for the card's status (CMD13) instead, which is
    // answered with the same R1.
    //

    if (BusTest ||
        (SdhcExtension->Hs400Card && (Index == 16) && (Argument == 512))) {

        Index = 13;
        Argument = (ULONG)SdhcExtension->Rca << 16;
    }

    //
    // dumpsdport does not ask for the capabilities again: it brings the card
    // up in the mode the running stack had, HS200 on a fast eMMC. The dump
    // copy has no tuning, so the card is told high speed instead (CMD6 to
    // HS_TIMING). SdhcSetSpeed and SdhcSetClock do the same for the host.
    //

    if (SdhcExtension->CrashdumpMode && (Index == 6) &&
        ((Argument & 0xFFFFF000) == 0x03B90000) &&
        ((Argument & 0x00000F00) >= 0x00000200)) {

        Argument = 0x03B90100;
    }

    SdhcWriteRegisterUlong(SdhcExtension, SDHC_ARGUMENT, Argument);

    CommandReg = (USHORT)(Index << 8);
    switch (Command->ResponseType) {
    case SdResponseTypeNone:
        break;

    case SdResponseTypeR1:
    case SdResponseTypeR5:
    case SdResponseTypeR6:
        CommandReg |= SDHC_CMD_RESPONSE_48BIT_NOBUSY | 
                      SDHC_CMD_CRC_CHECK_ENABLE | 
                      SDHC_CMD_INDEX_CHECK_ENABLE;
        break;

    case SdResponseTypeR1B:
    case SdResponseTypeR5B:
        CommandReg |= SDHC_CMD_RESPONSE_48BIT_WBUSY |
                      SDHC_CMD_CRC_CHECK_ENABLE | 
                      SDHC_CMD_INDEX_CHECK_ENABLE;
        break;

    case SdResponseTypeR2:
        CommandReg |= SDHC_CMD_RESPONSE_136BIT | 
                      SDHC_CMD_CRC_CHECK_ENABLE;
        break;

    case SdResponseTypeR3:
    case SdResponseTypeR4:
        CommandReg |= SDHC_CMD_RESPONSE_48BIT_NOBUSY;
        break;
    
    default:

        NT_ASSERTMSG("SDHC - Invalid response type", FALSE);

        return STATUS_INVALID_PARAMETER;
    }

    if (!BusTest && (Request->Command.TransferType != SdTransferTypeNone)) {
        TransferMode = 0;
        CommandReg |= SDHC_CMD_DATA_PRESENT;

    } else {
        TransferMode = 
            SdhcReadRegisterUshort(SdhcExtension, SDHC_TRANSFER_MODE);

        TransferMode &= ~SDHC_TM_DMA_ENABLE;
        TransferMode &= ~SDHC_TM_AUTO_CMD12_ENABLE;
        TransferMode &= ~SDHC_TM_AUTO_CMD23_ENABLE;
        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_TRANSFER_MODE,
                                TransferMode);
    }

    switch (Command->Type) {
    case SdCommandTypeSuspend:
        CommandType = SDHC_CMD_TYPE_SUSPEND;
        break;

    case SdCommandTypeResume:
        CommandType = SDHC_CMD_TYPE_RESUME;
        break;

    case SdCommandTypeAbort:
        CommandType = SDHC_CMD_TYPE_ABORT;
        break;

    default:
        CommandType = 0;
        break;
    }

    //
    // Set the bitmask for the required events that will fire after
    // writing to the command register. Depending on the response
    // type or whether the command involves data transfer, we will need
    // to wait on a number of different events.
    //

    InterlockedAnd((PLONG)&SdhcExtension->CurrentEvents, 0);
    Request->RequiredEvents = SDHC_IS_CMD_COMPLETE;
    if ((Command->ResponseType == SdResponseTypeR1B) ||
        (Command->ResponseType == SdResponseTypeR5B)) {

        Request->RequiredEvents |= SDHC_IS_TRANSFER_COMPLETE;
    }

    if (BusTest) {

        //
        // Nothing but the response of CMD13.
        //

    } else if (Request->Command.TransferMethod == SdTransferMethodSgDma) {
        Request->RequiredEvents |= SDHC_IS_TRANSFER_COMPLETE;

    } else if (Request->Command.TransferMethod == SdTransferMethodPio) {
        if (Request->Command.TransferDirection == SdTransferDirectionRead) {
            Request->RequiredEvents |= SDHC_IS_BUFFER_READ_READY;

        } else {
            Request->RequiredEvents |= SDHC_IS_BUFFER_WRITE_READY;
        }
    }

    //
    // Issue the actual command.
    //

    CommandReg |= CommandType;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_COMMAND, CommandReg);

    //
    // We must wait until the request completes.
    //

    return STATUS_PENDING;
}

NTSTATUS
SdhcGetResponse(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_COMMAND Command,
    _Out_ PVOID ResponseBuffer
    )

/*++

Routine Description:

    This routine reads the response of the SD card which is sent over
    the command line, and stores it in the specified buffer

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - Supplies the descriptor for this SD command.

Return value:

    STATUS_SUCCESS - Response successfully returned.

    STATUS_INVALID_PARAMETER - Invalid response length.

--*/

{

    UCHAR Index;
    PUCHAR Response;
    UCHAR ResponseLength;

    *(PUCHAR)(ResponseBuffer) = 0;

    ResponseLength = SdhcGetResponseLength(Command);
    if (ResponseLength > 16) {
        return STATUS_INVALID_PARAMETER;
    }

    Response = (PUCHAR) ResponseBuffer;
    for (Index = 0; Index < ResponseLength; Index += 1) {

#pragma prefast(suppress: 22103, "Response length is guaranteed to be <= ResponseLength.")

        Response[Index] = 
            SdhcReadRegisterUchar(SdhcExtension, SDHC_RESPONSE + Index);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
SdhcSetTransferMode(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    This routine sets up the host for a data transfer.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Command - Supplies the descriptor for this SD command.

Return value:

    STATUS_SUCCESS - Transfer mode successfully set.

    STATUS_INVALID_PARAMETER - Invalid command transfer parameters.

--*/

{

    USHORT BlockCount;
    USHORT BlockSize;
    USHORT TransferMode;

    NT_ASSERT(Request->Command.TransferMethod != SdTransferMethodUndefined);

    BlockCount = Request->Command.BlockCount;
    if (Request->Command.BlockSize > 2048) {

        NT_ASSERTMSG("SDHC - Invalid block size for command", FALSE);

        return STATUS_INVALID_PARAMETER;
    }

    if ((Request->Command.TransferDirection != SdTransferDirectionRead) &&
        (Request->Command.TransferDirection != SdTransferDirectionWrite)) {

        return STATUS_INVALID_PARAMETER;
    }

    TransferMode = 0;
    TransferMode &= ~(SDHC_TM_AUTO_CMD12_ENABLE |
                      SDHC_TM_AUTO_CMD23_ENABLE |
                      SDHC_TM_DMA_ENABLE |
                      SDHC_TM_BLKCNT_ENABLE |
                      SDHC_TM_MULTIBLOCK);

    // if (Command->TransferType = TransferTypeMultiBlockNoStop) {

    //}

    if (BlockCount > 1) {
        TransferMode |= SDHC_TM_MULTIBLOCK;
        TransferMode |= SDHC_TM_BLKCNT_ENABLE;
        TransferMode |= SDHC_TM_AUTO_CMD12_ENABLE;
    }

    if (Request->Command.TransferMethod == SdTransferMethodSgDma) {
        TransferMode |= SDHC_TM_DMA_ENABLE;

    } else {

        NT_ASSERT(Request->Command.TransferMethod == SdTransferMethodPio);

    }

    BlockSize = Request->Command.BlockSize;
    TransferMode &= ~SDHC_TM_TRANSFER_READ;
    if (Request->Command.TransferDirection == SdTransferDirectionRead) {
        TransferMode |= SDHC_TM_TRANSFER_READ;
    }

    SdhcWriteRegisterUlong(SdhcExtension, SDHC_SYSADDR, BlockCount);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_SIZE, BlockSize);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_BLOCK_COUNT, BlockCount);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_TRANSFER_MODE, TransferMode);
    return STATUS_SUCCESS;
}

VOID
SdhcReadDataPort(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _Out_writes_all_(Length) PUCHAR Buffer,
    _In_ SIZE_T Length
    )

/*++

Routine Description:

    The data port must be accessed maintaining DWORD alignment. So for example:

        IN DWORD 130
        IN DWORD 130

    is the same as

        IN USHORT 130
        IN USHORT 132
        IN UCHAR  130
        IN UCHAR  131
        IN UCHAR  132
        IN UCHAR  133

Arguments:

    SdhcExtension - Host controller specific driver context.

    Buffer - Data buffer to read.

    Length - Length of the data buffer in bytes.

Return value:

    None.

--*/

{

    PUCHAR Port;

    Port = (PUCHAR) SdhcExtension->BaseAddress + SDHC_DATA_PORT;
    while (Length >= sizeof(ULONG)) {
        SdhcReadRegisterBufferUlong(SdhcExtension,
                                    SDHC_DATA_PORT,
                                    (PULONG) Buffer,
                                    1);

        Buffer += sizeof(ULONG);
        Length -= sizeof(ULONG);
    }

    if (Length >= sizeof(USHORT)) {
        SdhcReadRegisterBufferUshort(SdhcExtension,
                                     SDHC_DATA_PORT,
                                     (PUSHORT) Buffer,
                                     1);

        Buffer += sizeof(USHORT);
        Length -= sizeof(USHORT);
    }

    if (Length >= sizeof(UCHAR)) {
        SdhcReadRegisterBufferUchar(SdhcExtension, 
                                    SDHC_DATA_PORT + sizeof(USHORT),
                                    Buffer,
                                    1);
    }
}

VOID
SdhcWriteDataPort(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_reads_(Length) PUCHAR Buffer,
    _In_ ULONG Length
    )

/*++

Routine Description:

    The data port must be accessed maintaining DWORD alignment. So for example:

        IN DWORD 130
        IN DWORD 130

    is the same as

        IN USHORT 130
        IN USHORT 132
        IN UCHAR  130
        IN UCHAR  131
        IN UCHAR  132
        IN UCHAR  133

Arguments:

    SdhcExtension - Host controller specific driver context.

    Buffer - Data buffer to write.

    Length - Length of the data buffer in bytes.

Return value:

    None.

--*/

{

    while (Length >= sizeof(ULONG)) {
        SdhcWriteRegisterBufferUlong(SdhcExtension,
                                     SDHC_DATA_PORT,
                                     (PULONG) Buffer,
                                     1);

        Buffer += sizeof(ULONG);
        Length -= sizeof(ULONG);
    }

    if (Length >= sizeof(USHORT)) {
        SdhcWriteRegisterBufferUshort(SdhcExtension,
                                      SDHC_DATA_PORT,
                                      (PUSHORT) Buffer,
                                      1);

        Buffer += sizeof(USHORT);
        Length -= sizeof(USHORT);
    }

    if (Length >= sizeof(UCHAR)) {
        SdhcWriteRegisterBufferUchar(SdhcExtension,
                                     SDHC_DATA_PORT + sizeof(USHORT),
                                     Buffer,
                                     1);
    }

    NT_ASSERT((SdhcReadRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS) & 
              SDHC_ES_BAD_DATA_SPACE_ACCESS) == 0);
}

NTSTATUS
SdhcBuildTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Prepare the transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Command - The command for which we're building the transfer request.

Return value:

    NTSTATUS

--*/

{

    NTSTATUS Status;

    NT_ASSERT(Request->Command.TransferType != SdTransferTypeNone);

    NT_ASSERT(Request->Command.TransferMethod != SdTransferMethodUndefined);

    switch (Request->Command.TransferMethod) {
    case SdTransferMethodPio:
        Status = SdhcBuildPioTransfer(SdhcExtension, Request);
        break;

    case SdTransferMethodSgDma:
        Status = SdhcBuildAdmaTransfer(SdhcExtension, Request);
        break;

    default:
        Status = STATUS_NOT_SUPPORTED;
        break;
    }

    return Status;
}

NTSTATUS
SdhcStartTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Execute the transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer request.

Return value:

    NTSTATUS

--*/

{

    NTSTATUS Status;

    NT_ASSERT(Request->Command.TransferType != SdTransferTypeNone);

    switch (Request->Command.TransferMethod) {
    case SdTransferMethodPio:
        Status = SdhcStartPioTransfer(SdhcExtension, Request);
        break;

    case SdTransferMethodSgDma:
        Status = SdhcStartAdmaTransfer(SdhcExtension, Request);
        break;

    default:
        Status = STATUS_NOT_SUPPORTED;
        break;
    }

    return Status;
}

NTSTATUS
SdhcBuildPioTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Prepare the PIO transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{

    return SdhcSetTransferMode(SdhcExtension, Request);
}


NTSTATUS
SdhcBuildAdmaTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Prepare the ADMA2 transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{

    NTSTATUS Status;
    ULONG TransferLength;

    Status = SdhcSetTransferMode(SdhcExtension, Request);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    NT_ASSERT(Request->Command.ScatterGatherList != NULL);

    //
    // Create the ADMA2 descriptor table in the host's DMA buffer.
    //

    Status = 
        SdhcCreateAdmaDescriptorTable(
            Request, 
            (BOOLEAN) SdhcExtension->Capabilities.Supported.Address64Bit,
            &TransferLength);

    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    SdhcWriteRegisterUlong(SdhcExtension, 
                           SDHC_ADMA_SYSADDR_LOW, 
                           Request->Command.DmaPhysicalAddress.LowPart);

    if (SdhcExtension->Capabilities.Supported.Address64Bit) {
        SdhcWriteRegisterUlong(SdhcExtension,
                               SDHC_ADMA_SYSADDR_HIGH,
                               Request->Command.DmaPhysicalAddress.HighPart);
    } else {

        NT_ASSERT(Request->Command.DmaPhysicalAddress.HighPart == 0);

    }

    return STATUS_SUCCESS;
}

NTSTATUS
SdhcStartPioTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Execute the PIO transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{
    ULONG CurrentEvents;
    NTSTATUS Status = STATUS_PENDING;

    NT_ASSERT((Request->Command.TransferDirection == SdTransferDirectionRead) ||
              (Request->Command.TransferDirection == SdTransferDirectionWrite));

    if (SdhcIsBusTest(SdhcExtension, &Request->Command)) {
        const ULONG Lines = Request->Command.BlockSize / 4;

        if (Request->Command.Index == 19) {
            RtlCopyMemory(s_BusTest, Request->Command.DataBuffer, Lines);
            Status = STATUS_IO_TIMEOUT;

        } else {
            RtlZeroMemory(Request->Command.DataBuffer, Request->Command.BlockSize);
            for (ULONG Byte = 0; Byte < Lines; Byte += 1) {
                Request->Command.DataBuffer[Byte] = (UCHAR)~s_BusTest[Byte];
            }

            Status = STATUS_SUCCESS;
        }

        SdhcTrace(L"bus test", Request->Command.Index, Request->Command.BlockSize,
                  (s_BusTest[0] << 8) | s_BusTest[1]);

        //
        // CMD19 ends as it does on the bus: sdport expects no success there.
        //

        InterlockedExchange((PLONG)&SdhcExtension->CurrentEvents, 0);
        Request->Command.BlockCount = 0;
        Request->Status = Status;
        SdhcCompleteRequest(SdhcExtension, Request, Status);
        return STATUS_PENDING;
    }

    CurrentEvents = InterlockedExchange((PLONG)&SdhcExtension->CurrentEvents, 0);

    if (Request->Command.TransferDirection == SdTransferDirectionRead) {
        SdhcReadDataPort(SdhcExtension,
                         Request->Command.DataBuffer,
                         Request->Command.BlockSize);

    } else {
        SdhcWriteDataPort(SdhcExtension,
                          Request->Command.DataBuffer,
                          Request->Command.BlockSize);
    }

    Request->Command.BlockCount -= 1;
    if (Request->Command.BlockCount >= 1) {
        Request->Command.DataBuffer += Request->Command.BlockSize;
        if (Request->Command.TransferDirection == SdTransferDirectionRead) {
            Request->RequiredEvents |= SDHC_IS_BUFFER_READ_READY;

        } else {
            Request->RequiredEvents |= SDHC_IS_BUFFER_WRITE_READY;
        }

        Request->Status = STATUS_MORE_PROCESSING_REQUIRED;

    } else {

        NT_ASSERT(Request->Command.BlockCount == 0);

        Request->Status = STATUS_SUCCESS;
        if ((CurrentEvents & SDHC_IS_TRANSFER_COMPLETE) != 0) {
            SdhcCompleteRequest(SdhcExtension, Request, STATUS_SUCCESS);
            Status = STATUS_SUCCESS;
        }
        else {
            Request->RequiredEvents |= SDHC_IS_TRANSFER_COMPLETE;
        }
    }

    return STATUS_PENDING;
}

NTSTATUS
SdhcStartAdmaTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Execute the ADMA2 transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{

    UNREFERENCED_PARAMETER(SdhcExtension);

    Request->Status = STATUS_SUCCESS;
    SdhcCompleteRequest(SdhcExtension, Request, Request->Status);
    return STATUS_SUCCESS;
}

USHORT
SdhcCalcClockFrequency(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG TargetFrequency,
    _Out_ PULONG ActualFrequency
    )

/*++

Routine Description:

    Execute the ADMA2 transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    TargetFrequency - The frequency in kHz to which we want to set the bus.

    ActualFrequency - The actual frequency to which the bus is set.

Return value:

    ClockControl - The value of the Clock Control register to be written.

--*/

{

    ULONG BaseFrequency;
    USHORT ClockControl;
    ULONG Divisor;
    USHORT SpecVersion;

    *ActualFrequency = 0;
    BaseFrequency = SdhcExtension->Capabilities.BaseClockFrequencyKhz;
    Divisor = MAX(BaseFrequency / TargetFrequency, 1);

    NT_ASSERT(Divisor > 0);

    SpecVersion = SdhcReadRegisterUshort(SdhcExtension, SDHC_VERSION) & 0xFF;
    if (SpecVersion > SDHC_SPEC_VERSION_3) {

        //
        // Calculate the fastest available clock frequency which is <= 
        // tthe requested frequency.
        //

        Divisor = 1;
        while (((BaseFrequency / Divisor) > TargetFrequency) &&
               (Divisor < SDHC_MAX_CLOCK_DIVISOR)) {

            Divisor <<= 1;
        }

        *ActualFrequency = BaseFrequency / Divisor;
        Divisor >>= 1;
        ClockControl = ((USHORT) Divisor << 8);

    } else {

        //
        // Host controller version 3.0 supports the 10-bit divided clock mode.
        //

        Divisor = BaseFrequency / TargetFrequency;
        Divisor >>= 1;
        if ((TargetFrequency < BaseFrequency) &&
            (TargetFrequency * 2 * Divisor != BaseFrequency)) {

            Divisor += 1;
        }

        if (Divisor > SDHC_MAX_CLOCK_DIVISOR_SPEC_3 / 2) {
            Divisor = SDHC_MAX_CLOCK_DIVISOR_SPEC_3 / 2;
        }

        if (Divisor == 0) {
            *ActualFrequency = BaseFrequency;

        } else {
            *ActualFrequency = BaseFrequency / Divisor;
            *ActualFrequency >>= 1;
        }

        ClockControl = ((USHORT) Divisor & 0xFF) << 8;
        Divisor >>= 8;
        ClockControl |= ((USHORT) Divisor & 0x03) << 6;
    }

    NT_ASSERT((BaseFrequency <= TargetFrequency) ? (Divisor == 0) : TRUE);

    return ClockControl;
}

NTSTATUS
SdhcCreateAdmaDescriptorTable(
    _In_ PSDPORT_REQUEST Request,
    _In_ BOOLEAN Use64BitDescriptor,
    _Out_ PULONG TotalTransferLength
    )

/*++

Routine Description:

    This routine creates a ADMA descriptor table based on scattor gatther list
    given by Sglist.

Arguments:

    Socket - Supplies the pointer to the socket

    Request - Data transfer request for which to build the descriptor table.

    TotalTransferLength - Supplies the pointer to return the total transfer 
                          length of the descriptor table

Return value:

    Whether the table was successfully created.

--*/

{

    PUCHAR Buffer;
    PSDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY Descriptor;
    ULONG NumberOfElements;
    PHYSICAL_ADDRESS NextAddress;
    ULONG NextLength;
    ULONG RemainingLength;
    PSCATTER_GATHER_ELEMENT SglistElement;
    
    Buffer = (PUCHAR) Request->Command.DmaVirtualAddress;
    Descriptor = NULL;
    NumberOfElements = Request->Command.ScatterGatherList->NumberOfElements;
    SglistElement = &Request->Command.ScatterGatherList->Elements[0];
    *TotalTransferLength = 0;

    NT_ASSERT(NumberOfElements > 0);

    //
    // Iterate through each element in the SG list and convert it into the
    // descriptor table required by the controller.
    //

    while (NumberOfElements > 0) {
        RemainingLength = SglistElement->Length;
        NextAddress.QuadPart = SglistElement->Address.QuadPart;

        NT_ASSERT(RemainingLength > 0);

        while (RemainingLength > 0) {
            Descriptor = (PSDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY) Buffer;
            Buffer += sizeof(SDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY);

            NT_ASSERT((ULONG_PTR) Buffer <
                      (ULONG_PTR) Request->Command.DmaVirtualAddress + 
                                  Request->Command.Length);

            NextLength = MIN(SDHC_ADMA2_MAX_LENGTH_PER_ENTRY, RemainingLength);

            //
            // The DesignWare MSHC cannot run one descriptor across a 128 MiB
            // boundary of the system address (Linux sdhci-of-dwcmshc.c,
            // BOUNDARY_OK and dwcmshc_adma_write_desc, used for the RK35xx
            // and RK3576 controllers). The HAL merges physically adjacent
            // pages into one scatter/gather element, so such an element
            // happens whenever a buffer's pages run contiguously across a
            // 128 MiB-aligned address. End the descriptor at the boundary
            // and start the next one there.
            //

            {
                ULONGLONG ToBoundary =
                    SDHC_DMA_BOUNDARY -
                    ((ULONGLONG) NextAddress.QuadPart & (SDHC_DMA_BOUNDARY - 1));

                if (NextLength > ToBoundary) {
                    NextLength = (ULONG) ToBoundary;
                }
            }

            RemainingLength -= NextLength;

            //
            // Set the entry attributes and length.
            //

            Descriptor->AsUlong = 0;
            Descriptor->Action = SDHC_ADMA2_ACTION_TRAN;
            Descriptor->Attribute = SDHC_ADMA2_ATTRIBUTE_VALID;
            Descriptor->Length = NextLength;
            *TotalTransferLength += NextLength;

            //
            // Set the address field.
            //

            if (Use64BitDescriptor) {

                //
                // The 64-bit address sits at offset 4 of a 12-byte entry, so
                // it is 8-byte aligned only in every other entry. Under
                // Windows 10 19041 the 64-bit store to entry 0 (offset 4)
                // raised STATUS_DATATYPE_MISALIGNMENT, bugcheck 0x7E at the
                // first eMMC transfer; the descriptor buffer is evidently
                // not Normal cacheable memory there. Windows 11 never showed
                // it. Store the halves with two separate 4-byte stores:
                // plain volatile stores were still paired into one STP by
                // the compiler, the intrinsic is a single STR each.
                //

                __iso_volatile_store32((volatile __int32 *) Buffer,
                                       (__int32) NextAddress.LowPart);
                __iso_volatile_store32((volatile __int32 *) (Buffer + sizeof(ULONG)),
                                       (__int32) NextAddress.HighPart);
                Buffer += sizeof(LONGLONG);

            } else {

                //
                // The HighPart should not be a non-zero value, since in the
                // DMA adapter object, we declared that this device only
                // supports 32-bit addressing.
                //

                NT_ASSERT(NextAddress.HighPart == 0);

                *((PULONG) Buffer) = NextAddress.LowPart;
                Buffer += sizeof(ULONG);
            }

            NextAddress.QuadPart += NextLength;
        }

        SglistElement += 1;
        NumberOfElements -= 1;

        //
        // Set the END bit if we're at the last element.
        //

        if (NumberOfElements == 0) {
            Descriptor->Attribute |= SDHC_ADMA2_ATTRIBUTE_END;
        }
    }

    return STATUS_SUCCESS;
}

VOID
SdhcInitializePciConfigSpace(
    _In_ PSD_MINIPORT Miniport
    )

/*++

Routine Description:

    This routine updates the PCI configuration space.

Arguments:

    Argument - Pointer to the functional device object extension for the SD host controller

Return value:

    None.

--*/

{








    if (Miniport->ConfigurationInfo.BusType != SdBusTypePci) {
        return;
    }

    //
    // Some PCI based controllers require access to PCI configuration
    // space to enable certain features. In order to do this, sdport
    // provides two APIs, SdPortGetPciConfigSpace and 
    // SdPortSetPciConfigSpace to access various PCI configuration 
    // registers. For example, to access offset 0xA0 and unset bit
    // 31 (hypothetically to turn on or off a feature):
    //  
    // ULONG PciConfig;
    //
    // PciConfig = 0;
    // SdPortGetPciConfigSpace(Miniport,
    //                         0xA0,
    //                         (PUCHAR)&PciConfig,
    //                         sizeof(PciConfig));
    //
    // PciConfig &= ~(1 << 31);
    // SdPortSetPciConfigSpace(Miniport,
    //                         0xA0,
    //                         (PUCHAR)&PciConfig,
    //                         sizeof(PciConfig));
    //
    
}

_Use_decl_annotations_
VOID
SdhcCompleteRequest(
    PSDHC_EXTENSION SdhcExtension,
    PSDPORT_REQUEST Request,
    NTSTATUS Status
    )

/*++

Routine Description:

    SdhcCompleteRequest clears the miniport run times variables associated
    with the request processing, and completes the request with SDPORT.

Arguments:

    SdhcExtension - The miniport extension.

    Request - The request to completed.

    Status - The completion status.

Return value:

    None.

--*/

{
    const SDPORT_REQUEST* CurRequest;
    const SDPORT_COMMAND* Command = &Request->Command;
    BOOLEAN IsCommandCompleted = TRUE;

    //
    // Data commands are done after all data has been
    // transfered.
    //

    if ((Command->TransferType != SdTransferTypeNone) &&
        (Command->TransferType != SdTransferTypeUndefined)) {
        IsCommandCompleted = Command->BlockCount == 0;
    } // if

    if (IsCommandCompleted) {
        CurRequest = (const SDPORT_REQUEST*)
            InterlockedExchangePointer(
                (void *volatile *) & SdhcExtension->OutstandingRequest, NULL);
        if (CurRequest != Request) {
            NT_ASSERT(FALSE);
        } // if
    } // if

    SdPortCompleteRequest(Request, Status);
} // SdhcCompleteRequest (...)

NONPAGED_SEGMENT_END; //======================================================
