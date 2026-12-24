/*
 * ntddk.h - just enough of the WDK, KMDF and SerCx2 for rk3xuart's uart.c
 * to build on the host. The other headers here are empty.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef UARTSTUB_NTDDK_H
#define UARTSTUB_NTDDK_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define _In_
#define _Out_
#define _Use_decl_annotations_
#define __forceinline inline
typedef void VOID, *PVOID, *WDFDEVICE, *WDFINTERRUPT, *WDFTIMER, *WDFOBJECT, *WDFREQUEST,
    *SERCX2PIORECEIVE, *SERCX2PIOTRANSMIT;
typedef unsigned char BOOLEAN, UCHAR, *PUCHAR;
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG;
typedef int32_t NTSTATUS;
typedef size_t SIZE_T;
typedef uint16_t WCHAR;
typedef struct { int64_t QuadPart; } PHYSICAL_ADDRESS;
#define TRUE 1
#define FALSE 0
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define STATUS_SUCCESS              ((NTSTATUS)0)
#define STATUS_INVALID_PARAMETER    ((NTSTATUS)0xC000000D)
#define DbgPrintEx(...) ((void)0)
uint32_t stub_read(const volatile void *a);
void stub_write(volatile void *a, uint32_t v);
#define READ_REGISTER_ULONG(a) stub_read(a)
#define WRITE_REGISTER_ULONG(a, v) stub_write(a, v)
#define KeStallExecutionProcessor(us) ((void)(us))

#define WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(type, fn) type *fn(PVOID o);
#define WdfInterruptAcquireLock(i) ((void)(i))
#define WdfInterruptReleaseLock(i) ((void)(i))
#define WdfInterruptGetDevice(i) (i)
#define WdfInterruptQueueDpcForIsr(i) ((void)(i))
#define WdfTimerGetParentObject(t) (t)
#define WdfTimerStart(t, d) ((void)(t))
#define WdfTimerStop(t, w) ((void)(t), FALSE)
#define WDF_REL_TIMEOUT_IN_MS(m) (m)
typedef BOOLEAN EVT_WDF_INTERRUPT_ISR(WDFINTERRUPT, ULONG);
typedef VOID EVT_WDF_INTERRUPT_DPC(WDFINTERRUPT, WDFOBJECT);
typedef VOID EVT_WDF_TIMER(WDFTIMER);

typedef ULONG EVT_SERCX2_PIO_RECEIVE_READ_BUFFER(SERCX2PIORECEIVE, PUCHAR, ULONG);
typedef VOID EVT_SERCX2_PIO_RECEIVE_ENABLE_READY_NOTIFICATION(SERCX2PIORECEIVE);
typedef BOOLEAN EVT_SERCX2_PIO_RECEIVE_CANCEL_READY_NOTIFICATION(SERCX2PIORECEIVE);
typedef ULONG EVT_SERCX2_PIO_TRANSMIT_WRITE_BUFFER(SERCX2PIOTRANSMIT, PUCHAR, ULONG);
typedef VOID EVT_SERCX2_PIO_TRANSMIT_ENABLE_READY_NOTIFICATION(SERCX2PIOTRANSMIT);
typedef BOOLEAN EVT_SERCX2_PIO_TRANSMIT_CANCEL_READY_NOTIFICATION(SERCX2PIOTRANSMIT);
typedef VOID EVT_SERCX2_PIO_TRANSMIT_DRAIN_FIFO(SERCX2PIOTRANSMIT);
typedef BOOLEAN EVT_SERCX2_PIO_TRANSMIT_CANCEL_DRAIN_FIFO(SERCX2PIOTRANSMIT);
typedef VOID EVT_SERCX2_PIO_TRANSMIT_PURGE_FIFO(SERCX2PIOTRANSMIT, ULONG);
typedef NTSTATUS EVT_SERCX2_CONTROL(WDFDEVICE, WDFREQUEST, size_t, size_t, ULONG);
typedef NTSTATUS EVT_SERCX2_APPLY_CONFIG(WDFDEVICE, PVOID);
typedef VOID EVT_SERCX2_PURGE_FIFOS(WDFDEVICE, BOOLEAN, BOOLEAN);
typedef VOID EVT_SERCX2_SET_WAIT_MASK(WDFDEVICE, WDFREQUEST, ULONG);
typedef NTSTATUS EVT_SERCX2_FILEOPEN(WDFDEVICE);
typedef VOID EVT_SERCX2_FILECLOSE(WDFDEVICE);
#define SerCx2PioReceiveReady(p) ((void)(p))
#define SerCx2PioTransmitReady(p) ((void)(p))
#define SerCx2CompleteWait(d, e) ((void)(d), (void)(e))
#define SerCx2PioTransmitDrainFifoComplete(p) ((void)(p))
#define SerCx2PioTransmitPurgeFifoComplete(p, n) ((void)(p), (void)(n))

/* ntddser.h */
#define SERIAL_ERROR_BREAK          0x01
#define SERIAL_ERROR_FRAMING        0x02
#define SERIAL_ERROR_OVERRUN        0x04
#define SERIAL_ERROR_QUEUEOVERRUN   0x08
#define SERIAL_ERROR_PARITY         0x10
#define SERIAL_EV_RXCHAR            0x0001
#define SERIAL_EV_TXEMPTY           0x0004
#define SERIAL_EV_BREAK             0x0040
#define SERIAL_EV_ERR               0x0080
typedef struct { UCHAR StopBits, Parity, WordLength; } SERIAL_LINE_CONTROL;
typedef struct { ULONG a; } SERIAL_HANDFLOW;
enum { STOP_BIT_1, STOP_BITS_1_5, STOP_BITS_2 };
enum { NO_PARITY, ODD_PARITY, EVEN_PARITY, MARK_PARITY, SPACE_PARITY };

#endif
