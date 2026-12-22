/*
 * ioctl.c - rkpwm: opens and the IOCTLs of Windows' pwm.h
 *
 * The interface path itself opens the controller (its period); the path
 * with "\0" added opens the channel's one pin (duty, polarity, start and
 * stop). This is the contract Windows.Devices.Pwm uses, and a Win32 program
 * can use it with CreateFile and DeviceIoControl. The controller and the
 * pin each take one opener with write access at a time and any number of
 * readers.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkpwm.h"
#include <pwm.h>

_Use_decl_annotations_
VOID
RkPwmEvtFileCreate(WDFDEVICE Device, WDFREQUEST Request, WDFFILEOBJECT FileObject)
{
    PRKPWM_DEVICE dev = RkPwmGetDevice(Device);
    PRKPWM_FILE file = RkPwmGetFile(FileObject);
    PUNICODE_STRING path = WdfFileObjectGetFileName(FileObject);
    WDF_REQUEST_PARAMETERS params;
    WDFFILEOBJECT *writer;
    NTSTATUS status = STATUS_SUCCESS;

    file->IsPin = FALSE;
    if (path != NULL && path->Length != 0) {
        /* one pin per channel: "\0" */
        if (PwmParsePin((const RK_SOC_WCHAR *)path->Buffer, path->Length / sizeof(WCHAR)) != 0) {
            WdfRequestComplete(Request, STATUS_NO_SUCH_FILE);
            return;
        }
        file->IsPin = TRUE;
    }

    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(Request, &params);
    if (params.Parameters.Create.SecurityContext->DesiredAccess &
        (FILE_WRITE_DATA | GENERIC_WRITE | GENERIC_ALL)) {
        WdfWaitLockAcquire(dev->Lock, NULL);
        writer = file->IsPin ? &dev->PinWriter : &dev->ControllerWriter;
        if (*writer != NULL) {
            status = STATUS_SHARING_VIOLATION;
        } else {
            *writer = FileObject;
        }
        WdfWaitLockRelease(dev->Lock);
    }
    WdfRequestComplete(Request, status);
}

/* The last handle is gone: nobody drives the pin any more, so it goes off. */
_Use_decl_annotations_
VOID
RkPwmEvtFileCleanup(WDFFILEOBJECT FileObject)
{
    PRKPWM_DEVICE dev = RkPwmGetDevice(WdfFileObjectGetDevice(FileObject));

    WdfWaitLockAcquire(dev->Lock, NULL);
    if (dev->ControllerWriter == FileObject) {
        dev->ControllerWriter = NULL;
    }
    if (dev->PinWriter == FileObject) {
        dev->PinWriter = NULL;
        /* the registers are gone if the device was removed while open */
        if (dev->Regs != NULL) {
            RkPwmResetPin(dev);
        }
    }
    WdfWaitLockRelease(dev->Lock);
}

static NTSTATUS
RkPwmControllerIoctl(_In_ PRKPWM_DEVICE Dev, _In_ WDFREQUEST Request, _In_ ULONG Code,
                     _Out_ size_t *Done)
{
    PVOID in;
    PVOID out;
    ULONGLONG period;
    ULONG ticks;
    NTSTATUS status;

    *Done = 0;
    switch (Code) {
    case IOCTL_PWM_CONTROLLER_GET_INFO: {
        PWM_CONTROLLER_GET_INFO_OUTPUT *info;

        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*info), &out, NULL);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        info = (PWM_CONTROLLER_GET_INFO_OUTPUT *)out;
        RtlZeroMemory(info, sizeof(*info));
        info->Size = sizeof(*info);
        info->PinCount = 1;
        info->MinimumPeriod = PwmTicksToPs(PWM_TICKS_MIN, Dev->ClockHz);
        info->MaximumPeriod = PwmTicksToPs(PWM_TICKS_MAX, Dev->ClockHz);
        *Done = sizeof(*info);
        return STATUS_SUCCESS;
    }

    case IOCTL_PWM_CONTROLLER_GET_ACTUAL_PERIOD:
        status = WdfRequestRetrieveOutputBuffer(
            Request, sizeof(PWM_CONTROLLER_GET_ACTUAL_PERIOD_OUTPUT), &out, NULL);
        if (NT_SUCCESS(status)) {
            ((PWM_CONTROLLER_GET_ACTUAL_PERIOD_OUTPUT *)out)->ActualPeriod =
                PwmTicksToPs(Dev->PeriodTicks, Dev->ClockHz);
            *Done = sizeof(PWM_CONTROLLER_GET_ACTUAL_PERIOD_OUTPUT);
        }
        return status;

    case IOCTL_PWM_CONTROLLER_SET_DESIRED_PERIOD:
        status = WdfRequestRetrieveInputBuffer(
            Request, sizeof(PWM_CONTROLLER_SET_DESIRED_PERIOD_INPUT), &in, NULL);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        /* the input and output share one buffer: read before writing */
        period = ((PWM_CONTROLLER_SET_DESIRED_PERIOD_INPUT *)in)->DesiredPeriod;
        status = WdfRequestRetrieveOutputBuffer(
            Request, sizeof(PWM_CONTROLLER_SET_DESIRED_PERIOD_OUTPUT), &out, NULL);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        ticks = PwmPsToTicks(period, Dev->ClockHz);
        if (ticks == 0) {
            return STATUS_INVALID_PARAMETER;
        }
        Dev->PeriodTicks = ticks;
        if (Dev->Started) {
            status = RkPwmApply(Dev, TRUE);
            if (!NT_SUCCESS(status)) {
                return status;
            }
        }
        ((PWM_CONTROLLER_SET_DESIRED_PERIOD_OUTPUT *)out)->ActualPeriod =
            PwmTicksToPs(ticks, Dev->ClockHz);
        *Done = sizeof(PWM_CONTROLLER_SET_DESIRED_PERIOD_OUTPUT);
        return STATUS_SUCCESS;

    default:
        return STATUS_INVALID_DEVICE_REQUEST;
    }
}

