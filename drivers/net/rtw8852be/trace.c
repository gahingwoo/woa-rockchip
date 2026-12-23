/*
 * trace.c - test builds only (branch rtw26100-trace): a trace that survives
 * a bugcheck. Each line is appended to \SystemRoot\rtw8852be-trace.txt with
 * write-through and flushed before the call returns, so the last line is
 * the last step that was reached. PASSIVE_LEVEL; elsewhere it does nothing.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtw8852be.h"

/* in ntifs.h, not ntddk.h; ntoskrnl exports it */
NTSYSAPI NTSTATUS NTAPI ZwFlushBuffersFile(_In_ HANDLE FileHandle, _Out_ PIO_STATUS_BLOCK IoStatusBlock);

#define RTW_TRACE_MAX 1500      /* lines per load of the driver */

static volatile LONG TraceLines;

VOID
RtwTrace(_In_z_ _Printf_format_string_ PCSTR Format, ...)
{
    DECLARE_CONST_UNICODE_STRING(path, L"\\SystemRoot\\rtw8852be-trace.txt");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE file;
    CHAR line[320];
    size_t used = 0;
    va_list args;
    LONG n;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || KeAreAllApcsDisabled()) {
        return;
    }
    n = InterlockedIncrement(&TraceLines);
    if (n > RTW_TRACE_MAX) {
        return;
    }
    (VOID)RtlStringCbPrintfA(line, sizeof(line) - 2, "%s %04d %10I64u ms  ", RTW_VARIANT_NAME, n,
                             KeQueryInterruptTime() / 10000);
    (VOID)RtlStringCbLengthA(line, sizeof(line), &used);
    va_start(args, Format);
    (VOID)RtlStringCbVPrintfA(line + used, sizeof(line) - 2 - used, Format, args);
    va_end(args);
    (VOID)RtlStringCbLengthA(line, sizeof(line), &used);
    line[used++] = '\r';
    line[used++] = '\n';

    InitializeObjectAttributes(&oa, (PUNICODE_STRING)&path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&file, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                                 FILE_WRITE_THROUGH | FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                                 NULL, 0))) {
        return;
    }
    (VOID)ZwWriteFile(file, NULL, NULL, NULL, &iosb, line, (ULONG)used, NULL, NULL);
    (VOID)ZwFlushBuffersFile(file, &iosb);
    ZwClose(file);
}

/* the registry values worth a line: the step and state strings, and every ...Status */
BOOLEAN
RtwTraceWants(_In_z_ PCWSTR Name)
{
    static const PCWSTR names[] = { L"LastStep", L"W1State", L"W1Error", L"W2State", L"W4State", L"W4Error",
                                    L"W4Worker", L"W4EventLast", L"ActiveMode", L"ProbeState", L"InterruptMode",
                                    L"FwSelected", L"OsWdiVersion", L"DriverWdiVersion", L"WdiPortId", L"PowerState" };
    size_t len = 0;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(names); i++) {
        if (_wcsicmp(Name, names[i]) == 0) {
            return TRUE;
        }
    }
    (VOID)RtlStringCchLengthW(Name, 64, &len);
    return len > 6 && _wcsicmp(Name + len - 6, L"Status") == 0;
}
