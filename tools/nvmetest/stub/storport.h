/*
 * The part of the WDK that rk3xnvme.c uses, for the host test (nvmetest).
 * Values as in the WDK's storport.h.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#pragma once

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef void VOID, *PVOID;
typedef uint8_t UCHAR, *PUCHAR, BOOLEAN, *PBOOLEAN;
typedef char *PCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG, *PULONG;
typedef int32_t LONG;
typedef uint64_t ULONG64;
typedef int64_t LONG64;
typedef uintptr_t ULONG_PTR;

#define TRUE 1
#define FALSE 0
#define __forceinline inline
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define C_ASSERT(e) _Static_assert(e, #e)
#define RtlZeroMemory(p, n) memset((p), 0, (n))
#define RtlCopyMemory(d, s, n) memcpy((d), (s), (n))
#define _ARM64_BARRIER_SY 15
#define __dsb(x) __sync_synchronize()
#define __dmb(x) __sync_synchronize()

typedef struct { int64_t QuadPart; } STOR_PHYSICAL_ADDRESS, PHYSICAL_ADDRESS;

/* Cache lines cleaned by address; "physical" addresses are host pointers. */
#define ARM64_SYSINSTR(op0, op1, crn, crm, op2) (((op1) << 11) | ((crn) << 7) | ((crm) << 3) | (op2))
static unsigned cleaned;
static inline unsigned __sys(int op, int64_t a) { (void)a; if (op == 0x1BF1) cleaned++; return 0; }
#define MmIsAddressValid(p) ((uintptr_t)(p) > 4096)
static inline PHYSICAL_ADDRESS MmGetPhysicalAddress(void *p) { PHYSICAL_ADDRESS a; a.QuadPart = (int64_t)(uintptr_t)p; return a; }
static inline void *MmGetVirtualForPhysical(PHYSICAL_ADDRESS a) { return (void *)(uintptr_t)a.QuadPart; }

typedef struct {
    STOR_PHYSICAL_ADDRESS PhysicalAddress;
    ULONG Length;
    ULONG_PTR Reserved;
} STOR_SCATTER_GATHER_ELEMENT;

typedef struct {
    ULONG NumberOfElements;
    ULONG_PTR Reserved;
    STOR_SCATTER_GATHER_ELEMENT List[64];
} STOR_SCATTER_GATHER_LIST, *PSTOR_SCATTER_GATHER_LIST;

typedef struct {
    UCHAR Function, SrbStatus, ScsiStatus, PathId, TargetId, Lun;
    UCHAR CdbLength, SenseInfoBufferLength;
    ULONG SrbFlags, DataTransferLength;
    PVOID DataBuffer, SenseInfoBuffer, OriginalRequest;
    UCHAR Cdb[16];
} SCSI_REQUEST_BLOCK, *PSCSI_REQUEST_BLOCK;

typedef struct {
    STOR_PHYSICAL_ADDRESS RangeStart;
    ULONG RangeLength;
    BOOLEAN RangeInMemory;
} ACCESS_RANGE, *PACCESS_RANGE;

typedef struct {
    ULONG NumberOfAccessRanges;
    ACCESS_RANGE (*AccessRanges)[];
    int AdapterInterfaceType;
    ULONG SystemIoBusNumber, DumpMode;
    ULONG MaximumTransferLength, NumberOfPhysicalBreaks, AlignmentMask;
    ULONG NumberOfBuses, MaximumNumberOfTargets, MaximumNumberOfLogicalUnits;
    BOOLEAN ScatterGather, Master, CachesData, Dma32BitAddresses;
    UCHAR Dma64BitAddresses, MapBuffers;
    BOOLEAN NeedPhysicalAddresses, TaggedQueuing, AutoRequestSense;
    BOOLEAN MultipleRequestPerLu, ResetTargetSupported;
    int SynchronizationModel, InterruptSynchronizationMode;
    PVOID HwMSInterruptRoutine;
    ULONG MaxNumberOfIO, MaxIOsPerLun, InitialLunQueueDepth;
} PORT_CONFIGURATION_INFORMATION, *PPORT_CONFIGURATION_INFORMATION;

