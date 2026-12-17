/*
 * dsd.c - how the controller's raw points map onto the panel, from _DSD
 *
 * Device properties (UUID daffd814-6eba-4d8c-8a91-bc9bbf4aa301) of the
 * TCH0 device, with the names and meaning of Linux's touchscreen
 * properties (Documentation/devicetree/bindings/input/touchscreen):
 *
 *   touchscreen-size-x         raw X range (largest X reported + 1)
 *   touchscreen-size-y         raw Y range
 *   touchscreen-inverted-x     1: raw X runs the other way
 *   touchscreen-inverted-y     1: raw Y runs the other way
 *   touchscreen-swapped-x-y    1: exchange X and Y, after inverting
 *
 * The result is scaled to the panel's native portrait range, 0 ..
 * GT_LOGICAL_MAX_X by 0 .. GT_LOGICAL_MAX_Y.  The firmware's touch driver
 * (edk2 TouchKeysDxe) does the same with the same numbers.
 *
 * Without _DSD (the TaishanPi 3M's DSDT) the ranges are the controller's
 * configured X/Y output max (0x8048), nothing is inverted or swapped: the
 * 3M's controller (LCKFB config 0x5F) reports 800 x 1280 as the panel is.
 *
 * _DSD is evaluated on the PDO through an I/O target of its own, so that
 * vhf.sys, the lower filter, is not asked to pass the IOCTL on.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "gt9271.h"
#include <acpiioct.h>
#include <ntstrsafe.h>
#include <initguid.h>

DEFINE_GUID(GT_GUID_ACPI_DSD,
    0xdaffd814, 0x6eba, 0x4d8c, 0x8a, 0x91, 0xbc, 0x9b, 0xbf, 0x4a, 0xa3, 0x01);

#define GT_DSD_MAX_BYTES        2048

static
BOOLEAN
DsdNameIs(
    _In_ PACPI_METHOD_ARGUMENT name,
    _In_ PCSTR str
    )
{
    size_t len = strlen(str);

    return name->Type == ACPI_METHOD_ARGUMENT_STRING &&
           name->DataLength == len + 1 &&
           RtlCompareMemory(name->Data, str, len) == len;
}

static
BOOLEAN
DsdInteger(
    _In_ PACPI_METHOD_ARGUMENT value,
    _Out_ PULONG out
    )
{
    if (value->Type != ACPI_METHOD_ARGUMENT_INTEGER) {
        return FALSE;
    }
    *out = 0;
    RtlCopyMemory(out, value->Data, min(value->DataLength, sizeof(ULONG)));
    return TRUE;
}

_IRQL_requires_(PASSIVE_LEVEL)
static
NTSTATUS
DsdRead(
    _In_ PGT_DEVICE_CONTEXT Ctx,
    _Inout_ PGT_MAPPING Map
    )
{
    ACPI_EVAL_INPUT_BUFFER_EX input;
    ACPI_EVAL_OUTPUT_BUFFER sizeOnly;
    WDF_MEMORY_DESCRIPTOR inDesc, sizeDesc, outDesc;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_IO_TARGET_OPEN_PARAMS open;
    WDFIOTARGET pdo = NULL;
    WDFMEMORY outMem = NULL;
    PACPI_EVAL_OUTPUT_BUFFER out;
    PACPI_METHOD_ARGUMENT arg;
    PUCHAR end;
    size_t outSize;
    BOOLEAN found = FALSE;
    NTSTATUS status;
    ULONG i, v;

    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = Ctx->Device;
    status = WdfIoTargetCreate(Ctx->Device, &attr, &pdo);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    WDF_IO_TARGET_OPEN_PARAMS_INIT_EXISTING_DEVICE(&open, WdfDeviceWdmGetPhysicalDevice(Ctx->Device));
    status = WdfIoTargetOpen(pdo, &open);
    if (!NT_SUCCESS(status)) {
        goto exit;
    }

    RtlZeroMemory(&input, sizeof(input));
    input.Signature = ACPI_EVAL_INPUT_BUFFER_SIGNATURE_EX;
    status = RtlStringCchCopyA(input.MethodName, sizeof(input.MethodName), "_DSD");
    if (!NT_SUCCESS(status)) {
        goto exit;
    }

    RtlZeroMemory(&sizeOnly, sizeof(sizeOnly));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&inDesc, &input, (ULONG)sizeof(input));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&sizeDesc, &sizeOnly, (ULONG)sizeof(sizeOnly));
    status = WdfIoTargetSendInternalIoctlSynchronously(pdo, NULL, IOCTL_ACPI_EVAL_METHOD_EX,
                                                       &inDesc, &sizeDesc, NULL, NULL);
    if (status != STATUS_BUFFER_OVERFLOW) {
        status = NT_SUCCESS(status) ? STATUS_NOT_FOUND : status;
        goto exit;
    }
    if (sizeOnly.Length > GT_DSD_MAX_BYTES) {
        status = STATUS_ACPI_INVALID_DATA;
        goto exit;
    }
    outSize = FIELD_OFFSET(ACPI_EVAL_OUTPUT_BUFFER, Argument) + sizeOnly.Length;
    if (outSize < sizeof(ACPI_EVAL_OUTPUT_BUFFER)) {
        outSize = sizeof(ACPI_EVAL_OUTPUT_BUFFER);
    }

    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = Ctx->Device;
    status = WdfMemoryCreate(&attr, NonPagedPoolNx, GT_POOL_TAG, outSize, &outMem, (PVOID *)&out);
    if (!NT_SUCCESS(status)) {
        goto exit;
    }
    RtlZeroMemory(out, outSize);
    WDF_MEMORY_DESCRIPTOR_INIT_HANDLE(&outDesc, outMem, NULL);
    status = WdfIoTargetSendInternalIoctlSynchronously(pdo, NULL, IOCTL_ACPI_EVAL_METHOD_EX,
                                                       &inDesc, &outDesc, NULL, NULL);
    if (!NT_SUCCESS(status)) {
        goto exit;
    }
    if (out->Signature != ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE || (out->Count % 2) != 0) {
        status = STATUS_ACPI_INVALID_DATA;
        goto exit;
    }

    end = (PUCHAR)out + outSize;
    arg = &out->Argument[0];
    for (i = 0; i < out->Count; i += 2) {
        PACPI_METHOD_ARGUMENT uuidArg = arg;
        PACPI_METHOD_ARGUMENT pkgArg = ACPI_METHOD_NEXT_ARGUMENT(uuidArg);
        PACPI_METHOD_ARGUMENT prop;
        PUCHAR pkgEnd;

        arg = ACPI_METHOD_NEXT_ARGUMENT(pkgArg);
        if ((PUCHAR)arg > end ||
            uuidArg->Type != ACPI_METHOD_ARGUMENT_BUFFER ||
            uuidArg->DataLength != sizeof(GUID) ||
            pkgArg->Type != ACPI_METHOD_ARGUMENT_PACKAGE) {
            break;
        }
        if (RtlCompareMemory(uuidArg->Data, &GT_GUID_ACPI_DSD, sizeof(GUID)) != sizeof(GUID)) {
            continue;
        }
        found = TRUE;

        pkgEnd = pkgArg->Data + pkgArg->DataLength;
        for (prop = (PACPI_METHOD_ARGUMENT)pkgArg->Data;
             (PUCHAR)prop < pkgEnd;
             prop = ACPI_METHOD_NEXT_ARGUMENT(prop)) {
            PACPI_METHOD_ARGUMENT name, value;

            if ((PUCHAR)ACPI_METHOD_NEXT_ARGUMENT(prop) > pkgEnd) {
                break;
            }
            if (prop->Type != ACPI_METHOD_ARGUMENT_PACKAGE) {
                continue;
            }
            name = (PACPI_METHOD_ARGUMENT)prop->Data;
            value = ACPI_METHOD_NEXT_ARGUMENT(name);
            if ((PUCHAR)value >= prop->Data + prop->DataLength ||
                (PUCHAR)ACPI_METHOD_NEXT_ARGUMENT(value) > prop->Data + prop->DataLength ||
                !DsdInteger(value, &v)) {
                continue;
            }
            if (DsdNameIs(name, "touchscreen-size-x")) {
                Map->RangeX = v;
            } else if (DsdNameIs(name, "touchscreen-size-y")) {
                Map->RangeY = v;
            } else if (DsdNameIs(name, "touchscreen-inverted-x")) {
                Map->InvertX = (v != 0);
            } else if (DsdNameIs(name, "touchscreen-inverted-y")) {
                Map->InvertY = (v != 0);
            } else if (DsdNameIs(name, "touchscreen-swapped-x-y")) {
                Map->SwapXY = (v != 0);
            }
        }
    }
    status = found ? STATUS_SUCCESS : STATUS_NOT_FOUND;

exit:
    if (outMem != NULL) {
        WdfObjectDelete(outMem);
    }
    if (pdo != NULL) {
        WdfObjectDelete(pdo);
    }
    return status;
}

/*
 * The mapping: defaults from the controller's configured range (ConfigX,
 * ConfigY, 0 if it could not be read), then _DSD over them.
 */
