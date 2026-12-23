/*
 * driver.c - RK3588 (rkvenc0, VEPU580) and RK3576 (rkvenc0, VEPU510) video
 * encoder core
 *
 * A KMDF function driver for ACPI\RKCP0580, which edk2-rk3588 publishes
 * (Venc.asl) only when "Video encoder (experimental)" is on in setup. The
 * firmware has powered PD_VENC0 and set the clocks; this driver touches
 * neither and has no power management of its own.
 *
 * It encodes H.264 I and P pictures, one at a time. Each open handle is a
 * stream of its own. The caller names two buffers by handle and says what
 * to encode (rkvenc_ioctl.h); it never gives an address or a register
 * value. The register file is built here, by lib/vepu580_h264.c, from sizes
 * checked against the buffers. Rate control is the caller's business.
 *
 * Memory: the core has an IOMMU of its own (two instances, the
 * "rockchip,rk3568-iommu" entry format), and it runs only with translation
 * on and this driver's page tables, which hold the callers' buffers and the
 * driver's working buffers and nothing else. If translation does
 * not come on, nothing is encoded: there is no fallback to physical
 * addresses. The tables, the IOMMU sequences and the buffer handling are
 * those of the video decoder driver (../vdpu383/driver.c), which follow
 * mainline's rockchip-iommu.c.
 *
 * Start, completion and error handling follow "media: rockchip: Add a
 * VEPU580 stateless video encoder driver", Arun Iyengar, linux-media,
 * 2026-11-10 (GPL-2.0), rkvenc.c:
 * https://lore.kernel.org/all/20261110-rkvenc-v1-0-ea8b47122d8c@gmail.com/
 *
 * RK3576: ACPI\RKCP0510, H.264 only, not run on a board. The core is built,
 * started and finished as VencHw and "VEPU510" below say; everything else is
 * the same code. Its start and the end of a picture follow Rockchip's
 * mpp_rkvenc2.c (GPL-2.0+ or MIT), rkvenc_run() and rkvenc2_read_slice_len().
 *
 * Only administrators and SYSTEM can open the device, unless UserAccess is
 * set (VencEvtDeviceAdd).
 *
 * Copyright (c) 2026 Arun Iyengar <aiyengar1990@gmail.com> (start and
 * error sequences)
 * Copyright (c) 2021 Rockchip Electronics Co., Ltd. (VEPU510 start and end)
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <ntifs.h>      /* KeStackAttachProcess; includes ntddk.h */
#include <wdf.h>
#include <intrin.h>
#include <acpiioct.h>

#include "rkvenc_ioctl.h"
#include "lib/vepu580_h264.h"
#include "lib/vepu580_hevc.h"
#include "lib/vepu510_h264.h"
#include "../../include/rk_devmem.h"
#include "../../include/rk_soc_km.h"

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD VencEvtDeviceAdd;
EVT_WDF_DRIVER_UNLOAD VencEvtDriverUnload;
VOID VencProcessNotify(_In_ HANDLE ParentId, _In_ HANDLE ProcessId, _In_ BOOLEAN Create);
EVT_WDF_DEVICE_PREPARE_HARDWARE VencEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE VencEvtReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY VencEvtD0Entry;
EVT_WDF_DEVICE_D0_ENTRY_POST_INTERRUPTS_ENABLED VencEvtD0EntryPostInterrupts;
EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED VencEvtD0ExitPreInterrupts;
EVT_WDF_INTERRUPT_ISR VencEvtIsr;
EVT_WDF_INTERRUPT_DPC VencEvtDpc;
EVT_WDF_INTERRUPT_ISR VencEvtMmuIsr;
EVT_WDF_INTERRUPT_DPC VencEvtMmuDpc;
EVT_WDF_OBJECT_CONTEXT_CLEANUP VencEvtDeviceCleanup;
EVT_WDF_IO_IN_CALLER_CONTEXT VencEvtIoInCallerContext;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL VencEvtIoDeviceControl;
EVT_WDF_DEVICE_FILE_CREATE VencEvtFileCreate;
EVT_WDF_FILE_CLEANUP VencEvtFileCleanup;

#define VENC_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, "rkvenc: " fmt "\n", __VA_ARGS__)

#define VENC_POOL_TAG           'cneV'

#define VENC_REG_BLOCK          0x10000u
#define VENC_REG_DBG_AXIP0_CMD  0x5300u     /* bit 1 clears the bus counters */
#define VENC_CLR_SAFE           1u
#define VENC_CLR_FORCE          2u
#define VENC_INT_ALL            0x3FFu
/* watchdog: source loading, in 1024 core clocks: 100 ms at 800 MHz */
#define VENC_WDG_100MS          78125u
#define VENC_TIMEOUT_MS         500

/* The IOMMU (rockchip-iommu.c), its instances given one directory */
#define MMU_INSTANCES           2u          /* at most; VENC_HW.Mmus */
#define MMU_BASE(i)             (0xF000u + 0x40u * (i))
#define MMU_DTE_ADDR            0x00
#define MMU_STATUS              0x04
#define MMU_COMMAND             0x08
#define MMU_PAGE_FAULT_ADDR     0x0C
#define MMU_INT_CLEAR           0x18
#define MMU_INT_MASK            0x1C
#define MMU_INT_STATUS          0x20
#define MMU_AUTO_GATING         0x24
#define MMU_ST_PAGING           0x01u
#define MMU_ST_FAULT            0x02u
#define MMU_ST_STALL            0x04u
#define MMU_CMD_ENABLE_PAGING   0
#define MMU_CMD_DISABLE_PAGING  1
#define MMU_CMD_ENABLE_STALL    2
#define MMU_CMD_DISABLE_STALL   3
#define MMU_CMD_ZAP             4
#define MMU_CMD_FAULT_DONE      5
#define MMU_IRQ_FAULT           0x01u
#define MMU_IRQ_ALL             0x03u       /* page fault, bus error */
#define MMU_GATING_NO_DTE_LIMIT 0x80000000u
#define MMU_DTE_VALID           0x1u
#define MMU_PTE_RW_VALID        0x7u

/* IO addresses: 32 bits, a directory of 1024 page tables of 1024 pages.
 * The first 16 MiB are never handed out, so 0 and small numbers fault. */
#define IOVA_PAGES              0x100000u
#define IOVA_FIRST_PAGE         0x1000u
#define PT_COUNT                1024u
/* after this many faults in one encode the IOMMU's interrupt is masked, so
 * that a runaway core cannot keep a CPU busy */
#define FAULTS_PER_RUN          32

#define VENC_MAX_ALLOC          (64u * 1024 * 1024)
#define VENC_MAX_PER_FILE       (128u * 1024 * 1024)
#define VENC_MAX_TOTAL          (512u * 1024 * 1024)
#define VENC_MAX_FILES          8

/* The two cores, by hardware ID */
typedef struct _VENC_HW {
    BOOLEAN         Vepu510;
    ULONG           Mmus;           /* IOMMU instances, each with an interrupt */
    ULONG           IntError;
} VENC_HW;

static const char *const VencHids[] = { "RKCP0580", "RKCP0510" };
static const VENC_HW VencHw[] = {
    { FALSE, 2, V580_INT_ERROR },
    { TRUE, 1, V510_INT_ERROR },
};

typedef struct _VENC_ALLOC {
    LIST_ENTRY      Link;
    ULONG           Handle;
    WDFFILEOBJECT   Owner;
    ULONG           Iova;           /* 0: not mapped */
    SIZE_T          Size;
    PMDL            Mdl;
    PEPROCESS       Process;        /* where UserVa is; NULL for a working buffer */
    PVOID           UserVa;         /* MapLock */
    LIST_ENTRY      MapLink;        /* in Maps while UserVa is there */
} VENC_ALLOC, *PVENC_ALLOC;

typedef struct _VENC_STREAM {
    BOOLEAN         Hevc;
    union {
        V580_H264Stream H264;
        V580_HevcStream Hevc265;
    } u;
} VENC_STREAM;

typedef struct _VENC_FILE {
    BOOLEAN         Counted;
    BOOLEAN         Closing;        /* AllocLock: no more buffers for this file */

    /* The stream, all under RunGate. Two reconstructions, each with its
     * downscaled copy: the last picture is in Slot[Last], the one it was
     * predicted from in the other. */
    struct {
        PVENC_ALLOC Recon, Thumb;
        BOOLEAN     Idr;            /* what is in it */
    } Slot[2];
    ULONG           Last;
    BOOLEAN         HaveLast;       /* Slot[Last] holds a picture of Stream */
    USHORT          FrameNum, IdrPicId;     /* of the last picture */
    VENC_STREAM     Stream;
} VENC_FILE, *PVENC_FILE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(VENC_FILE, GetFileContext)

