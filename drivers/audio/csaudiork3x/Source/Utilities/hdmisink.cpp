//
// hdmisink.cpp - the HDMI endpoint's jack presence and sink information
// from the display driver.
//
// wddm-mali (maliwddm) owns HPD and the EDID; it sends the HDMI port's
// state through the callback object \Callback\RkHdmiSink0
// (drivers/include/rk_hdmi_sink.h).  Here the HDMI topology's jack is
// plugged while a monitor that takes audio is connected, and
// KSPROPERTY_JACK_SINK_INFO names the monitor (Microsoft Learn: "Jack
// description property", KSJACK_SINK_INFORMATION).  A change raises
// KSEVENT_PINCAPS_JACKINFOCHANGE through jack_report, as the codec's
// headphone jack does.
//
// Until the display driver answers (an older wddm-mali, HdmiHpd 0, its
// HdmiAudioJack 0), and with HdmiJack 0 here (the default), the endpoint
// stays connected as it always was.
//
// Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
// SPDX-License-Identifier: GPL-2.0-only
//

#include "definitions.h"
#include "hw.h"

// Not paged, and nothing here is: ExNotifyCallback calls at the notifier's
// IRQL, up to DISPATCH_LEVEL, in the notifier's thread (Microsoft Learn,
// ExNotifyCallback).  The display driver's poll thread must not wait for
// the registry or the port's event list either, so everything but the copy
// is the work item's.
#pragma code_seg()

static VOID HdmiSinkCallback(PVOID Context, PVOID Code, PVOID Arg)
{
	CCsAudioRk3xHW* hw = (CCsAudioRk3xHW*)Context;

	// QUERY is ours (maliwddm answers it); only CHANGED is taken.
	if (hw == NULL || Code != RK_HDMI_SINK_CHANGED || Arg == NULL)
		return;
	hw->hdmi_take((const RK_HDMI_SINK_STATE*)Arg);
}

static IO_WORKITEM_ROUTINE HdmiSinkWork;

static VOID HdmiSinkWork(PDEVICE_OBJECT DeviceObject, PVOID Context)
{
	UNREFERENCED_PARAMETER(DeviceObject);
	((CCsAudioRk3xHW*)Context)->hdmi_apply();
}

static ULONG HdmiSetting(PDEVICE_OBJECT Pdo, PCWSTR Name, ULONG Default)
{
	HANDLE key = NULL;
	UNICODE_STRING us;
	UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
	PKEY_VALUE_PARTIAL_INFORMATION v = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
	ULONG len = 0, val = Default;

	if (Pdo == NULL || KeGetCurrentIrql() != PASSIVE_LEVEL)
		return Default;
	if (!NT_SUCCESS(IoOpenDeviceRegistryKey(Pdo, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &key)))
		return Default;
	RtlInitUnicodeString(&us, Name);
	if (NT_SUCCESS(ZwQueryValueKey(key, &us, KeyValuePartialInformation, v, sizeof(buf), &len)) &&
		v->Type == REG_DWORD && v->DataLength == sizeof(ULONG)) {
		val = *(ULONG*)v->Data;
	}
	ZwClose(key);
	return val;
}

// From ResourcesValidated, for the "hdmi" topology.  HdmiJack (default 0,
// until it has run on a board: 1 listens to the display driver) and
// HdmiPort (default 0, RK_HDMI_SINK_PORT_HDMI0) in the adapter's Device
// Parameters.
NTSTATUS CCsAudioRk3xHW::hdmi_open() {
	OBJECT_ATTRIBUTES oa;
	UNICODE_STRING name;
	RK_HDMI_SINK_STATE q;
	NTSTATUS status;

	if (this->hdmiObj != NULL || this->diagPdo == NULL)
		return STATUS_SUCCESS;
	if (HdmiSetting(this->diagPdo, L"HdmiJack", 0) == 0)
		return STATUS_SUCCESS;
	this->hdmiPort = HdmiSetting(this->diagPdo, L"HdmiPort", RK_HDMI_SINK_PORT_HDMI0);
	if (this->hdmiPort >= RK_HDMI_SINK_PORTS)
		this->hdmiPort = RK_HDMI_SINK_PORT_HDMI0;

	// Before anything can call: the work item and the rundown reference
	// (run down by an earlier close).
	this->hdmiWork = IoAllocateWorkItem(this->diagPdo);
	if (this->hdmiWork == NULL)
		return STATUS_INSUFFICIENT_RESOURCES;
	if (this->hdmiRanDown) {
		ExReInitializeRundownProtection(&this->hdmiRundown);
		this->hdmiRanDown = FALSE;
	}

	RtlInitUnicodeString(&name, RK_HDMI_SINK_CALLBACK_NAME);
	InitializeObjectAttributes(&oa, &name, RK_HDMI_SINK_OBJ_ATTRIBUTES, NULL, NULL);
	status = ExCreateCallback(&this->hdmiObj, &oa, TRUE, TRUE);
	if (NT_SUCCESS(status)) {
		this->hdmiReg = ExRegisterCallback(this->hdmiObj, HdmiSinkCallback, this);
		if (this->hdmiReg == NULL)
			status = STATUS_INSUFFICIENT_RESOURCES;
	} else {
		this->hdmiObj = NULL;
	}
	if (!NT_SUCCESS(status)) {
		hdmi_close();
		return status;
	}

	// The display driver may have started first.  Its answer goes the way
	// of a CHANGED, so one that is older than a CHANGED already taken
	// loses.
	RtlZeroMemory(&q, sizeof(q));
	q.Size = sizeof(q);
	q.Port = this->hdmiPort;
	ExNotifyCallback(this->hdmiObj, RK_HDMI_SINK_QUERY, &q);
	if (q.Version != 0)
		hdmi_take(&q);
	else
		jack_diag_save();
	return STATUS_SUCCESS;
}

