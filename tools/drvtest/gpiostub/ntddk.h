/*
 * ntddk.h - just enough of the WDK, KMDF and GpioClx for rk3xgpio.c to
 * build on the host. gpioclx.h and wdf.h here are empty.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef GPIOSTUB_NTDDK_H
#define GPIOSTUB_NTDDK_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define _In_
#define _In_opt_
#define _Out_
#define _Out_opt_
#define _Inout_
#define _Must_inspect_result_
#define _IRQL_requires_(x)
#define _IRQL_requires_same_
#define __pragma(x)
typedef void VOID, *PVOID, *WDFDRIVER, *WDFDEVICE, *WDFCMRESLIST, *PWDFDEVICE_INIT, *PDRIVER_OBJECT, *PUNICODE_STRING;
typedef unsigned char BOOLEAN, UCHAR, *PUCHAR;
typedef char CHAR;
typedef uint8_t UINT8;
typedef uint16_t USHORT, PIN_NUMBER, *PPIN_NUMBER;
typedef uint32_t UINT32, ULONG, BANK_ID;
typedef uint64_t ULONG64, ULONGLONG;
typedef int32_t NTSTATUS;
typedef union { int64_t QuadPart; } LARGE_INTEGER;
#define TRUE 1
#define FALSE 0
#define PAGED_CODE() ((void)0)
#define NT_ASSERT(x) ((void)0)
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS          ((NTSTATUS)0)
#define STATUS_UNSUCCESSFUL     ((NTSTATUS)0xC0000001)
#define STATUS_NOT_SUPPORTED    ((NTSTATUS)0xC00000BB)
#define RtlZeroMemory(d, n) memset(d, 0, n)
#define PAGE_NOCACHE 0x200
#define PAGE_READWRITE 4
PVOID MmMapIoSpaceEx(LARGE_INTEGER a, size_t n, ULONG p);
#define MmUnmapIoSpace(a, n) ((void)(a), (void)(n))
uint32_t stub_read(const volatile void *a);
void stub_write(volatile void *a, uint32_t v);
#define READ_REGISTER_NOFENCE_ULONG(a) stub_read(a)
#define WRITE_REGISTER_NOFENCE_ULONG(a, v) stub_write(a, v)

/* KMDF */
typedef NTSTATUS DRIVER_INITIALIZE(PDRIVER_OBJECT, PUNICODE_STRING);
typedef VOID EVT_WDF_DRIVER_UNLOAD(WDFDRIVER);
typedef NTSTATUS EVT_WDF_DRIVER_DEVICE_ADD(WDFDRIVER, PWDFDEVICE_INIT);
typedef struct { EVT_WDF_DRIVER_UNLOAD *EvtDriverUnload; } WDF_DRIVER_CONFIG;
typedef struct { int a; } WDF_OBJECT_ATTRIBUTES;
typedef int WDF_POWER_DEVICE_STATE;
#define WDF_DRIVER_CONFIG_INIT(c, a) ((void)(c), (void)(a))
#define WDF_NO_OBJECT_ATTRIBUTES NULL
#define WdfDriverCreate(a, b, c, d, e) ((void)(a), (void)(b), *(e) = NULL, STATUS_SUCCESS)
#define WdfDeviceCreate(a, b, c) ((void)(a), (void)(b), *(c) = NULL, STATUS_SUCCESS)
#define WDF_ABS_TIMEOUT_IN_SEC(s) ((ULONGLONG)(s) * 10000000)
typedef struct { int Type; struct { struct { LARGE_INTEGER Start; ULONG Length; } Memory; } u; } *PCM_PARTIAL_RESOURCE_DESCRIPTOR;
enum { CmResourceTypeMemory, CmResourceTypeInterrupt };
ULONG WdfCmResourceListGetCount(WDFCMRESLIST l);
PCM_PARTIAL_RESOURCE_DESCRIPTOR WdfCmResourceListGetDescriptor(WDFCMRESLIST l, ULONG i);

/* GpioClx: the fields rk3xgpio.c uses, under Microsoft's names */
typedef struct { int Version; size_t Size, ControllerContextSize;
    PVOID CLIENT_PrepareController, CLIENT_QueryControllerBasicInformation, CLIENT_QuerySetControllerInformation,
        CLIENT_StartController, CLIENT_StopController, CLIENT_ReleaseController, CLIENT_DisableInterrupt,
        CLIENT_EnableInterrupt, CLIENT_MaskInterrupts, CLIENT_UnmaskInterrupt, CLIENT_ReconfigureInterrupt,
        CLIENT_ClearActiveInterrupts, CLIENT_QueryActiveInterrupts, CLIENT_QueryEnabledInterrupts,
        CLIENT_ConnectIoPins, CLIENT_DisconnectIoPins, CLIENT_ReadGpioPinsUsingMask, CLIENT_WriteGpioPinsUsingMask,
        CLIENT_SaveBankHardwareContext, CLIENT_RestoreBankHardwareContext; } GPIO_CLIENT_REGISTRATION_PACKET;