typedef struct _VENC_DEVICE {
    WDFDEVICE       Device;
    const VENC_HW  *Hw;
    BOOLEAN         Hold;           /* VEPU510: Hold in the hardware key, 1 when it is not there */
    BOOLEAN         WatchdogOff;    /* VEPU510: for the next picture */
    PVOID           Page0;          /* VEPU510: at IO address 0 */
    PUCHAR          Regs;
    WDFINTERRUPT    Interrupt;
    WDFINTERRUPT    MmuInterrupt[MMU_INSTANCES];
    BOOLEAN         InterruptsConnected;
    BOOLEAN         Stopped;        /* a reset failed: the core may still be running */
    ULONG           Version;

    KEVENT          RunDone;
    volatile LONG   RunPending;
    volatile LONG   RunMmuFaults;
    ULONG           RunIrq;
    ULONG           RunFaultAddr;

    /* counters, GET_INFO */
    volatile LONG   Interrupts, MmuFaults;
    ULONG           LastIrq, LastFault;
    ULONG           Encodes, Failures, Resets, ResetFailures;
    ULONG           StepSeq;

    /* MmuLock: the tables, the IO address bitmap, the IOMMU's commands */
    FAST_MUTEX      MmuLock;
    BOOLEAN         MmuLive;        /* translation is on */
    PULONG          Dt;
    PHYSICAL_ADDRESS DtPa;
    PULONG          Pt[PT_COUNT];
    PULONG          IovaBits;
    RTL_BITMAP      IovaMap;
    ULONG           IovaHint;
    ULONG           Pages;

    /* RunGate: held across an encode, so that no buffer goes away under
     * the core. An event, because an encode writes the registry and needs
     * PASSIVE_LEVEL. Taken before AllocLock and MmuLock. */
    KEVENT          RunGate;
    WDFWAITLOCK     AllocLock;      /* Allocs, NextHandle, Files */
    LIST_ENTRY      Allocs;
    ULONG           NextHandle;
    ULONG           Files;

    V580_Image     *Image;          /* RunGate */
    BOOLEAN         Tried[2][2];    /* H.264, HEVC; IDR, P: did not hang */
    BOOLEAN         HevcBefore;     /* the last picture was HEVC */
} VENC_DEVICE, *PVENC_DEVICE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(VENC_DEVICE, GetContext)

static __forceinline ULONG
Rd(_In_ PVENC_DEVICE D, _In_ ULONG Off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(D->Regs + Off));
}

static __forceinline VOID
Wr(_In_ PVENC_DEVICE D, _In_ ULONG Off, _In_ ULONG V)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(D->Regs + Off), V);
}

/* ------------------------------------------------------- breadcrumbs */

/*
 * What the driver is doing and what it read, in the device's hardware key,
 * flushed at once, so that a hang or a bugcheck can be read afterwards:
 *
 *   reg query "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0580\0\Device Parameters"
 */
_Success_(return) static BOOLEAN
VencOpenKey(_In_ PVENC_DEVICE D, _Out_ WDFKEY *Key)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return FALSE;
    return NT_SUCCESS(WdfDeviceOpenRegistryKey(D->Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ | KEY_WRITE,
                                               WDF_NO_OBJECT_ATTRIBUTES, Key));
}

static VOID
VencFact(_In_ PVENC_DEVICE D, _In_ PCWSTR Name, _In_ ULONG Value)
{
    UNICODE_STRING n;
    WDFKEY key;

    if (!VencOpenKey(D, &key))
        return;
    RtlInitUnicodeString(&n, Name);
    (VOID)WdfRegistryAssignULong(key, &n, Value);
    (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(key));
    WdfRegistryClose(key);
}

static VOID
VencCrumb(_In_ PVENC_DEVICE D, _In_ PCWSTR Step)
{
    UNICODE_STRING n, v;
    WDFKEY key;

    VENC_LOG("%ws", Step);
    if (!VencOpenKey(D, &key))
        return;
    RtlInitUnicodeString(&n, L"LastStep");
    RtlInitUnicodeString(&v, Step);
    (VOID)WdfRegistryAssignUnicodeString(key, &n, &v);
    RtlInitUnicodeString(&n, L"StepSeq");
    (VOID)WdfRegistryAssignULong(key, &n, ++D->StepSeq);
    (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(key));
    WdfRegistryClose(key);
}

/*
 * TRUE when the last start or the first encode after one never came back:
 * a hang or a bugcheck. Windows starts the driver at every boot, so without
 * this the board would hang at every boot too. Deleting LastStep allows the
 * next try.
 */
static BOOLEAN
VencLastTryHung(_In_ PVENC_DEVICE D)
{
    static const PCWSTR unfinished[] = {
        L"D0Entry: first register read", L"D0Entry: IOMMU on", L"Encode: first picture, starting",
        L"Encode: first P picture, starting", L"Encode: first HEVC picture, starting",
        L"Encode: first HEVC P picture, starting",
    };
    UNICODE_STRING n, v, u;
    WCHAR text[64];
    BOOLEAN hung = FALSE;
    WDFKEY key;
    ULONG i;

    if (!VencOpenKey(D, &key))
        return FALSE;
    RtlInitUnicodeString(&n, L"LastStep");
    v.Buffer = text;
    v.Length = 0;
    v.MaximumLength = sizeof(text);
    if (NT_SUCCESS(WdfRegistryQueryUnicodeString(key, &n, NULL, &v)))
        for (i = 0; i < ARRAYSIZE(unfinished); i++) {
            RtlInitUnicodeString(&u, unfinished[i]);
            if (RtlEqualUnicodeString(&v, &u, FALSE))
                hung = TRUE;
        }
    WdfRegistryClose(key);
    return hung;
}

/* ------------------------------------------------------------- IOMMU */

/* rk_mk_dte_v2(), rk_mk_pte_v2(): address bits 35:32 in 11:8, 39:36 in 7:4 */
static ULONG
MmuEntry(_In_ ULONG64 Pa, _In_ ULONG Flags)
{
    return (ULONG)(Pa & 0xFFFFF000u) | (((ULONG)(Pa >> 32) & 0xF) << 8) | (((ULONG)(Pa >> 36) & 0xF) << 4) | Flags;
}

/* 0 for an instance the core does not have */
static ULONG
MmuStatus(_In_ PVENC_DEVICE D, _In_ ULONG Instance)
{
    return Instance < D->Hw->Mmus ? Rd(D, MMU_BASE(Instance) + MMU_STATUS) : 0;
}