// PASSIVE_LEVEL, from hw_quiesce (twice: Cleanup and the destructor).
// ExUnregisterCallback waits for a call in progress, so after it nobody
// takes a new reference; then the work item ends; then the memory goes.
void CCsAudioRk3xHW::hdmi_close() {
	if (this->hdmiReg) {
		ExUnregisterCallback(this->hdmiReg);
		this->hdmiReg = NULL;
	}
	if (this->hdmiWork) {
		ExWaitForRundownProtectionRelease(&this->hdmiRundown);
		this->hdmiRanDown = TRUE;
		IoFreeWorkItem(this->hdmiWork);
		this->hdmiWork = NULL;
	}
	if (this->hdmiObj) {
		ObDereferenceObject(this->hdmiObj);
		this->hdmiObj = NULL;
	}
}

void CCsAudioRk3xHW::hdmi_take(_In_ const RK_HDMI_SINK_STATE* state) {
	RK_HDMI_SINK_STATE s;
	BOOLEAN queue = FALSE;
	KIRQL irql;

	if (!RkHdmiSinkTake(state, this->hdmiPort, &s))
		return;
	if (!ExAcquireRundownProtection(&this->hdmiRundown))
		return;

	KeAcquireSpinLock(&this->hdmiLock, &irql);
	if (RkHdmiSinkNewer(&this->hdmiSink, &s)) {
		// Another monitor or another name: the endpoint builder reads
		// the sink information again on the event.
		if (RkHdmiSinkOther(&this->hdmiSink, &s))
			this->hdmiForce = TRUE;
		RtlCopyMemory(&this->hdmiSink, &s, sizeof(s));
		this->hdmiUpdates++;
		this->hdmiDirty = TRUE;
		if (!this->hdmiQueued) {
			this->hdmiQueued = TRUE;
			queue = TRUE;
		}
	}
	KeReleaseSpinLock(&this->hdmiLock, irql);

	if (queue) {
		// The reference goes with the work item.
		IoQueueWorkItem(this->hdmiWork, HdmiSinkWork, DelayedWorkQueue, this);
	} else {
		ExReleaseRundownProtection(&this->hdmiRundown);
	}
}

// One at a time (hdmiQueued), so two reports cannot overtake each other.
void CCsAudioRk3xHW::hdmi_apply() {
	BOOLEAN connected, force;
	KIRQL irql;

	for (;;) {
		KeAcquireSpinLock(&this->hdmiLock, &irql);
		if (!this->hdmiDirty) {
			this->hdmiQueued = FALSE;
			KeReleaseSpinLock(&this->hdmiLock, irql);
			break;
		}
		this->hdmiDirty = FALSE;
		force = this->hdmiForce;
		this->hdmiForce = FALSE;
		// Version 0: the display driver went away, back to "unknown".
		connected = RkHdmiSinkPlugged(&this->hdmiSink) ? TRUE : FALSE;
		KeReleaseSpinLock(&this->hdmiLock, irql);

		jack_report(connected, force);
	}
	ExReleaseRundownProtection(&this->hdmiRundown);
}

BOOLEAN CCsAudioRk3xHW::hdmi_known() {
	return this->hdmiSink.Version != 0;
}

// KSPROPERTY_JACK_SINK_INFO: FALSE while nothing is known or nothing is
// connected.
BOOLEAN CCsAudioRk3xHW::hdmi_sink_info(_Out_ PKSJACK_SINK_INFORMATION info) {
	RK_HDMI_SINK_STATE s;
	KIRQL irql;
	ULONG n;

	RtlZeroMemory(info, sizeof(*info));
	KeAcquireSpinLock(&this->hdmiLock, &irql);
	RtlCopyMemory(&s, &this->hdmiSink, sizeof(s));
	KeReleaseSpinLock(&this->hdmiLock, irql);
	if (s.Version == 0 || !s.Connected)
		return FALSE;

	info->ConnType = (s.Port == RK_HDMI_SINK_PORT_DP0) ?
		KSJACK_SINK_CONNECTIONTYPE_DISPLAYPORT : KSJACK_SINK_CONNECTIONTYPE_HDMI;
	info->ManufacturerId = s.ManufacturerId;
	info->ProductId = s.ProductId;
	info->AudioLatency = (WORD)min(s.AudioLatencyMs, 0xFFFFu);
	info->HDCPCapable = s.HdcpCapable != 0;
	info->AICapable = s.AiCapable != 0;
	for (n = 0; n < sizeof(s.Name) - 1 && s.Name[n] != 0 && n < MAX_SINK_DESCRIPTION_NAME_LENGTH - 1; n++)
		info->SinkDescription[n] = (WCHAR)(UCHAR)s.Name[n];
	info->SinkDescription[n] = 0;
	info->SinkDescriptionLength = (UCHAR)n;
	info->PortId.LowPart = s.Port + 1;
	info->PortId.HighPart = 0;
	return TRUE;
}