typedef enum {
    ScsiQuerySupportedControlTypes = 0, ScsiStopAdapter, ScsiRestartAdapter
} SCSI_ADAPTER_CONTROL_TYPE;
typedef enum { ScsiAdapterControlSuccess = 0, ScsiAdapterControlUnsuccessful } SCSI_ADAPTER_CONTROL_STATUS;
typedef struct {
    ULONG MaxControlType;
    BOOLEAN SupportedTypeList[8];
} SCSI_SUPPORTED_CONTROL_TYPE_LIST, *PSCSI_SUPPORTED_CONTROL_TYPE_LIST;

typedef ULONG sp_DRIVER_INITIALIZE(PVOID, PVOID);
typedef ULONG HW_FIND_ADAPTER(PVOID, PVOID, PVOID, PCHAR, PPORT_CONFIGURATION_INFORMATION, PBOOLEAN);
typedef BOOLEAN HW_INITIALIZE(PVOID);
typedef BOOLEAN HW_STARTIO(PVOID, PSCSI_REQUEST_BLOCK);
typedef BOOLEAN HW_INTERRUPT(PVOID);
typedef BOOLEAN HW_MESSAGE_SIGNALED_INTERRUPT_ROUTINE(PVOID, ULONG);
typedef BOOLEAN HW_RESET_BUS(PVOID, ULONG);
typedef SCSI_ADAPTER_CONTROL_STATUS HW_ADAPTER_CONTROL(PVOID, SCSI_ADAPTER_CONTROL_TYPE, PVOID);
typedef VOID HW_TIMER(PVOID);
typedef BOOLEAN STOR_SYNCHRONIZED_ACCESS(PVOID, PVOID);

typedef struct {
    ULONG HwInitializationDataSize;
    int AdapterInterfaceType;
    HW_INITIALIZE *HwInitialize;
    HW_STARTIO *HwStartIo;
    HW_INTERRUPT *HwInterrupt;
    HW_FIND_ADAPTER *HwFindAdapter;
    HW_RESET_BUS *HwResetBus;
    HW_ADAPTER_CONTROL *HwAdapterControl;
    ULONG DeviceExtensionSize, SrbExtensionSize, NumberOfAccessRanges;
    UCHAR MapBuffers;
    BOOLEAN NeedPhysicalAddresses, TaggedQueuing, AutoRequestSense, MultipleRequestPerLu;
    ULONG SrbTypeFlags;
} HW_INITIALIZATION_DATA;

enum { PCIBus = 5 };
enum { StorSynchronizeHalfDuplex = 0 };
enum { InterruptSynchronizeAll = 1 };
enum { RequestComplete = 0, RequestTimerCall = 7 };

#define SP_RETURN_NOT_FOUND 0
#define SP_RETURN_FOUND 1
#define SP_RETURN_ERROR 2
#define SP_RETURN_BAD_CONFIG 3
#define SP_INTERNAL_ADAPTER_ERROR 5
#define SCSI_DMA64_MINIPORT_FULL64BIT_SUPPORTED 2
#define STOR_MAP_NON_READ_WRITE_BUFFERS 2
#define SRB_TYPE_FLAG_SCSI_REQUEST_BLOCK 1
#define MINIPORT_REG_DWORD 4

#define SRB_FUNCTION_EXECUTE_SCSI 0x00
#define SRB_FUNCTION_SHUTDOWN 0x07
#define SRB_FUNCTION_FLUSH 0x08
#define SRB_FUNCTION_ABORT_COMMAND 0x10
#define SRB_FUNCTION_RESET_BUS 0x12
#define SRB_FUNCTION_RESET_DEVICE 0x13
#define SRB_FUNCTION_RESET_LOGICAL_UNIT 0x20
#define SRB_FUNCTION_POWER 0x24

#define SRB_STATUS_PENDING 0x00
#define SRB_STATUS_SUCCESS 0x01
#define SRB_STATUS_ABORT_FAILED 0x03
#define SRB_STATUS_ERROR 0x04
#define SRB_STATUS_BUSY 0x05
#define SRB_STATUS_INVALID_REQUEST 0x06
#define SRB_STATUS_NO_DEVICE 0x08
#define SRB_STATUS_SELECTION_TIMEOUT 0x0A
#define SRB_STATUS_BUS_RESET 0x0E
#define SRB_STATUS_INVALID_LUN 0x20
#define SRB_STATUS_AUTOSENSE_VALID 0x80
#define SRB_FLAGS_DISABLE_AUTOSENSE 0x20

