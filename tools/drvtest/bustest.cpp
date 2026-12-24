/*
 * bustest.cpp - rk3xi2sbus/fdo.cpp as it is: the audio block's interrupt is
 * masked on every way out of D0 while it is still connected, and an
 * interrupt that has no owner does not come back for ever.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "definitions.h"        /* audiostub */

/* the rest of KMDF that fdo.cpp names; none of it runs but the callbacks */
#undef WDF_DECLARE_CONTEXT_TYPE_WITH_NAME
#undef WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE
#define WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(type, fn) type *fn(WDFDEVICE d);
#define WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(a, type) memset(a, 0, sizeof(*(a)))
typedef struct stub_int *WDFINTERRUPT;
typedef struct stub_any *WDFOBJECT, *WDFCMRESLIST, *WDFCHILDLIST, *PWDFDEVICE_INIT;
typedef int WDF_POWER_DEVICE_STATE;
enum { PowerDeviceState3Final = 5 };
typedef NTSTATUS EVT_WDF_DEVICE_PREPARE_HARDWARE(WDFDEVICE, WDFCMRESLIST, WDFCMRESLIST);
typedef NTSTATUS EVT_WDF_DEVICE_RELEASE_HARDWARE(WDFDEVICE, WDFCMRESLIST);
typedef NTSTATUS EVT_WDF_DEVICE_D0_ENTRY(WDFDEVICE, WDF_POWER_DEVICE_STATE);
typedef EVT_WDF_DEVICE_D0_ENTRY EVT_WDF_DEVICE_D0_EXIT, EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED;
typedef NTSTATUS EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT(WDFDEVICE);
typedef struct {
    EVT_WDF_DEVICE_PREPARE_HARDWARE *EvtDevicePrepareHardware;
    EVT_WDF_DEVICE_RELEASE_HARDWARE *EvtDeviceReleaseHardware;
    EVT_WDF_DEVICE_D0_ENTRY *EvtDeviceD0Entry;
    EVT_WDF_DEVICE_D0_EXIT *EvtDeviceD0Exit, *EvtDeviceD0ExitPreInterruptsDisabled;
    EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT *EvtDeviceSelfManagedIoInit;
} WDF_PNPPOWER_EVENT_CALLBACKS;
typedef BOOLEAN stub_isr(WDFINTERRUPT, ULONG);
static WDF_PNPPOWER_EVENT_CALLBACKS callbacks;
static stub_isr *isr;
#define WDF_PNPPOWER_EVENT_CALLBACKS_INIT(c) memset(c, 0, sizeof(*(c)))
#define WdfDeviceInitSetPnpPowerEventCallbacks(d, c) ((void)(d), callbacks = *(c))
typedef struct { int a; } WDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER, *PWDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER;
typedef struct { PVOID EvtChildListIdentificationDescriptionDuplicate, EvtChildListIdentificationDescriptionCompare,
    EvtChildListIdentificationDescriptionCleanup; } WDF_CHILD_LIST_CONFIG;
#define WDF_CHILD_LIST_CONFIG_INIT(c, s, f) ((void)(c), (void)(s), (void)(f))
#define WdfFdoInitSetDefaultChildListConfig(d, c, a) ((void)(d), (void)(c))
#define WDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER_INIT(h, s) ((void)(h), (void)(s))
#define WdfFdoGetDefaultChildList(d) ((void)(d), (WDFCHILDLIST)NULL)
#define WdfChildListBeginScan(l) ((void)(l))
#define WdfChildListEndScan(l) ((void)(l))
#define WdfChildListAddOrUpdateChildDescriptionAsPresent(l, h, a) ((void)(l), (void)(h), STATUS_SUCCESS)
#define WdfDeviceCreate(i, a, d) ((void)(i), (void)(a), *(d) = (WDFDEVICE)&context, STATUS_SUCCESS)
enum { IdleCannotWakeFromS0, SystemManagedIdleTimeoutWithHint, IdleDoNotAllowUserControl, WdfFalse };
typedef struct { int IdleTimeoutType, IdleTimeout, UserControlOfIdleSettings; } WDF_DEVICE_POWER_POLICY_IDLE_SETTINGS;
#define WDF_DEVICE_POWER_POLICY_IDLE_SETTINGS_INIT(s, c) ((void)(s), (void)(c))
#define WdfDeviceAssignS0IdleSettings(d, s) ((void)(d), (void)(s))
typedef struct { int NotDisableable; } WDF_DEVICE_STATE;
#define WDF_DEVICE_STATE_INIT(s) ((void)(s))
#define WdfDeviceSetDeviceState(d, s) ((void)(d), (void)(s))
typedef struct { int a; } WDF_INTERRUPT_CONFIG;
#define WDF_INTERRUPT_CONFIG_INIT(c, i, d) ((void)(c), isr = (i), (void)(d))
#define WdfInterruptCreate(d, c, a, i) ((void)(d), (void)(c), (void)(i), STATUS_SUCCESS)
#define WdfInterruptGetDevice(i) ((void)(i), (WDFDEVICE)&context)
typedef struct { int Type; struct { struct { PHYSICAL_ADDRESS Start; ULONG Length; } Memory; } u; } *PCM_PARTIAL_RESOURCE_DESCRIPTOR;
enum { CmResourceTypeMemory = 3 };
#define WdfCmResourceListGetCount(l) ((void)(l), 1u)
PCM_PARTIAL_RESOURCE_DESCRIPTOR WdfCmResourceListGetDescriptor(WDFCMRESLIST, ULONG);
#define MmMapIoSpace(a, n, c) ((void)(a), (void)(n), mapped = 1, (PVOID)regs)
#define MmUnmapIoSpace(a, n) ((void)(a), (void)(n), mapped = 0)
static uint32_t regs[0x1000 / 4];
static int mapped;