#define GPIO_CLIENT_VERSION 1
#define GPIO_CONTROLLER_BASIC_INFORMATION_VERSION 1
#define GPIO_BANK_POWER_INFORMATION_OUTPUT_VERSION 1
#define GPIO_CLX_RegisterClient(a, b, c) ((void)(a), (void)(b), (void)(c), STATUS_SUCCESS)
#define GPIO_CLX_UnregisterClient(a) ((void)(a), STATUS_SUCCESS)
#define GPIO_CLX_ProcessAddDevicePreDeviceCreate(a, b, c) ((void)(a), (void)(b), (void)(c), STATUS_SUCCESS)
#define GPIO_CLX_ProcessAddDevicePostDeviceCreate(a, b) ((void)(a), (void)(b), STATUS_SUCCESS)
#define GPIO_CLX_AcquireInterruptLock(c, b) ((void)(c), (void)(b))
#define GPIO_CLX_ReleaseInterruptLock(c, b) ((void)(c), (void)(b))
typedef struct { int Version; size_t Size; USHORT TotalPins, NumberOfPinsPerBank;
    struct { unsigned MemoryMappedController : 1, IndependentIoHwSupported : 1, ActiveInterruptsAutoClearOnRead : 1,
        FormatIoRequestsAsMasks : 1, DeviceIdlePowerMgmtSupported : 1, BankIdlePowerMgmtSupported : 1,
        EmulateActiveBoth : 1; } Flags; } *PCLIENT_CONTROLLER_BASIC_INFORMATION, CLIENT_CONTROLLER_BASIC_INFORMATION;
typedef struct { ULONGLONG TransitionLatency, ResidencyRequirement; ULONG NominalPower; } *PPO_FX_COMPONENT_IDLE_STATE,
    PO_FX_COMPONENT_IDLE_STATE;
typedef struct { int RequestType; } *PCLIENT_CONTROLLER_QUERY_SET_INFORMATION_INPUT;
enum { QueryBankPowerInformation };
typedef struct { int Version; size_t Size; struct { BOOLEAN F1StateSupported; PO_FX_COMPONENT_IDLE_STATE F1IdleStateParameters; }
    BankPowerInformation; } *PCLIENT_CONTROLLER_QUERY_SET_INFORMATION_OUTPUT, CLIENT_CONTROLLER_QUERY_SET_INFORMATION_OUTPUT;
typedef enum { LevelSensitive, Latched } KINTERRUPT_MODE;
typedef enum { InterruptActiveHigh = 1, InterruptActiveLow, InterruptActiveBoth } KINTERRUPT_POLARITY;
typedef enum { ConnectModeInvalid, ConnectModeInput, ConnectModeOutput } GPIO_CONNECT_IO_PINS_MODE;
typedef struct { BANK_ID BankId; PIN_NUMBER PinNumber; KINTERRUPT_MODE InterruptMode; KINTERRUPT_POLARITY Polarity; }
    GPIO_ENABLE_INTERRUPT_PARAMETERS, *PGPIO_ENABLE_INTERRUPT_PARAMETERS, *PGPIO_DISABLE_INTERRUPT_PARAMETERS,
    *PGPIO_RECONFIGURE_INTERRUPTS_PARAMETERS;
typedef struct { BANK_ID BankId; ULONG64 PinMask, FailedMask; } *PGPIO_MASK_INTERRUPT_PARAMETERS;
typedef struct { BANK_ID BankId; ULONG64 EnabledMask, ActiveMask; } *PGPIO_QUERY_ACTIVE_INTERRUPTS_PARAMETERS,
    *PGPIO_QUERY_ENABLED_INTERRUPTS_PARAMETERS;
typedef struct { BANK_ID BankId; ULONG64 ClearActiveMask, FailedClearMask; } *PGPIO_CLEAR_ACTIVE_INTERRUPTS_PARAMETERS;
typedef struct { BANK_ID BankId; PPIN_NUMBER PinNumberTable; USHORT PinCount; GPIO_CONNECT_IO_PINS_MODE ConnectMode; }
    GPIO_CONNECT_IO_PINS_PARAMETERS, *PGPIO_CONNECT_IO_PINS_PARAMETERS;