#define SCSISTAT_GOOD 0x00
#define SCSISTAT_CHECK_CONDITION 0x02
#define SCSI_SENSE_ERRORCODE_FIXED_CURRENT 0x70
#define SCSI_SENSE_MEDIUM_ERROR 0x03
#define SCSI_SENSE_HARDWARE_ERROR 0x04
#define SCSI_SENSE_ILLEGAL_REQUEST 0x05
#define SCSI_SENSE_DATA_PROTECT 0x07
#define SCSI_ADSENSE_NO_SENSE 0x00
#define SCSI_ADSENSE_ILLEGAL_COMMAND 0x20
#define SCSI_ADSENSE_ILLEGAL_BLOCK 0x21
#define SCSI_ADSENSE_INVALID_CDB 0x24
#define SCSI_ADSENSE_WRITE_PROTECT 0x27
#define DIRECT_ACCESS_DEVICE 0

#define SCSIOP_TEST_UNIT_READY 0x00
#define SCSIOP_REQUEST_SENSE 0x03
#define SCSIOP_READ6 0x08
#define SCSIOP_WRITE6 0x0A
#define SCSIOP_INQUIRY 0x12
#define SCSIOP_RESERVE_UNIT 0x16
#define SCSIOP_RELEASE_UNIT 0x17
#define SCSIOP_MODE_SENSE 0x1A
#define SCSIOP_START_STOP_UNIT 0x1B
#define SCSIOP_MEDIUM_REMOVAL 0x1E
#define SCSIOP_READ_CAPACITY 0x25
#define SCSIOP_READ 0x28
#define SCSIOP_WRITE 0x2A
#define SCSIOP_VERIFY 0x2F
#define SCSIOP_SYNCHRONIZE_CACHE 0x35
#define SCSIOP_MODE_SENSE10 0x5A
#define SCSIOP_READ16 0x88
#define SCSIOP_WRITE16 0x8A
#define SCSIOP_VERIFY16 0x8F
#define SCSIOP_SYNCHRONIZE_CACHE16 0x91
#define SCSIOP_SERVICE_ACTION_IN16 0x9E
#define SCSIOP_REPORT_LUNS 0xA0
#define SCSIOP_READ12 0xA8
#define SCSIOP_WRITE12 0xAA
#define SERVICE_ACTION_READ_CAPACITY16 0x10

ULONG StorPortReadRegisterUlong(PVOID dx, PULONG reg);
VOID StorPortWriteRegisterUlong(PVOID dx, PULONG reg, ULONG v);
VOID StorPortStallExecution(ULONG us);
VOID StorPortNotification(int type, PVOID dx, ...);
VOID StorPortLogError(PVOID dx, PSCSI_REQUEST_BLOCK srb, UCHAR p, UCHAR t, UCHAR l, ULONG code, ULONG id);
PSTOR_SCATTER_GATHER_LIST StorPortGetScatterGatherList(PVOID dx, PSCSI_REQUEST_BLOCK srb);
STOR_PHYSICAL_ADDRESS StorPortGetPhysicalAddress(PVOID dx, PSCSI_REQUEST_BLOCK srb, PVOID va, ULONG *len);
PVOID StorPortGetUncachedExtension(PVOID dx, PPORT_CONFIGURATION_INFORMATION ci, ULONG bytes);
PVOID StorPortGetDeviceBase(PVOID dx, int type, ULONG bus, STOR_PHYSICAL_ADDRESS a, ULONG n, BOOLEAN io);
PUCHAR StorPortAllocateRegistryBuffer(PVOID dx, PULONG len);
VOID StorPortFreeRegistryBuffer(PVOID dx, PUCHAR buf);
BOOLEAN StorPortRegistryRead(PVOID dx, PUCHAR name, ULONG global, ULONG type, PUCHAR buf, PULONG len);
BOOLEAN StorPortSynchronizeAccess(PVOID dx, STOR_SYNCHRONIZED_ACCESS *fn, PVOID ctx);
ULONG StorPortInitialize(PVOID drv, PVOID reg, HW_INITIALIZATION_DATA *init, PVOID ctx);