static NTSTATUS
RkPwmPinIoctl(_In_ PRKPWM_DEVICE Dev, _In_ WDFREQUEST Request, _In_ ULONG Code, _Out_ size_t *Done)
{
    PVOID buf;
    PWM_POLARITY polarity;
    NTSTATUS status;

    *Done = 0;
    switch (Code) {
    case IOCTL_PWM_PIN_GET_ACTIVE_DUTY_CYCLE_PERCENTAGE:
        status = WdfRequestRetrieveOutputBuffer(
            Request, sizeof(PWM_PIN_GET_ACTIVE_DUTY_CYCLE_PERCENTAGE_OUTPUT), &buf, NULL);
        if (NT_SUCCESS(status)) {
            ((PWM_PIN_GET_ACTIVE_DUTY_CYCLE_PERCENTAGE_OUTPUT *)buf)->Percentage = Dev->Duty;
            *Done = sizeof(PWM_PIN_GET_ACTIVE_DUTY_CYCLE_PERCENTAGE_OUTPUT);
        }
        return status;

    case IOCTL_PWM_PIN_SET_ACTIVE_DUTY_CYCLE_PERCENTAGE:
        status = WdfRequestRetrieveInputBuffer(
            Request, sizeof(PWM_PIN_SET_ACTIVE_DUTY_CYCLE_PERCENTAGE_INPUT), &buf, NULL);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        Dev->Duty = ((PWM_PIN_SET_ACTIVE_DUTY_CYCLE_PERCENTAGE_INPUT *)buf)->Percentage;
        return Dev->Started ? RkPwmApply(Dev, TRUE) : STATUS_SUCCESS;

    case IOCTL_PWM_PIN_GET_POLARITY:
        status = WdfRequestRetrieveOutputBuffer(
            Request, sizeof(PWM_PIN_GET_POLARITY_OUTPUT), &buf, NULL);
        if (NT_SUCCESS(status)) {
            ((PWM_PIN_GET_POLARITY_OUTPUT *)buf)->Polarity =
                Dev->ActiveLow ? PWM_ACTIVE_LOW : PWM_ACTIVE_HIGH;
            *Done = sizeof(PWM_PIN_GET_POLARITY_OUTPUT);
        }
        return status;

    case IOCTL_PWM_PIN_SET_POLARITY:
        status = WdfRequestRetrieveInputBuffer(
            Request, sizeof(PWM_PIN_SET_POLARITY_INPUT), &buf, NULL);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        polarity = ((PWM_PIN_SET_POLARITY_INPUT *)buf)->Polarity;
        if (polarity != PWM_ACTIVE_HIGH && polarity != PWM_ACTIVE_LOW) {
            return STATUS_INVALID_PARAMETER;
        }
        Dev->ActiveLow = (polarity == PWM_ACTIVE_LOW);
        return RkPwmApply(Dev, Dev->Started);

    case IOCTL_PWM_PIN_START:
        return RkPwmApply(Dev, TRUE);

    case IOCTL_PWM_PIN_STOP:
        return RkPwmApply(Dev, FALSE);

    case IOCTL_PWM_PIN_IS_STARTED:
        status = WdfRequestRetrieveOutputBuffer(
            Request, sizeof(PWM_PIN_IS_STARTED_OUTPUT), &buf, NULL);
        if (NT_SUCCESS(status)) {
            ((PWM_PIN_IS_STARTED_OUTPUT *)buf)->IsStarted = Dev->Started;
            *Done = sizeof(PWM_PIN_IS_STARTED_OUTPUT);
        }
        return status;

    default:
        return STATUS_INVALID_DEVICE_REQUEST;
    }
}

/*
 * The write access that the SET, START and STOP codes ask for is checked by
 * the I/O manager (FILE_WRITE_DATA in the codes). The queue is power
 * managed, so the registers are mapped while a request is here.
 */
_Use_decl_annotations_
VOID
RkPwmEvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, size_t OutputBufferLength,
                        size_t InputBufferLength, ULONG IoControlCode)
{
    PRKPWM_DEVICE dev = RkPwmGetDevice(WdfIoQueueGetDevice(Queue));
    WDFFILEOBJECT fileObject = WdfRequestGetFileObject(Request);
    size_t done = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    if (fileObject == NULL) {
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
        return;
    }
    WdfWaitLockAcquire(dev->Lock, NULL);
    if (RkPwmGetFile(fileObject)->IsPin) {
        status = RkPwmPinIoctl(dev, Request, IoControlCode, &done);
    } else {
        status = RkPwmControllerIoctl(dev, Request, IoControlCode, &done);
    }
    WdfWaitLockRelease(dev->Lock);
    WdfRequestCompleteWithInformation(Request, status, done);
}
