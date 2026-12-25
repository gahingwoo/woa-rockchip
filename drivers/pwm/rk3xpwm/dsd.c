/*
 * dsd.c - read "clock-frequency" and "rockchip,pwm-name" from the device's _DSD
 *
 * The _DSD is Package { ToUUID(daffd814-...), Package { Package { "key",
 * value }, ... } }.  Same method as drivers/adc/rk3xsaradc/dsd.c, cut down
 * to two scalar properties.  A missing _DSD is not an error: the clock
 * defaults to 24 MHz, which is what the firmware selects for PWM2.
 * NOT COMPILED WITH THE WDK YET.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "rk3xpwm.h"
#include <acpiioct.h>
#include <ntstrsafe.h>

#define DSD_BUF_SIZE 1024

static BOOLEAN
ArgIsString(_In_ PACPI_METHOD_ARGUMENT a, _In_z_ PCSTR s)
{
    size_t n = strlen(s);

    return a->Type == ACPI_METHOD_ARGUMENT_STRING && a->DataLength >= n + 1 &&
           RtlCompareMemory(a->Data, s, n + 1) == n + 1;
}

NTSTATUS
RkPwmReadConfig(_Inout_ PRKPWM_CONTEXT ctx)
{
    ACPI_EVAL_INPUT_BUFFER_EX input;
    WDF_MEMORY_DESCRIPTOR inDesc, outDesc;
    PACPI_EVAL_OUTPUT_BUFFER out;
    PACPI_METHOD_ARGUMENT top, props, pair, key, val;
    PUCHAR propsEnd, pairEnd;
    NTSTATUS status;

    ctx->ClockHz = RKPWM_DEFAULT_HZ;
    ctx->Name[0] = '\0';

    out = ExAllocatePool2(POOL_FLAG_PAGED, DSD_BUF_SIZE, RKPWM_POOL_TAG);
    if (out == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(&input, sizeof(input));
    input.Signature = ACPI_EVAL_INPUT_BUFFER_SIGNATURE_EX;
    (void)RtlStringCchCopyA(input.MethodName, sizeof(input.MethodName), "_DSD");
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&inDesc, &input, (ULONG)sizeof(input));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, out, DSD_BUF_SIZE);
    status = WdfIoTargetSendInternalIoctlSynchronously(WdfDeviceGetIoTarget(ctx->Device), NULL,
                                                       IOCTL_ACPI_EVAL_METHOD_EX,
                                                       &inDesc, &outDesc, NULL, NULL);
    if (!NT_SUCCESS(status) || out->Signature != ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE ||
        out->Count < 2 || out->Length > DSD_BUF_SIZE) {
        ExFreePoolWithTag(out, RKPWM_POOL_TAG);
        return STATUS_SUCCESS;      /* defaults stand */
    }

    /* Argument 0 is the UUID buffer (not compared here: to do), 1 the property package. */
    top = out->Argument;
    props = ACPI_METHOD_NEXT_ARGUMENT(top);
    if ((PUCHAR)props + sizeof(*props) <= (PUCHAR)out + out->Length &&
        props->Type == ACPI_METHOD_ARGUMENT_PACKAGE) {
        propsEnd = props->Data + props->DataLength;
        if (propsEnd > (PUCHAR)out + out->Length) {
            propsEnd = (PUCHAR)out + out->Length;
        }
        for (pair = (PACPI_METHOD_ARGUMENT)props->Data;
             (PUCHAR)pair + sizeof(*pair) <= propsEnd;
             pair = ACPI_METHOD_NEXT_ARGUMENT(pair)) {
            if (pair->Type != ACPI_METHOD_ARGUMENT_PACKAGE) {
                continue;
            }
            pairEnd = pair->Data + pair->DataLength;
            if (pairEnd > propsEnd) {
                break;
            }
            key = (PACPI_METHOD_ARGUMENT)pair->Data;
            if ((PUCHAR)key + sizeof(*key) > pairEnd) {
                continue;
            }
            val = ACPI_METHOD_NEXT_ARGUMENT(key);
            if ((PUCHAR)val + sizeof(*val) > pairEnd || val->Data + val->DataLength > pairEnd) {
                continue;
            }
            if (ArgIsString(key, "clock-frequency") &&
                val->Type == ACPI_METHOD_ARGUMENT_INTEGER && val->DataLength >= sizeof(ULONG)) {
                if (val->Argument != 0) {
                    ctx->ClockHz = val->Argument;
                }
            } else if (ArgIsString(key, "rockchip,pwm-name") &&
                       val->Type == ACPI_METHOD_ARGUMENT_STRING) {
                size_t n = min((size_t)val->DataLength, sizeof(ctx->Name) - 1);
                RtlCopyMemory(ctx->Name, val->Data, n);
                ctx->Name[n] = '\0';
            }
        }
    }
    ExFreePoolWithTag(out, RKPWM_POOL_TAG);
    return STATUS_SUCCESS;
}