typedef struct { BANK_ID BankId; PPIN_NUMBER PinNumberTable; USHORT PinCount; GPIO_CONNECT_IO_PINS_MODE DisconnectMode;
    struct { unsigned PreserveConfiguration : 1; } DisconnectFlags; }
    GPIO_DISCONNECT_IO_PINS_PARAMETERS, *PGPIO_DISCONNECT_IO_PINS_PARAMETERS;
typedef struct { BANK_ID BankId; ULONG64 *PinValues; struct { unsigned WriteConfiguredPins : 1; } Flags; }
    GPIO_READ_PINS_MASK_PARAMETERS, *PGPIO_READ_PINS_MASK_PARAMETERS;
typedef struct { BANK_ID BankId; ULONG64 SetMask, ClearMask; } GPIO_WRITE_PINS_MASK_PARAMETERS, *PGPIO_WRITE_PINS_MASK_PARAMETERS;
typedef struct { BANK_ID BankId; int State; } GPIO_SAVE_RESTORE_BANK_HARDWARE_CONTEXT_PARAMETERS,
    *PGPIO_SAVE_RESTORE_BANK_HARDWARE_CONTEXT_PARAMETERS;
typedef NTSTATUS GPIO_CLIENT_PREPARE_CONTROLLER(WDFDEVICE, PVOID, WDFCMRESLIST, WDFCMRESLIST);
typedef NTSTATUS GPIO_CLIENT_RELEASE_CONTROLLER(WDFDEVICE, PVOID);
typedef NTSTATUS GPIO_CLIENT_QUERY_CONTROLLER_BASIC_INFORMATION(PVOID, PCLIENT_CONTROLLER_BASIC_INFORMATION);
typedef NTSTATUS GPIO_CLIENT_QUERY_SET_CONTROLLER_INFORMATION(PVOID, PCLIENT_CONTROLLER_QUERY_SET_INFORMATION_INPUT,
    PCLIENT_CONTROLLER_QUERY_SET_INFORMATION_OUTPUT);
typedef NTSTATUS GPIO_CLIENT_START_CONTROLLER(PVOID, BOOLEAN, WDF_POWER_DEVICE_STATE);
typedef NTSTATUS GPIO_CLIENT_STOP_CONTROLLER(PVOID, BOOLEAN, WDF_POWER_DEVICE_STATE);
typedef NTSTATUS GPIO_CLIENT_ENABLE_INTERRUPT(PVOID, PGPIO_ENABLE_INTERRUPT_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_DISABLE_INTERRUPT(PVOID, PGPIO_DISABLE_INTERRUPT_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_MASK_INTERRUPTS(PVOID, PGPIO_MASK_INTERRUPT_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_UNMASK_INTERRUPT(PVOID, PGPIO_ENABLE_INTERRUPT_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_RECONFIGURE_INTERRUPT(PVOID, PGPIO_RECONFIGURE_INTERRUPTS_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_QUERY_ACTIVE_INTERRUPTS(PVOID, PGPIO_QUERY_ACTIVE_INTERRUPTS_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_CLEAR_ACTIVE_INTERRUPTS(PVOID, PGPIO_CLEAR_ACTIVE_INTERRUPTS_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_QUERY_ENABLED_INTERRUPTS(PVOID, PGPIO_QUERY_ENABLED_INTERRUPTS_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_CONNECT_IO_PINS(PVOID, PGPIO_CONNECT_IO_PINS_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_DISCONNECT_IO_PINS(PVOID, PGPIO_DISCONNECT_IO_PINS_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_READ_PINS_MASK(PVOID, PGPIO_READ_PINS_MASK_PARAMETERS);
typedef NTSTATUS GPIO_CLIENT_WRITE_PINS_MASK(PVOID, PGPIO_WRITE_PINS_MASK_PARAMETERS);
typedef VOID GPIO_CLIENT_SAVE_BANK_HARDWARE_CONTEXT(PVOID, PGPIO_SAVE_RESTORE_BANK_HARDWARE_CONTEXT_PARAMETERS);
typedef VOID GPIO_CLIENT_RESTORE_BANK_HARDWARE_CONTEXT(PVOID, PGPIO_SAVE_RESTORE_BANK_HARDWARE_CONTEXT_PARAMETERS);

#endif