_IRQL_requires_(PASSIVE_LEVEL)
VOID
GtReadMapping(
    _In_ PGT_DEVICE_CONTEXT Ctx,
    _In_ ULONG ConfigX,
    _In_ ULONG ConfigY
    )
{
    GT_MAPPING map;
    NTSTATUS status;

    RtlZeroMemory(&map, sizeof(map));
    map.RangeX = ConfigX ? ConfigX : GT_LOGICAL_MAX_X + 1;
    map.RangeY = ConfigY ? ConfigY : GT_LOGICAL_MAX_Y + 1;

    status = DsdRead(Ctx, &map);
    if (map.RangeX == 0 || map.RangeX > 4096) {
        map.RangeX = GT_LOGICAL_MAX_X + 1;
    }
    if (map.RangeY == 0 || map.RangeY > 4096) {
        map.RangeY = GT_LOGICAL_MAX_Y + 1;
    }

    Ctx->Map = map;
    GT_LOG("raw %ux%u -> panel %ux%u: inverted-x %u, inverted-y %u, swapped-x-y %u (%s)",
           map.RangeX, map.RangeY, GT_LOGICAL_MAX_X + 1, GT_LOGICAL_MAX_Y + 1,
           map.InvertX, map.InvertY, map.SwapXY,
           NT_SUCCESS(status) ? "_DSD" : "no _DSD: as configured");
}

/* One raw point to the panel's native portrait range. */
VOID
GtMapPoint(
    _In_ PGT_DEVICE_CONTEXT Ctx,
    _Inout_ PUSHORT X,
    _Inout_ PUSHORT Y
    )
{
    const GT_MAPPING *m = &Ctx->Map;
    ULONG x = *X, y = *Y, rx = m->RangeX, ry = m->RangeY, t;

    if (x > rx - 1) {
        x = rx - 1;
    }
    if (y > ry - 1) {
        y = ry - 1;
    }
    if (m->InvertX) {
        x = rx - 1 - x;
    }
    if (m->InvertY) {
        y = ry - 1 - y;
    }
    if (m->SwapXY) {
        t = x; x = y; y = t;
        t = rx; rx = ry; ry = t;
    }

    x = (ULONG)(((ULONGLONG)x * (GT_LOGICAL_MAX_X + 1)) / rx);
    y = (ULONG)(((ULONGLONG)y * (GT_LOGICAL_MAX_Y + 1)) / ry);
    *X = (USHORT)min(x, (ULONG)GT_LOGICAL_MAX_X);
    *Y = (USHORT)min(y, (ULONG)GT_LOGICAL_MAX_Y);
}