static BOOLEAN
MmuWait(_In_ PVENC_DEVICE D, _In_ ULONG Base, _In_ ULONG Mask, _In_ ULONG Want)
{
    ULONG i;

    for (i = 0; i < 1000; i++) {
        if ((Rd(D, Base + MMU_STATUS) & Mask) == Want)
            return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

/* rk_iommu_enable(). MmuLock held. TRUE if both instances translate. */
static BOOLEAN
MmuEnable(_In_ PVENC_DEVICE D)
{
    ULONG dte = MmuEntry((ULONG64)D->DtPa.QuadPart, MMU_DTE_VALID);
    BOOLEAN ok = TRUE;
    ULONG i, b;

    __dsb(_ARM64_BARRIER_SY);           /* table writes before the walk */
    for (i = 0; i < D->Hw->Mmus; i++) {
        b = MMU_BASE(i);
        if (Rd(D, b + MMU_STATUS) & MMU_ST_PAGING) {
            if (Rd(D, b + MMU_STATUS) & MMU_ST_FAULT)
                Wr(D, b + MMU_COMMAND, MMU_CMD_FAULT_DONE);
            Wr(D, b + MMU_COMMAND, MMU_CMD_ENABLE_STALL);
            (VOID)MmuWait(D, b, MMU_ST_STALL, MMU_ST_STALL);
        }
        Wr(D, b + MMU_DTE_ADDR, dte);
        Wr(D, b + MMU_COMMAND, MMU_CMD_ZAP);
        Wr(D, b + MMU_INT_CLEAR, MMU_IRQ_ALL);
        Wr(D, b + MMU_INT_MASK, MMU_IRQ_ALL);
        Wr(D, b + MMU_AUTO_GATING, Rd(D, b + MMU_AUTO_GATING) | MMU_GATING_NO_DTE_LIMIT);
    }
    for (i = 0; i < D->Hw->Mmus; i++) {
        b = MMU_BASE(i);
        if (!(Rd(D, b + MMU_STATUS) & MMU_ST_PAGING))
            Wr(D, b + MMU_COMMAND, MMU_CMD_ENABLE_PAGING);
        if (!MmuWait(D, b, MMU_ST_PAGING, MMU_ST_PAGING))
            ok = FALSE;
    }
    for (i = 0; i < D->Hw->Mmus; i++) {
        b = MMU_BASE(i);
        if (Rd(D, b + MMU_STATUS) & MMU_ST_STALL) {
            Wr(D, b + MMU_COMMAND, MMU_CMD_DISABLE_STALL);
            if (!MmuWait(D, b, MMU_ST_STALL, 0))
                ok = FALSE;
        }
    }
    if (!ok)
        VENC_LOG("IOMMU not on: status 0x%08x 0x%08x", MmuStatus(D, 0), MmuStatus(D, 1));
    return ok;
}

/* rk_iommu_disable() */
static VOID
MmuDisable(_In_ PVENC_DEVICE D)
{
    ULONG i, b;

    for (i = 0; i < D->Hw->Mmus; i++) {
        b = MMU_BASE(i);
        Wr(D, b + MMU_INT_MASK, 0);
        if (!(Rd(D, b + MMU_STATUS) & MMU_ST_PAGING))
            continue;
        Wr(D, b + MMU_COMMAND, MMU_CMD_ENABLE_STALL);
        (VOID)MmuWait(D, b, MMU_ST_STALL, MMU_ST_STALL);
        Wr(D, b + MMU_COMMAND, MMU_CMD_DISABLE_PAGING);
        (VOID)MmuWait(D, b, MMU_ST_PAGING, 0);
        Wr(D, b + MMU_COMMAND, MMU_CMD_DISABLE_STALL);
    }
}

/* After the tables changed. MmuLock held. */
static VOID
MmuZap(_In_ PVENC_DEVICE D)
{
    ULONG i;

    __dsb(_ARM64_BARRIER_SY);
    if (D->MmuLive)
        for (i = 0; i < D->Hw->Mmus; i++)
            Wr(D, MMU_BASE(i) + MMU_COMMAND, MMU_CMD_ZAP);
}

/* One zeroed, non-cached page below 4 GiB for the tables. */
static PULONG
MmuTablePage(_Out_ PHYSICAL_ADDRESS *Pa)
{
    PHYSICAL_ADDRESS low, high, skip;
    PVOID va;

    low.QuadPart = 0;
    high.QuadPart = 0xFFFFFFFF;
    skip.QuadPart = 0;
    Pa->QuadPart = 0;
    va = MmAllocateContiguousNodeMemory(PAGE_SIZE, low, high, skip, PAGE_READWRITE | PAGE_NOCACHE, MM_ANY_NODE_OK);
    if (va) {
        RkDevZero(va, PAGE_SIZE);       /* no DC ZVA here on Windows 10 (rk_devmem.h) */
        *Pa = MmGetPhysicalAddress(va);
    }
    return (PULONG)va;
}

/* MmuLock held. */
static VOID
MmuClear(_In_ PVENC_DEVICE D, _In_ ULONG Page, _In_ ULONG Count)
{
    ULONG i;

    for (i = Page; i < Page + Count; i++) {
        PULONG pt = D->Pt[i >> 10];

        if (pt && RkDevRead32(&pt[i & 0x3FF])) {
            RkDevWrite32(&pt[i & 0x3FF], 0);
            D->Pages--;
        }
    }
}

/* The pages of an MDL at a free run of IO addresses. All or nothing. */
static NTSTATUS
MmuMap(_In_ PVENC_DEVICE D, _Inout_ PVENC_ALLOC A)
{
    PPFN_NUMBER pfn = MmGetMdlPfnArray(A->Mdl);
    ULONG count = (ULONG)(A->Size >> PAGE_SHIFT), first, i;
    NTSTATUS status = STATUS_SUCCESS;

    ExAcquireFastMutex(&D->MmuLock);
    first = RtlFindClearBitsAndSet(&D->IovaMap, count, D->IovaHint);
    if (first == 0xFFFFFFFF) {
        ExReleaseFastMutex(&D->MmuLock);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    /* go on from here next time: a stale address then faults */
    D->IovaHint = (first + count) % IOVA_PAGES;
    for (i = 0; i < count; i++) {
        ULONG page = first + i;
        ULONG64 pa = (ULONG64)pfn[i] << PAGE_SHIFT;

        if (!D->Pt[page >> 10]) {
            PHYSICAL_ADDRESS ptPa;

            D->Pt[page >> 10] = MmuTablePage(&ptPa);
            if (D->Pt[page >> 10])
                RkDevWrite32(&D->Dt[page >> 10], MmuEntry((ULONG64)ptPa.QuadPart, MMU_DTE_VALID));
        }
        if (!D->Pt[page >> 10] || pa >= (1ull << 40)) {
            MmuClear(D, first, i);
            RtlClearBits(&D->IovaMap, first, count);
            status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        RkDevWrite32(&D->Pt[page >> 10][page & 0x3FF], MmuEntry(pa, MMU_PTE_RW_VALID));
        D->Pages++;
    }
    if (NT_SUCCESS(status))
        A->Iova = first << PAGE_SHIFT;
    MmuZap(D);
    ExReleaseFastMutex(&D->MmuLock);
    return status;
}

static NTSTATUS
MmuInit(_In_ PVENC_DEVICE D)
{
    if (D->Dt)
        return STATUS_SUCCESS;
    D->IovaBits = (PULONG)ExAllocatePool2(POOL_FLAG_NON_PAGED, IOVA_PAGES / 8, VENC_POOL_TAG);
    if (!D->IovaBits)
        return STATUS_INSUFFICIENT_RESOURCES;
    D->Dt = MmuTablePage(&D->DtPa);
    if (!D->Dt)
        return STATUS_INSUFFICIENT_RESOURCES;       /* VencEvtDeviceCleanup frees the bitmap */
    RtlInitializeBitMap(&D->IovaMap, D->IovaBits, IOVA_PAGES);
    RtlClearAllBits(&D->IovaMap);
    RtlSetBits(&D->IovaMap, 0, IOVA_FIRST_PAGE);
    RtlSetBits(&D->IovaMap, IOVA_PAGES - 1, 1);     /* no buffer ends at 2^32 */
    D->IovaHint = IOVA_FIRST_PAGE;
    return STATUS_SUCCESS;
}

/*
 * VEPU510: a page of its own at IO address 0. Under Linux the core wrote to
 * address 0 once per picture, which the RFC put down to the hold at the end
 * of a picture (VencStart510), and after a page fault the core's watchdog
 * fires as soon as the next picture starts (mpp_rkvenc2.c). Nothing reads the
 * page.
 */
static NTSTATUS
MmuPage0(_In_ PVENC_DEVICE D)
{
    PHYSICAL_ADDRESS pa, ptPa;

    if (!D->Page0)
        D->Page0 = MmuTablePage(&pa);
    if (!D->Page0)
        return STATUS_INSUFFICIENT_RESOURCES;
    pa = MmGetPhysicalAddress(D->Page0);
    if (!D->Pt[0]) {
        D->Pt[0] = MmuTablePage(&ptPa);
        if (!D->Pt[0])
            return STATUS_INSUFFICIENT_RESOURCES;
        RkDevWrite32(&D->Dt[0], MmuEntry((ULONG64)ptPa.QuadPart, MMU_DTE_VALID));
    }
    RkDevWrite32(&D->Pt[0][0], MmuEntry((ULONG64)pa.QuadPart, MMU_PTE_RW_VALID));
    return STATUS_SUCCESS;
}

/* ----------------------------------------------------------- buffers */

/*
 * The buffers mapped into a program. A handle can outlive the process that
 * made the buffers (a child inherits it, or it was duplicated), and an
 * address space that is gone must not be unmapped from. So the mappings of a
 * process end with it (VencProcessNotify), and the lock keeps the process
 * there while somebody else unmaps.
 */
static WDFWAITLOCK MapLock;
static LIST_ENTRY Maps;

static VOID
VencUnmapUser(_In_ PVENC_ALLOC A)
{
    KAPC_STATE apc;

    WdfWaitLockAcquire(MapLock, NULL);
    if (A->UserVa) {
        RemoveEntryList(&A->MapLink);
        KeStackAttachProcess(A->Process, &apc);
        MmUnmapLockedPages(A->UserVa, A->Mdl);
        KeUnstackDetachProcess(&apc);
        A->UserVa = NULL;
    }
    WdfWaitLockRelease(MapLock);
}

/* On the last thread of a process that ends, its address space still there. */
VOID
VencProcessNotify(_In_ HANDLE ParentId, _In_ HANDLE ProcessId, _In_ BOOLEAN Create)
{
    PLIST_ENTRY e, next;

    UNREFERENCED_PARAMETER(ParentId);
    UNREFERENCED_PARAMETER(ProcessId);
    if (Create)
        return;
    WdfWaitLockAcquire(MapLock, NULL);
    for (e = Maps.Flink; e != &Maps; e = next) {
        PVENC_ALLOC a = CONTAINING_RECORD(e, VENC_ALLOC, MapLink);

        next = e->Flink;
        if (a->UserVa && a->Process == PsGetCurrentProcess()) {
            RemoveEntryList(&a->MapLink);
            MmUnmapLockedPages(a->UserVa, a->Mdl);
            a->UserVa = NULL;
        }
    }
    WdfWaitLockRelease(MapLock);
}

static VOID
VencFreeAlloc(_In_ PVENC_DEVICE D, _In_opt_ PVENC_ALLOC A)
{
    if (!A)
        return;
    /* the core loses the pages first */
    if (A->Iova && !D->Stopped) {
        ExAcquireFastMutex(&D->MmuLock);
        MmuClear(D, A->Iova >> PAGE_SHIFT, (ULONG)(A->Size >> PAGE_SHIFT));
        MmuZap(D);
        RtlClearBits(&D->IovaMap, A->Iova >> PAGE_SHIFT, (ULONG)(A->Size >> PAGE_SHIFT));
        ExReleaseFastMutex(&D->MmuLock);
    }
    VencUnmapUser(A);
    if (A->Process)
        ObDereferenceObject(A->Process);
    /* a core that could not be reset may still write to them: the pages
     * and their IO addresses stay taken until the next restart */
    if (A->Mdl && !(D->Stopped && A->Iova)) {
        MmFreePagesFromMdl(A->Mdl);
        ExFreePool(A->Mdl);
    }
    ExFreePoolWithTag(A, VENC_POOL_TAG);
}

/* Zeroed pages of DRAM, mapped for the core. Write combined is Normal
 * non-cacheable on ARM64: the encoder is not coherent with the caches. */
_Success_(NT_SUCCESS(return)) static NTSTATUS
VencNewAlloc(_In_ PVENC_DEVICE D, _In_ SIZE_T Bytes, _Outptr_ PVENC_ALLOC *Out)
{
    PHYSICAL_ADDRESS low, high, skip;
    PVENC_ALLOC a;
    NTSTATUS status;

    *Out = NULL;
    a = (PVENC_ALLOC)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*a), VENC_POOL_TAG);
    if (!a)
        return STATUS_INSUFFICIENT_RESOURCES;
    a->Size = (Bytes + PAGE_SIZE - 1) & ~((SIZE_T)PAGE_SIZE - 1);
    low.QuadPart = 0;
    high.QuadPart = (1ll << 40) - 1;
    skip.QuadPart = 0;
    a->Mdl = MmAllocatePagesForMdlEx(low, high, skip, a->Size, MmWriteCombined, MM_ALLOCATE_FULLY_REQUIRED);
    if (!a->Mdl || MmGetMdlByteCount(a->Mdl) != a->Size)
        status = STATUS_INSUFFICIENT_RESOURCES;
    else
        status = MmuMap(D, a);
    if (!NT_SUCCESS(status)) {
        VencFreeAlloc(D, a);
        return status;
    }
    *Out = a;
    return STATUS_SUCCESS;
}

/* In the caller's context: the mapping goes into its address space. */
static NTSTATUS
VencIoctlAlloc(_In_ PVENC_DEVICE D, _In_ WDFREQUEST Request, _Out_ ULONG_PTR *Info)
{
    WDFFILEOBJECT fo = WdfRequestGetFileObject(Request);
    RKVENC_ALLOC_IN *in;
    RKVENC_ALLOC_OUT *out;
    PVENC_ALLOC a;
    PLIST_ENTRY e;
    SIZE_T held = 0, total = 0;
    ULONG size;
    NTSTATUS status;

    *Info = 0;
    status = WdfRequestRetrieveInputBuffer(Request, sizeof(*in), (PVOID *)&in, NULL);
    if (!NT_SUCCESS(status))
        return status;
    size = in->size;                    /* in and out are one buffer */
    if (!size || size > VENC_MAX_ALLOC || in->reserved)
        return STATUS_INVALID_PARAMETER;
    status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*out), (PVOID *)&out, NULL);
    if (!NT_SUCCESS(status))
        return status;
    if (!D->MmuLive)
        return STATUS_DEVICE_NOT_READY;

    status = VencNewAlloc(D, size, &a);
    if (!NT_SUCCESS(status))
        return status;
    __try {
        a->UserVa = MmMapLockedPagesSpecifyCache(a->Mdl, UserMode, MmWriteCombined, NULL, FALSE,
                                                 NormalPagePriority | MdlMappingNoExecute);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        a->UserVa = NULL;
    }
    if (!a->UserVa) {
        VencFreeAlloc(D, a);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    a->Process = PsGetCurrentProcess();
    ObReferenceObject(a->Process);
    WdfWaitLockAcquire(MapLock, NULL);
    InsertTailList(&Maps, &a->MapLink);
    WdfWaitLockRelease(MapLock);
    a->Owner = fo;

    WdfWaitLockAcquire(D->AllocLock, NULL);
    for (e = D->Allocs.Flink; e != &D->Allocs; e = e->Flink) {
        PVENC_ALLOC b = CONTAINING_RECORD(e, VENC_ALLOC, Link);

        total += b->Size;
        if (b->Owner == fo)
            held += b->Size;
    }
    if (GetFileContext(fo)->Closing)
        status = STATUS_CANCELLED;
    else if (held + a->Size > VENC_MAX_PER_FILE || total + a->Size > VENC_MAX_TOTAL)
        status = STATUS_QUOTA_EXCEEDED;
    else {
        a->Handle = ++D->NextHandle;
        out->handle = a->Handle;
        out->size = (ULONG)a->Size;
        out->user_va = (ULONGLONG)(ULONG_PTR)a->UserVa;
        InsertTailList(&D->Allocs, &a->Link);
    }
    WdfWaitLockRelease(D->AllocLock);
    if (!NT_SUCCESS(status)) {
        VencFreeAlloc(D, a);
        return status;
    }
    *Info = sizeof(*out);
    return STATUS_SUCCESS;
}

/* A buffer of this file by its handle. AllocLock held. */
static PVENC_ALLOC
VencFind(_In_ PVENC_DEVICE D, _In_ WDFFILEOBJECT Fo, _In_ ULONG Handle)
{
    PLIST_ENTRY e;

    for (e = D->Allocs.Flink; e != &D->Allocs; e = e->Flink) {
        PVENC_ALLOC a = CONTAINING_RECORD(e, VENC_ALLOC, Link);

        if (a->Handle == Handle && a->Owner == Fo)
            return a;
    }
    return NULL;
}

static VOID
GateEnter(_In_ PVENC_DEVICE D)
{
    (VOID)KeWaitForSingleObject(&D->RunGate, Executive, KernelMode, FALSE, NULL);
}

static VOID
GateLeave(_In_ PVENC_DEVICE D)
{
    KeSetEvent(&D->RunGate, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS
VencIoctlFree(_In_ PVENC_DEVICE D, _In_ WDFREQUEST Request)
{
    RKVENC_FREE_IN *in;
    PVENC_ALLOC a;
    NTSTATUS status;

    status = WdfRequestRetrieveInputBuffer(Request, sizeof(*in), (PVOID *)&in, NULL);
    if (!NT_SUCCESS(status))
        return status;
    GateEnter(D);                       /* an encode that uses it finishes first */
    WdfWaitLockAcquire(D->AllocLock, NULL);
    a = VencFind(D, WdfRequestGetFileObject(Request), in->handle);
    if (a)
        RemoveEntryList(&a->Link);
    WdfWaitLockRelease(D->AllocLock);
    GateLeave(D);
    if (!a)
        return STATUS_INVALID_HANDLE;
    VencFreeAlloc(D, a);
    return STATUS_SUCCESS;
}

/* --------------------------------------------------------- interrupts */

/*
 * VEPU510: rkvenc2_read_slice_len(). The core holds at the end of a picture
 * until its slice lengths are read and ENC_ID is 0 again; only then does it
 * raise the done interrupt. The slice interrupt stays up while the FIFO holds
 * something, so it is cleared after that.
 */
static ULONG
VencSlices510(_In_ PVENC_DEVICE D, _In_ ULONG Sta)
{
    ULONG n = Rd(D, V510_REG_ST_SLICE_NUM) & 0x3F, last = Sta & V580_INT_ENC_DONE;

    while (n--)
        last |= Rd(D, V510_REG_ST_SLICE_LEN) & 0x80000000u;
    if (last) {
        Wr(D, V510_REG_ENC_ID, 0);
        KeStallExecutionProcessor(5);
        Sta |= Rd(D, V580_REG_INT_STA) & V580_INT_ENC_DONE;
    }
    Wr(D, V580_REG_INT_CLR, Sta);
    return Sta;
}

BOOLEAN
VencEvtIsr(_In_ WDFINTERRUPT Interrupt, _In_ ULONG MessageID)
{
    PVENC_DEVICE d = GetContext(WdfInterruptGetDevice(Interrupt));
    ULONG sta = Rd(d, V580_REG_INT_STA);

    UNREFERENCED_PARAMETER(MessageID);
    if (!sta)
        return FALSE;
    Wr(d, V580_REG_INT_CLR, sta);
    if (d->Hw->Vepu510) {
        if (d->Hold)
            sta = VencSlices510(d, sta);
    } else {
        Wr(d, V580_REG_INT_STA, 0);
    }
    if (sta & V580_INT_WDG)             /* comes again until the core is reset */
        Wr(d, V580_REG_INT_MSK, V580_INT_WDG);
    d->LastIrq = sta;
    InterlockedIncrement(&d->Interrupts);
    if (d->RunPending)
        d->RunIrq |= sta;
    WdfInterruptQueueDpcForIsr(Interrupt);
    return TRUE;
}

VOID
VencEvtDpc(_In_ WDFINTERRUPT Interrupt, _In_ WDFOBJECT AssociatedObject)
{
    PVENC_DEVICE d = GetContext(WdfInterruptGetDevice(Interrupt));

    UNREFERENCED_PARAMETER(AssociatedObject);
    if ((d->RunIrq & (V580_INT_ENC_DONE | d->Hw->IntError)) && InterlockedExchange(&d->RunPending, 0))
        KeSetEvent(&d->RunDone, IO_VIDEO_INCREMENT, FALSE);
}

/* rk_iommu_irq(): a fault is noted and acknowledged, so that the core is
 * not left stalled; the encode is failed and the core reset. Both
 * instances' interrupts come here, each for its own instance. */
BOOLEAN
VencEvtMmuIsr(_In_ WDFINTERRUPT Interrupt, _In_ ULONG MessageID)
{
    PVENC_DEVICE d = GetContext(WdfInterruptGetDevice(Interrupt));
    ULONG i = Interrupt == d->MmuInterrupt[0] ? 0 : 1;
    ULONG b = MMU_BASE(i), st = Rd(d, b + MMU_INT_STATUS), addr;

    UNREFERENCED_PARAMETER(MessageID);
    if (!st)
        return FALSE;
    addr = Rd(d, b + MMU_PAGE_FAULT_ADDR);
    if (st & MMU_IRQ_FAULT) {
        Wr(d, b + MMU_COMMAND, MMU_CMD_ZAP);
        Wr(d, b + MMU_COMMAND, MMU_CMD_FAULT_DONE);
    }
    Wr(d, b + MMU_INT_CLEAR, st);
    d->LastFault = addr;
    InterlockedIncrement(&d->MmuFaults);
    i = (ULONG)InterlockedIncrement(&d->RunMmuFaults);
    if (i == 1)
        d->RunFaultAddr = addr;
    if (i > FAULTS_PER_RUN)
        Wr(d, b + MMU_INT_MASK, 0);     /* MmuEnable turns it on again */
    WdfInterruptQueueDpcForIsr(Interrupt);
    return TRUE;
}

VOID
VencEvtMmuDpc(_In_ WDFINTERRUPT Interrupt, _In_ WDFOBJECT AssociatedObject)
{
    PVENC_DEVICE d = GetContext(WdfInterruptGetDevice(Interrupt));

    UNREFERENCED_PARAMETER(AssociatedObject);
    if (InterlockedExchange(&d->RunPending, 0))
        KeSetEvent(&d->RunDone, IO_NO_INCREMENT, FALSE);
}

/* ------------------------------------------------------------- encode */

/*
 * The core through the CRU, by the firmware (\_SB.VENC.CRST in Venc.asl of
 * the firmware): bus idle request, resets, release. Its IOMMU is reset with
 * it. 0 when it was reset.
 */
static ULONG
VencCruReset(_In_ PVENC_DEVICE D)
{
    ACPI_EVAL_INPUT_BUFFER_SIMPLE_INTEGER in;
    ACPI_EVAL_OUTPUT_BUFFER out;
    WDF_MEMORY_DESCRIPTOR inDesc, outDesc;
    ULONG_PTR got = 0;
    ULONG result = 0xFFFFFFFFu;
    NTSTATUS status;

    RtlZeroMemory(&in, sizeof(in));
    RtlZeroMemory(&out, sizeof(out));
    in.Signature = ACPI_EVAL_INPUT_BUFFER_SIMPLE_INTEGER_SIGNATURE;
    in.MethodNameAsUlong = (ULONG)'TSRC';           /* "CRST" */
    in.IntegerArgument = 0;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&inDesc, &in, (ULONG)sizeof(in));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, &out, (ULONG)sizeof(out));
    status = WdfIoTargetSendInternalIoctlSynchronously(WdfDeviceGetIoTarget(D->Device), NULL, IOCTL_ACPI_EVAL_METHOD,
                                                       &inDesc, &outDesc, NULL, &got);
    if (NT_SUCCESS(status) && out.Signature == ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE && out.Count >= 1 &&
        out.Argument[0].Type == ACPI_METHOD_ARGUMENT_INTEGER)
        result = out.Argument[0].Argument;
    VENC_LOG("CRST: status 0x%08x, returned 0x%x", status, result);
    return result;
}

/*
 * After any failure: rkvenc_hw_reset(), safe clear and force clear, and
 * then always the CRU reset. The IOMMU is programmed again. When the CRU
 * reset fails the core may still be running, so nothing is started again.
 */
static ULONG
VencStopCore(_In_ PVENC_DEVICE D)
{
    ULONG i, result;

    if (D->Hw->Vepu510) {
        Wr(D, V510_REG_ENC_ID, 0);
        D->WatchdogOff = TRUE;
    }
    Wr(D, V580_REG_INT_MSK, VENC_INT_ALL);
    Wr(D, V580_REG_INT_EN, VENC_INT_ALL);
    Wr(D, V580_REG_ENC_CLR, VENC_CLR_SAFE);
    for (i = 0; i < 100 && !(Rd(D, V580_REG_INT_STA) & V580_INT_SCLR_DONE); i++)
        KeStallExecutionProcessor(1);
    Wr(D, V580_REG_ENC_CLR, VENC_CLR_FORCE);
    KeStallExecutionProcessor(5);
    Wr(D, V580_REG_ENC_CLR, 0);
    Wr(D, V580_REG_INT_CLR, VENC_INT_ALL);
    Wr(D, V580_REG_INT_STA, 0);

    result = VencCruReset(D);
    if (result == 0)
        D->Resets++;
    else {
        D->ResetFailures++;
        D->Stopped = TRUE;
    }
    ExAcquireFastMutex(&D->MmuLock);
    D->MmuLive = MmuEnable(D);
    ExReleaseFastMutex(&D->MmuLock);
    VencFact(D, L"Resets", D->Resets);
    VencFact(D, L"ResetFailures", D->ResetFailures);
    return result;
}

/* H.264 table A-1 or H.265 table A.8, by picture size only, when the caller
 * names no level. */
static UCHAR
VencLevel(_In_ ULONG Width, _In_ ULONG Height, _In_ BOOLEAN Hevc)
{
    ULONG mbs = ((Width + 15) / 16) * ((Height + 15) / 16);

    if (Hevc)
        return Width * Height <= 2228224 ? 41 : Width * Height <= 8912896 ? 51 : 61;
    return mbs <= 8192 ? 40 : mbs <= 22080 ? 50 : mbs <= 36864 ? 51 : 60;
}

static BOOLEAN
VencStreamOk(_In_ PVENC_DEVICE D, _In_ ULONG Profile, _In_ ULONG Level)
{
    if (D->Hw->Vepu510 && Profile == RKVENC_PROFILE_HEVC_MAIN)
        return FALSE;
    return (Profile == V580_PROFILE_BASELINE || Profile == V580_PROFILE_MAIN || Profile == V580_PROFILE_HIGH ||
            Profile == RKVENC_PROFILE_HEVC_MAIN) &&
           (!Level || (Level >= 10 && Level <= 62));
}

/* H.264 high profile: the settings the captures were made with that
 * tools/rkvenctest compares against. Level 0: from the size. */
static VOID
VencStream(_In_ PVENC_DEVICE D, _Out_ VENC_STREAM *Stream, _In_ ULONG Width, _In_ ULONG Height, _In_ ULONG Profile, _In_ ULONG Level)
{
    V580_H264Stream *S = &Stream->u.H264;

    RtlZeroMemory(Stream, sizeof(*Stream));     /* compared with RtlEqualMemory */
    if (Profile == RKVENC_PROFILE_HEVC_MAIN) {
        V580_HevcStream *h = &Stream->u.Hevc265;

        Stream->Hevc = TRUE;
        h->width = Width;
        h->height = Height;
        h->level_idc = Level ? (UCHAR)Level : VencLevel(Width, Height, TRUE);
        h->pic_init_qp = 26;
        h->sao = 1;
        h->tmvp = 1;
        return;
    }
    S->width = Width;
    S->height = Height;
    S->profile_idc = (UCHAR)Profile;
    S->level_idc = Level ? (UCHAR)Level : VencLevel(Width, Height, FALSE);
    if (D->Hw->Vepu510 && S->level_idc < 21)
        S->level_idc = 21;              /* its motion vectors need that (lib/vepu510_h264.h) */
    S->cabac = Profile != V580_PROFILE_BASELINE;
    S->transform_8x8 = Profile == V580_PROFILE_HIGH;
    S->pic_init_qp = 26;
    S->chroma_qp_offset = -6;
    S->log2_max_frame_num = 16;
    S->log2_max_poc_lsb = 16;
}

static ULONG
VencHeaders(_In_ const VENC_STREAM *S, _Out_writes_bytes_(Size) UCHAR *Out, _In_ ULONG Size)
{
    return S->Hevc ? v580_hevc_write_headers(&S->u.Hevc265, Out, Size) :
                     v580_h264_write_headers(&S->u.H264, Out, Size);
}

/* The working buffers for this picture size. RunGate held. */
static NTSTATUS
VencWorking(_In_ PVENC_DEVICE D, _Inout_ PVENC_ALLOC *A, _In_ ULONG Bytes)
{
    if (*A && (*A)->Size >= Bytes)
        return STATUS_SUCCESS;
    VencFreeAlloc(D, *A);
    return VencNewAlloc(D, Bytes, A);
}

/* The register file for one picture into Slot[Slot]; a P picture predicts
 * from the other slot. RunGate held. */
static V580_Result
VencBuildH264(_In_ PVENC_DEVICE D, _In_ PVENC_FILE f, _In_ const VENC_STREAM *s, _In_ const RKVENC_ENCODE_IN *In,
              _In_ PVENC_ALLOC src, _In_ PVENC_ALLOC bs, _In_ ULONG slot, _In_ BOOLEAN idr, _In_ USHORT frameNum,
              _In_ USHORT idrPicId)
{
    V580_H264Picture p;

    RtlZeroMemory(&p, sizeof(p));
    p.luma = src->Iova;
    p.chroma = src->Iova + In->stride * In->height;
    p.luma_stride = p.chroma_stride = In->stride;
    p.recon = f->Slot[slot].Recon->Iova;
    p.thumb = f->Slot[slot].Thumb->Iova;
    if (!idr) {
        p.ref = f->Slot[slot ^ 1].Recon->Iova;
        p.ref_thumb = f->Slot[slot ^ 1].Thumb->Iova;
        p.frame_num = frameNum;
        p.poc_lsb = (USHORT)(2 * frameNum);
    }
    p.bitstream = bs->Iova;
    p.bitstream_size = (ULONG)bs->Size;
    p.idr_pic_id = idrPicId;
    p.src_range = 1;
    p.still_tuning = (In->flags & RKVENC_FLAG_STILL) != 0;
    p.qp = (UCHAR)In->qp;
    if (In->qp_range) {
        p.qp_range = (UCHAR)In->qp_range;
        p.qp_min = (UCHAR)In->qp_min;
        p.qp_max = (UCHAR)In->qp_max;
        p.mb_bits_x16 = v580_h264_mb_bits_x16(In->width, In->height, In->target_bits);
    }
    return D->Hw->Vepu510 ? v510_h264_build(&s->u.H264, &p, D->Image) : v580_h264_build(&s->u.H264, &p, D->Image);
}

static V580_Result
VencBuildHevc(_In_ PVENC_DEVICE D, _In_ PVENC_FILE f, _In_ const VENC_STREAM *s, _In_ const RKVENC_ENCODE_IN *In,
              _In_ PVENC_ALLOC src, _In_ PVENC_ALLOC bs, _In_ ULONG slot, _In_ BOOLEAN idr, _In_ USHORT frameNum)
{
    V580_HevcPicture p;

    RtlZeroMemory(&p, sizeof(p));
    p.luma = src->Iova;
    p.chroma = src->Iova + In->stride * In->height;
    p.luma_stride = p.chroma_stride = In->stride;
    p.recon = f->Slot[slot].Recon->Iova;
    p.thumb = f->Slot[slot].Thumb->Iova;
    if (!idr) {
        p.ref = f->Slot[slot ^ 1].Recon->Iova;
        p.ref_thumb = f->Slot[slot ^ 1].Thumb->Iova;
        p.ref_intra = f->Slot[slot ^ 1].Idr;
        p.poc_lsb = frameNum;
    }
    p.bitstream = bs->Iova;
    p.bitstream_size = (ULONG)bs->Size;
    p.src_range = 1;
    p.adaptive_qp = (In->flags & RKVENC_FLAG_STILL) != 0;
    p.qp = (UCHAR)In->qp;
    if (In->qp_range) {
        p.qp_range = (UCHAR)In->qp_range;
        p.qp_min = (UCHAR)In->qp_min;
        p.qp_max = (UCHAR)In->qp_max;
        p.ctu_bits_x16 = v580_hevc_ctu_bits_x16(In->width, In->height, In->target_bits);
    }
    return v580_hevc_build(&s->u.Hevc265, &p, D->Image);
}

/*
 * VEPU510: the last writes before the start, as rkvenc_run(). With Hold the
 * core waits at the end of a picture (VencSlices510): Rockchip's answer to a
 * core that now and then encodes a picture again and reports it late. Hold 0
 * leaves that out, as Detlev Casanova's driver does.
 */
static VOID
VencStart510(_In_ PVENC_DEVICE D)
{
    if (!D->Hold) {
        Wr(D, V510_REG_HOLD, 0);
        return;
    }
    Wr(D, V510_REG_HOLD, V510_HOLD_VALUE);
    Wr(D, V510_REG_ENC_ID, V510_ENC_ID_HOLD);
    Wr(D, V510_REG_ENC_PIC, D->Image->w[V510_REG_ENC_PIC / 4] | V510_ENC_PIC_SLEN_FIFO);
}

/* The whole encode, RunGate held. Out is filled whatever happens. */
static VOID
VencEncode(_In_ PVENC_DEVICE D, _In_ WDFFILEOBJECT Fo, _In_ const RKVENC_ENCODE_IN *In, _Out_ RKVENC_ENCODE_OUT *Out)
{
    PVENC_FILE f = GetFileContext(Fo);
    const V580_Range *ranges = v580_ranges;
    VENC_STREAM s;
    PVENC_ALLOC src, bs;
    LARGE_INTEGER t0, t1, freq, timeout;
    ULONG r, i, recon, thumb, slot, enable, count = V580_NUM_RANGES;
    ULONG64 luma;
    USHORT frameNum, idrPicId;
    BOOLEAN redo, idr, closing, first, hevc = In->profile_idc == RKVENC_PROFILE_HEVC_MAIN;
    NTSTATUS wait;
    V580_Result built;

    RtlZeroMemory(Out, sizeof(*Out));

    /* 1. What was asked for, against the caller's buffers. */
    WdfWaitLockAcquire(D->AllocLock, NULL);
    closing = f->Closing;               /* its buffers are gone, take no new ones */
    src = VencFind(D, Fo, In->source);
    bs = VencFind(D, Fo, In->bitstream);
    WdfWaitLockRelease(D->AllocLock);   /* RunGate keeps them */
    if (closing || !D->InterruptsConnected || !D->MmuLive || D->Stopped) {
        Out->result = RKVENC_NOT_READY;
        return;
    }
    Out->result = RKVENC_BAD_PARAMETERS;
    /* 0: a size the core does not take */
    recon = hevc ? v580_hevc_recon_size(In->width, In->height) : v580_h264_recon_size(In->width, In->height);
    thumb = hevc ? v580_hevc_thumb_size(In->width, In->height) :
            D->Hw->Vepu510 ? v510_h264_thumb_size(In->width, In->height) : v580_h264_thumb_size(In->width, In->height);
    if (!recon || !thumb || In->stride < In->width || In->stride > 0x8000 || (In->stride & 15)) {
        Out->detail = V580_BAD_SIZE;
        return;
    }
    redo = (In->flags & RKVENC_FLAG_REDO) != 0;
    if ((In->flags & ~(ULONG)RKVENC_FLAG_ALL) || (redo && (In->flags & RKVENC_FLAG_IDR)) ||
        !VencStreamOk(D, In->profile_idc, In->level_idc)) {
        Out->detail = V580_BAD_STREAM;
        return;
    }
    if (In->qp > 51 || In->qp_range > 15 || In->qp_min > 51 || In->qp_max > 51) {
        Out->detail = V580_BAD_QP;
        return;
    }
    luma = (ULONG64)In->stride * In->height;
    if (!src || !bs || src == bs || luma + luma / 2 > src->Size) {
        Out->detail = V580_BAD_BUFFER;
        return;
    }

    /* 2. The stream */
    VencStream(D, &s, In->width, In->height, In->profile_idc, In->level_idc);

    /* 3. IDR or P, and where the reconstruction goes. */
    if (!(In->flags & RKVENC_FLAG_IDR) && (!f->HaveLast || !RtlEqualMemory(&s, &f->Stream, sizeof(s)))) {
        Out->result = RKVENC_NEED_IDR;
        return;
    }
    if (redo) {
        slot = f->Last;                 /* the other one is still what it was predicted from */
        idr = f->Slot[slot].Idr;
        frameNum = f->FrameNum;
        idrPicId = f->IdrPicId;
    } else {
        slot = f->Last ^ 1;
        idr = (In->flags & RKVENC_FLAG_IDR) != 0;
        frameNum = idr ? 0 : (USHORT)(f->FrameNum + 1);
        idrPicId = idr ? (USHORT)(f->IdrPicId + 1) : f->IdrPicId;
    }
    if (!NT_SUCCESS(VencWorking(D, &f->Slot[slot].Recon, recon)) ||
        !NT_SUCCESS(VencWorking(D, &f->Slot[slot].Thumb, thumb))) {
        f->HaveLast = FALSE;
        Out->detail = V580_BAD_BUFFER;
        return;
    }

    /* 4. The register file */
    if (hevc)
        built = VencBuildHevc(D, f, &s, In, src, bs, slot, idr, frameNum);
    else
        built = VencBuildH264(D, f, &s, In, src, bs, slot, idr, frameNum, idrPicId);
    Out->idr = idr;
    if (idr)
        Out->header_bytes = VencHeaders(&s, Out->headers, sizeof(Out->headers));
    if (built != V580_OK || (idr && !Out->header_bytes)) {
        Out->header_bytes = 0;
        Out->detail = built;
        return;                         /* the last picture is untouched */
    }
    f->HaveLast = FALSE;                /* until this one is there */

    /* 5. rkvenc_run() */
    D->Encodes++;
    first = !D->Tried[hevc][!idr];
    if (first) {
        D->Tried[hevc][!idr] = TRUE;
        VencCrumb(D, hevc ? idr ? L"Encode: first HEVC picture, starting" : L"Encode: first HEVC P picture, starting" :
                            idr ? L"Encode: first picture, starting" : L"Encode: first P picture, starting");
    }
    if (hevc) {
        ranges = v580_hevc_ranges;
        count = V580_HEVC_NUM_RANGES;
    } else if (D->Hw->Vepu510) {
        ranges = v510_ranges;
        count = V510_NUM_RANGES;
    }
    enable = V580_INT_ENC_DONE | D->Hw->IntError;
    if (D->Hw->Vepu510) {
        if (D->Hold)
            enable |= V510_INT_SLICE_DONE;
        if (D->WatchdogOff)             /* the wait below still ends */
            enable &= ~(ULONG)V580_INT_WDG;
        D->WatchdogOff = FALSE;
    }
    KeClearEvent(&D->RunDone);
    D->RunIrq = 0;
    D->RunFaultAddr = 0;
    InterlockedExchange(&D->RunMmuFaults, 0);
    if (D->Hw->Vepu510) {
        /* The clear stops this core (seen under Linux). Its IOMMU forgets what it knows
         * before every picture, as under Rockchip's kernel. */
        ExAcquireFastMutex(&D->MmuLock);
        MmuZap(D);
        ExReleaseFastMutex(&D->MmuLock);
    } else {
        Wr(D, V580_REG_ENC_CLR, VENC_CLR_FORCE);
        KeStallExecutionProcessor(5);
        Wr(D, V580_REG_ENC_CLR, 0);
    }
    Wr(D, VENC_REG_DBG_AXIP0_CMD, 2);
    Wr(D, V580_REG_INT_EN, enable);
    Wr(D, V580_REG_INT_MSK, 0);
    Wr(D, V580_REG_INT_CLR, VENC_INT_ALL);
    Wr(D, V580_REG_ENC_WDG, VENC_WDG_100MS);
    for (r = 0; r < count; r++)
        for (i = 0; i < ranges[r].words; i++)
            Wr(D, ranges[r].offset + 4 * i, D->Image->w[ranges[r].offset / 4 + i]);
    /* H.264 after HEVC: nothing of the HEVC picture stays in the core. Its
     * image does not cover these registers. */
    if (!hevc && D->HevcBefore) {
        const V580_Range *only = &v580_hevc_ranges[V580_HEVC_ONLY_RANGE];

        for (i = 0; i < only->words; i++)
            Wr(D, only->offset + 4 * i, 0);
    }
    D->HevcBefore = hevc;
    if (D->Hw->Vepu510)
        VencStart510(D);
    __dsb(_ARM64_BARRIER_SY);           /* the picture is in memory before the core reads it */

    InterlockedExchange(&D->RunPending, 1);
    t0 = KeQueryPerformanceCounter(&freq);
    Wr(D, V580_REG_ENC_STRT, 1u << 8);
    timeout.QuadPart = -10000LL * VENC_TIMEOUT_MS;
    wait = KeWaitForSingleObject(&D->RunDone, Executive, KernelMode, FALSE, &timeout);
    t1 = KeQueryPerformanceCounter(NULL);
    /* the DPC may have taken RunPending just after the wait ended: then
     * the core did finish. RunDone may not be set yet; it must not be after
     * the next encode has cleared it, which would end that one at once with
     * the core still running */
    if (wait == STATUS_TIMEOUT && !InterlockedExchange(&D->RunPending, 0)) {
        KeFlushQueuedDpcs();
        wait = STATUS_SUCCESS;
    }
    __dsb(_ARM64_BARRIER_SY);

    /* 6. What happened */
    Out->elapsed_us = (ULONG)((t1.QuadPart - t0.QuadPart) * 1000000 / freq.QuadPart);
    Out->irq = D->RunIrq;
    Out->slice_bytes = Rd(D, V580_REG_ST_BS_LGTH);
    Out->qp_sum = Rd(D, V580_REG_ST_QP_SUM);
    Out->qp_blocks = hevc ? v580_hevc_qp_blocks(In->width, In->height) :
                            ((In->width + 15) / 16) * ((In->height + 15) / 16);
    if (D->RunMmuFaults) {
        Out->result = RKVENC_MMU_FAULT;
        Out->detail = D->RunFaultAddr;
    } else if (wait == STATUS_TIMEOUT) {
        Out->result = RKVENC_TIMEOUT;
        Out->irq = Rd(D, V580_REG_INT_STA);
    } else if ((Out->irq & D->Hw->IntError) || !(Out->irq & V580_INT_ENC_DONE) || !Out->slice_bytes ||
               Out->slice_bytes > bs->Size) {
        Out->result = RKVENC_HW_ERROR;
    } else {
        Out->result = RKVENC_OK;
    }
    if (Out->result == RKVENC_OK) {
        f->Stream = s;
        f->Last = slot;
        f->Slot[slot].Idr = idr;
        f->FrameNum = frameNum;
        f->IdrPicId = idrPicId;
        f->HaveLast = TRUE;
    } else {
        Out->slice_bytes = 0;
        Out->header_bytes = 0;
        D->Failures++;
        Out->reset = VencStopCore(D);
        KeFlushQueuedDpcs();            /* a late DPC must not complete the next encode */
    }
    if (first || Out->result != RKVENC_OK) {
        VencFact(D, L"LastResult", Out->result);
        VencFact(D, L"LastIrq", Out->irq);
        VencFact(D, L"LastDetail", Out->detail);
        VencCrumb(D, L"Encode: returned");
    }
}

/* ---------------------------------------------------------- requests */

VOID
VencEvtIoInCallerContext(_In_ WDFDEVICE Device, _In_ WDFREQUEST Request)
{
    PVENC_DEVICE d = GetContext(Device);
    WDF_REQUEST_PARAMETERS params;
    ULONG_PTR info = 0;
    NTSTATUS status;

    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(Request, &params);
    if (params.Type == WdfRequestTypeDeviceControl) {
        switch (params.Parameters.DeviceIoControl.IoControlCode) {
        case IOCTL_RKVENC_ALLOC:
            status = VencIoctlAlloc(d, Request, &info);
            WdfRequestCompleteWithInformation(Request, status, info);
            return;
        case IOCTL_RKVENC_FREE:
            WdfRequestComplete(Request, VencIoctlFree(d, Request));
            return;
        default:
            break;
        }
    }
    status = WdfDeviceEnqueueRequest(Device, Request);
    if (!NT_SUCCESS(status))
        WdfRequestComplete(Request, status);
}

VOID
VencEvtIoDeviceControl(_In_ WDFQUEUE Queue, _In_ WDFREQUEST Request, _In_ size_t OutputBufferLength,
                       _In_ size_t InputBufferLength, _In_ ULONG IoControlCode)
{
    PVENC_DEVICE d = GetContext(WdfIoQueueGetDevice(Queue));
    ULONG_PTR info = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    switch (IoControlCode) {
    case IOCTL_RKVENC_GET_INFO: {
        RKVENC_INFO *o;

        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*o), (PVOID *)&o, NULL);
        if (!NT_SUCCESS(status))
            break;
        RtlZeroMemory(o, sizeof(*o));
        o->interface_version = RKVENC_INTERFACE_VERSION;
        o->hw_version = Rd(d, 0);
        o->iommu = d->MmuLive;
        o->mmu_status[0] = MmuStatus(d, 0);
        o->mmu_status[1] = MmuStatus(d, 1);
        o->interrupts = (ULONG)d->Interrupts;
        o->mmu_faults = (ULONG)d->MmuFaults;
        o->last_irq = d->LastIrq;
        o->last_fault = d->LastFault;
        o->encodes = d->Encodes;
        o->failures = d->Failures;
        o->resets = d->Resets;
        o->reset_failures = d->ResetFailures;
        o->stopped = d->Stopped;
        o->pages = d->Pages;
        info = sizeof(*o);
        break;
    }
    case IOCTL_RKVENC_HEADERS: {
        RKVENC_HEADERS_IN *in, copy;
        RKVENC_HEADERS_OUT *out;
        VENC_STREAM s;

        status = WdfRequestRetrieveInputBuffer(Request, sizeof(*in), (PVOID *)&in, NULL);
        if (!NT_SUCCESS(status))
            break;
        copy = *in;                     /* in and out are one buffer */
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*out), (PVOID *)&out, NULL);
        if (!NT_SUCCESS(status))
            break;
        RtlZeroMemory(out, sizeof(*out));
        if (VencStreamOk(d, copy.profile_idc, copy.level_idc)) {
            VencStream(d, &s, copy.width, copy.height, copy.profile_idc, copy.level_idc);
            out->header_bytes = VencHeaders(&s, out->headers, sizeof(out->headers));
        }
        info = sizeof(*out);
        break;
    }
    case IOCTL_RKVENC_ENCODE: {
        RKVENC_ENCODE_IN *in, copy;
        RKVENC_ENCODE_OUT *out;

        status = WdfRequestRetrieveInputBuffer(Request, sizeof(*in), (PVOID *)&in, NULL);
        if (!NT_SUCCESS(status))
            break;
        copy = *in;                     /* in and out are one buffer */
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*out), (PVOID *)&out, NULL);
        if (!NT_SUCCESS(status))
            break;
        GateEnter(d);
        VencEncode(d, WdfRequestGetFileObject(Request), &copy, out);
        GateLeave(d);
        info = sizeof(*out);
        break;
    }
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }
    WdfRequestCompleteWithInformation(Request, status, info);
}