#define _RKI2SBUS_H_                    /* driver.h: not this time */
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225)
#define RKI2SBUS_POOL_TAG 0
#define RKI2SBusPrint(...) ((void)0)
#include "../../drivers/audio/rk3xi2sbus/fdo.h"
#undef min
struct PDO_IDENTIFICATION_DESCRIPTION { WDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER Header; PFDO_CONTEXT FdoContext;
                                        struct { BOOLEAN IsDSP; } CodecIds; };
#define Bus_EvtDeviceListCreatePdo NULL
#define Bus_EvtChildListIdentificationDescriptionDuplicate NULL
#define Bus_EvtChildListIdentificationDescriptionCompare NULL
#define Bus_EvtChildListIdentificationDescriptionCleanup NULL
static FDO_CONTEXT context;
#include "../../drivers/audio/rk3xi2sbus/fdo.cpp"

PFDO_CONTEXT Fdo_GetContext(WDFDEVICE) { return &context; }
PCM_PARTIAL_RESOURCE_DESCRIPTOR WdfCmResourceListGetDescriptor(WDFCMRESLIST, ULONG)
{
    static __typeof__(*(PCM_PARTIAL_RESOURCE_DESCRIPTOR)0) d;
    d.Type = CmResourceTypeMemory; d.u.Memory.Length = sizeof(regs);
    return &d;
}
static int use_sai;
NTSTATUS GetRKTplg(WDFDEVICE, RK_TPLG *t) { t->magic = RKTPLG_MAGIC; t->length = sizeof(*t); t->sai = use_sai; return STATUS_SUCCESS; }

static int failures;
static unsigned long checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: ", __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

int stub_irql, stub_locks;
static uint32_t pending;
uint32_t stub_read(const volatile void *a) { return regs[(const volatile uint32_t *)a - regs]; }
void stub_write(volatile void *a, uint32_t v)
{
    CHECK(mapped, "a write to registers that are unmapped");
    /* INTCR of either block: 18 clears 17's cause, 2 clears 1's */
    if (v & 1u << 18) pending &= ~(1u << 17);
    if (v & 1u << 2) pending &= ~(1u << 1);
    regs[(volatile uint32_t *)a - regs] = v & ~(1u << 18 | 1u << 2);
}
static int served;
static BOOL owner(PVOID) { served++; pending = 0; return TRUE; }

int main(void)
{
    for (use_sai = 0; use_sai < 2; use_sai++) {
        uint32_t *intcr = &regs[(use_sai ? 0x28 : 0x14) / 4];
        const uint32_t on = 1u << 17 | 1u << 1;
        PWDFDEVICE_INIT init = NULL;
        int turns;

        memset(&context, 0, sizeof(context));
        memset(regs, 0, sizeof(regs));
        CHECK(Fdo_Create(init) == STATUS_SUCCESS, "create");
        CHECK(callbacks.EvtDevicePrepareHardware((WDFDEVICE)&context, NULL, NULL) == STATUS_SUCCESS, "prepare");

        /* with an owner the interrupt is the owner's */
        *intcr = on; pending = on; served = 0;
        context.dspInterruptCallback = owner;
        CHECK(isr(NULL, 0) && served == 1 && *intcr == on, "sai %d: owner", use_sai);

        /* without one: how often does the line fire? */
        context.dspInterruptCallback = NULL;
        pending = on;
        for (turns = 0; turns < 1000 && (pending & *intcr); turns++) isr(NULL, 0);
        CHECK(turns == 1, "sai %d: an interrupt without an owner came %d times", use_sai, turns);

        /* the way out of D0 with a stream's interrupts still on */
        *intcr = on; pending = on;
        if (callbacks.EvtDeviceD0ExitPreInterruptsDisabled)
            callbacks.EvtDeviceD0ExitPreInterruptsDisabled((WDFDEVICE)&context, PowerDeviceState3Final);
        CHECK((*intcr & on) == 0 && pending == 0, "sai %d: disconnected with INTCR %x, pending %x", use_sai, *intcr, pending);
        callbacks.EvtDeviceD0Exit((WDFDEVICE)&context, PowerDeviceState3Final);
        callbacks.EvtDeviceReleaseHardware((WDFDEVICE)&context, NULL);
        CHECK(!mapped, "still mapped");
        isr(NULL, 0);                   /* touches nothing: stub_write would say so */
    }
    printf("bustest: %lu checks, %d failed\n", checks, failures);
    return failures != 0;
}