VOID
VencEvtFileCreate(_In_ WDFDEVICE Device, _In_ WDFREQUEST Request, _In_ WDFFILEOBJECT FileObject)
{
    PVENC_DEVICE d = GetContext(Device);
    PVENC_FILE f = GetFileContext(FileObject);
    NTSTATUS status = STATUS_SUCCESS;

    WdfWaitLockAcquire(d->AllocLock, NULL);
    if (d->Files >= VENC_MAX_FILES)
        status = STATUS_TOO_MANY_SESSIONS;
    else {
        d->Files++;
        f->Counted = TRUE;
    }
    WdfWaitLockRelease(d->AllocLock);
    WdfRequestComplete(Request, status);
}

VOID
VencEvtFileCleanup(_In_ WDFFILEOBJECT FileObject)
{
    PVENC_DEVICE d = GetContext(WdfFileObjectGetDevice(FileObject));
    PVENC_FILE f = GetFileContext(FileObject);
    LIST_ENTRY mine;
    PLIST_ENTRY e, next;
    ULONG i;

    if (!f->Counted)
        return;
    InitializeListHead(&mine);
    GateEnter(d);
    WdfWaitLockAcquire(d->AllocLock, NULL);
    f->Closing = TRUE;
    for (e = d->Allocs.Flink; e != &d->Allocs; e = next) {
        PVENC_ALLOC a = CONTAINING_RECORD(e, VENC_ALLOC, Link);

        next = e->Flink;
        if (a->Owner == FileObject) {
            RemoveEntryList(&a->Link);
            InsertTailList(&mine, &a->Link);
        }
    }
    WdfWaitLockRelease(d->AllocLock);
    GateLeave(d);                       /* Closing: no encode touches the slots from here on */

    while (!IsListEmpty(&mine))
        VencFreeAlloc(d, CONTAINING_RECORD(RemoveHeadList(&mine), VENC_ALLOC, Link));
    for (i = 0; i < ARRAYSIZE(f->Slot); i++) {
        VencFreeAlloc(d, f->Slot[i].Recon);
        VencFreeAlloc(d, f->Slot[i].Thumb);
        f->Slot[i].Recon = f->Slot[i].Thumb = NULL;
    }

    WdfWaitLockAcquire(d->AllocLock, NULL);
    d->Files--;
    f->Counted = FALSE;
    WdfWaitLockRelease(d->AllocLock);
}

/* ------------------------------------------------------ device set-up */

NTSTATUS
VencEvtPrepareHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST ResourcesRaw, _In_ WDFCMRESLIST ResourcesTranslated)
{
    PVENC_DEVICE d = GetContext(Device);
    DECLARE_CONST_UNICODE_STRING(holdName, L"Hold");
    ULONG i, hold = 1;
    NTSTATUS status;
    WDFKEY key;

    UNREFERENCED_PARAMETER(ResourcesRaw);
    if (d->Hw->Vepu510 && VencOpenKey(d, &key)) {
        if (!NT_SUCCESS(WdfRegistryQueryULong(key, &holdName, &hold)))
            hold = 1;
        WdfRegistryClose(key);
    }
    d->Hold = (BOOLEAN)(hold != 0);
    if (VencLastTryHung(d)) {
        VencFact(d, L"NotStarted", 1);
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    VencFact(d, L"NotStarted", 0);
    VencCrumb(d, L"PrepareHardware");
    for (i = 0; i < WdfCmResourceListGetCount(ResourcesTranslated); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);

        if (r->Type == CmResourceTypeMemory && !d->Regs) {
            if (r->u.Memory.Length < VENC_REG_BLOCK)
                return STATUS_DEVICE_CONFIGURATION_ERROR;
            d->Regs = (PUCHAR)MmMapIoSpaceEx(r->u.Memory.Start, VENC_REG_BLOCK, PAGE_READWRITE | PAGE_NOCACHE);
            if (!d->Regs)
                return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    if (!d->Regs)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    if (!d->Image) {
        d->Image = (V580_Image *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d->Image), VENC_POOL_TAG);
        if (!d->Image)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = MmuInit(d);
    if (NT_SUCCESS(status) && d->Hw->Vepu510)
        status = MmuPage0(d);
    return status;
}

NTSTATUS
VencEvtReleaseHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST ResourcesTranslated)
{
    PVENC_DEVICE d = GetContext(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);
    if (d->Regs) {
        MmUnmapIoSpace(d->Regs, VENC_REG_BLOCK);
        d->Regs = NULL;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
VencEvtD0Entry(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    PVENC_DEVICE d = GetContext(Device);

    UNREFERENCED_PARAMETER(PreviousState);
    /* With the power domain or a clock off this read is a bus error, a
     * bugcheck, and LastStep is left saying so. */
    VencCrumb(d, L"D0Entry: first register read");
    d->Version = Rd(d, 0);
    VencFact(d, L"Version", d->Version);
    VencFact(d, L"Mmu0Status", MmuStatus(d, 0));
    VencFact(d, L"Mmu1Status", MmuStatus(d, 1));

    Wr(d, V580_REG_INT_MSK, VENC_INT_ALL);
    Wr(d, V580_REG_INT_CLR, VENC_INT_ALL);
    Wr(d, V580_REG_INT_STA, 0);
    VencCrumb(d, L"D0Entry: IOMMU on");
    ExAcquireFastMutex(&d->MmuLock);
    d->MmuLive = MmuEnable(d);
    if (!d->MmuLive)
        MmuDisable(d);
    ExReleaseFastMutex(&d->MmuLock);
    VencFact(d, L"IommuOn", d->MmuLive);
    VencCrumb(d, L"D0Entry: done");
    return STATUS_SUCCESS;
}

NTSTATUS
VencEvtD0EntryPostInterrupts(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    UNREFERENCED_PARAMETER(PreviousState);
    GetContext(Device)->InterruptsConnected = TRUE;
    return STATUS_SUCCESS;
}

/* The queue is power managed: no encode is running here. */
NTSTATUS
VencEvtD0ExitPreInterrupts(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    PVENC_DEVICE d = GetContext(Device);

    UNREFERENCED_PARAMETER(TargetState);
    d->InterruptsConnected = FALSE;
    ExAcquireFastMutex(&d->MmuLock);
    d->MmuLive = FALSE;
    MmuDisable(d);
    ExReleaseFastMutex(&d->MmuLock);
    VencCrumb(d, L"D0Exit");
    return STATUS_SUCCESS;
}

/* After every file object, so after every buffer. */
VOID
VencEvtDeviceCleanup(_In_ WDFOBJECT Object)
{
    PVENC_DEVICE d = GetContext((WDFDEVICE)Object);
    ULONG i;

    for (i = 0; i < PT_COUNT; i++)
        if (d->Pt[i])
            MmFreeContiguousMemory(d->Pt[i]);
    if (d->Dt)
        MmFreeContiguousMemory(d->Dt);
    if (d->Page0)
        MmFreeContiguousMemory(d->Page0);
    if (d->IovaBits)
        ExFreePoolWithTag(d->IovaBits, VENC_POOL_TAG);
    if (d->Image)
        ExFreePoolWithTag(d->Image, VENC_POOL_TAG);
}

/* Which encoder this device is. Not in VencEvtDeviceAdd: the buffer would
 * take its stack over 1 KB. */
static DECLSPEC_NOINLINE NTSTATUS
VencFindHw(_In_ WDFDEVICE Device)
{
    WCHAR ids[RK_SOC_HWID_CHARS];
    ULONG chars = 0;
    NTSTATUS status;
    int hid;

    status = RkSocQueryHardwareIds(WdfDeviceWdmGetPhysicalDevice(Device), ids, &chars);
    if (!NT_SUCCESS(status))
        return status;
    hid = RkSocMatchHid((const RK_SOC_WCHAR *)ids, chars, VencHids, ARRAYSIZE(VencHids));
    if (hid < 0)
        return STATUS_NOT_SUPPORTED;
    GetContext(Device)->Hw = &VencHw[hid];
    return STATUS_SUCCESS;
}

NTSTATUS
VencEvtDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    DECLARE_CONST_UNICODE_STRING(name, L"\\Device\\RKVENC");
    DECLARE_CONST_UNICODE_STRING(link, RKVENC_DOS_NAME);
    DECLARE_CONST_UNICODE_STRING(sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    /*
     * UserAccess in the device's hardware key, 0 when it is not there:
     *   1  programs that run as a normal user may encode
     *   2  so may packaged apps and sandboxed processes: restricted code
     *      (RC), all application packages (AC), low integrity
     */
    DECLARE_CONST_UNICODE_STRING(sddl_users, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;WD)");
    DECLARE_CONST_UNICODE_STRING(sddl_low,
        L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;WD)(A;;GRGW;;;RC)(A;;GRGW;;;AC)S:(ML;;NW;;;LW)");
    DECLARE_CONST_UNICODE_STRING(accessName, L"UserAccess");
    PCUNICODE_STRING access = &sddl;
    ULONG userAccess = 0;
    WDFKEY key;
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_FILEOBJECT_CONFIG file;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_INTERRUPT_CONFIG irq;
    WDF_IO_QUEUE_CONFIG queue;
    WDFDEVICE device;
    PVENC_DEVICE d;
    NTSTATUS status;
    ULONG i;

    UNREFERENCED_PARAMETER(Driver);
    if (NT_SUCCESS(WdfFdoInitOpenRegistryKey(DeviceInit, PLUGPLAY_REGKEY_DEVICE, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES,
                                             &key))) {
        if (!NT_SUCCESS(WdfRegistryQueryULong(key, &accessName, &userAccess)))
            userAccess = 0;
        WdfRegistryClose(key);
    }
    if (userAccess == 1)
        access = &sddl_users;
    else if (userAccess == 2)
        access = &sddl_low;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = VencEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = VencEvtReleaseHardware;
    pnp.EvtDeviceD0Entry = VencEvtD0Entry;
    pnp.EvtDeviceD0EntryPostInterruptsEnabled = VencEvtD0EntryPostInterrupts;
    pnp.EvtDeviceD0ExitPreInterruptsDisabled = VencEvtD0ExitPreInterrupts;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_FILEOBJECT_CONFIG_INIT(&file, VencEvtFileCreate, WDF_NO_EVENT_CALLBACK, VencEvtFileCleanup);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, VENC_FILE);
    WdfDeviceInitSetFileObjectConfig(DeviceInit, &file, &attr);
    WdfDeviceInitSetIoInCallerContextCallback(DeviceInit, VencEvtIoInCallerContext);
    status = WdfDeviceInitAssignName(DeviceInit, &name);
    if (NT_SUCCESS(status))
        status = WdfDeviceInitAssignSDDLString(DeviceInit, access);
    if (!NT_SUCCESS(status))
        return status;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, VENC_DEVICE);
    attr.EvtCleanupCallback = VencEvtDeviceCleanup;
    status = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(status))
        return status;
    d = GetContext(device);
    d->Device = device;
    status = VencFindHw(device);
    if (!NT_SUCCESS(status))
        return status;
    InitializeListHead(&d->Allocs);
    KeInitializeEvent(&d->RunDone, NotificationEvent, FALSE);
    KeInitializeEvent(&d->RunGate, SynchronizationEvent, TRUE);
    ExInitializeFastMutex(&d->MmuLock);
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    status = WdfWaitLockCreate(&attr, &d->AllocLock);
    if (!NT_SUCCESS(status))
        return status;

    /* interrupts take the resources in creation order: the core, then its
     * IOMMU instances (Venc.asl) */
    WDF_INTERRUPT_CONFIG_INIT(&irq, VencEvtIsr, VencEvtDpc);
    status = WdfInterruptCreate(device, &irq, WDF_NO_OBJECT_ATTRIBUTES, &d->Interrupt);
    for (i = 0; i < d->Hw->Mmus && NT_SUCCESS(status); i++) {
        WDF_INTERRUPT_CONFIG_INIT(&irq, VencEvtMmuIsr, VencEvtMmuDpc);
        status = WdfInterruptCreate(device, &irq, WDF_NO_OBJECT_ATTRIBUTES, &d->MmuInterrupt[i]);
    }
    if (!NT_SUCCESS(status))
        return status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue, WdfIoQueueDispatchSequential);
    queue.EvtIoDeviceControl = VencEvtIoDeviceControl;
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ExecutionLevel = WdfExecutionLevelPassive;     /* an encode waits */
    status = WdfIoQueueCreate(device, &queue, &attr, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status))
        return status;
    return WdfDeviceCreateSymbolicLink(device, &link);
}

/* Not called when DriverEntry fails. */
VOID
VencEvtDriverUnload(_In_ WDFDRIVER Driver)
{
    UNREFERENCED_PARAMETER(Driver);
    (VOID)PsSetCreateProcessNotifyRoutine(VencProcessNotify, TRUE);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;

    InitializeListHead(&Maps);
    WDF_DRIVER_CONFIG_INIT(&config, VencEvtDeviceAdd);
    config.EvtDriverUnload = VencEvtDriverUnload;
    status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
    if (NT_SUCCESS(status))
        status = WdfWaitLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &MapLock);
    if (NT_SUCCESS(status))
        status = PsSetCreateProcessNotifyRoutine(VencProcessNotify, FALSE);
    return status;
}
