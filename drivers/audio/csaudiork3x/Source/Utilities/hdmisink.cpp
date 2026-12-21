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

static VOID HdmiSinkCallback(PVOID Context, PVOID Code, PVOID Arg)
{
	CCsAudioRk3xHW* hw = (CCsAudioRk3xHW*)Context;
	const RK_HDMI_SINK_STATE* s = (const RK_HDMI_SINK_STATE*)Arg;

	// QUERY is ours (maliwddm answers it); only CHANGED is taken.
	if (hw == NULL || Code != RK_HDMI_SINK_CHANGED || s == NULL || s->Size < sizeof(*s))
		return;
	if (KeGetCurrentIrql() != PASSIVE_LEVEL)
		return;
	hw->hdmi_state(s);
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

	if (HdmiSetting(this->diagPdo, L"HdmiJack", 0) == 0)
		return STATUS_SUCCESS;
	this->hdmiPort = HdmiSetting(this->diagPdo, L"HdmiPort", RK_HDMI_SINK_PORT_HDMI0);

	RtlInitUnicodeString(&name, RK_HDMI_SINK_CALLBACK_NAME);
	InitializeObjectAttributes(&oa, &name, RK_HDMI_SINK_OBJ_ATTRIBUTES, NULL, NULL);
	status = ExCreateCallback(&this->hdmiObj, &oa, TRUE, TRUE);
	if (!NT_SUCCESS(status)) {
		this->hdmiObj = NULL;
		return status;
	}
	this->hdmiReg = ExRegisterCallback(this->hdmiObj, HdmiSinkCallback, this);

	// The display driver may have started first.
	RtlZeroMemory(&q, sizeof(q));
	q.Size = sizeof(q);
	q.Port = this->hdmiPort;
	ExNotifyCallback(this->hdmiObj, RK_HDMI_SINK_QUERY, &q);
	if (q.Version != 0)
		hdmi_state(&q);
	else
		jack_diag_save();
	return STATUS_SUCCESS;
}

void CCsAudioRk3xHW::hdmi_close() {
	if (this->hdmiReg) {
		ExUnregisterCallback(this->hdmiReg);
		this->hdmiReg = NULL;
	}
	if (this->hdmiObj) {
		ObDereferenceObject(this->hdmiObj);
		this->hdmiObj = NULL;
	}
}

void CCsAudioRk3xHW::hdmi_state(_In_ const RK_HDMI_SINK_STATE* state) {
	RK_HDMI_SINK_STATE s;
	BOOLEAN connected, other;
	KIRQL irql;

	if (state->Port != this->hdmiPort)
		return;
	RtlCopyMemory(&s, state, sizeof(s));
	s.Name[sizeof(s.Name) - 1] = 0;

	KeAcquireSpinLock(&this->hdmiLock, &irql);
	// Another monitor or another name: the endpoint builder reads the sink
	// information again on the event.
	other = s.ManufacturerId != this->hdmiSink.ManufacturerId ||
		s.ProductId != this->hdmiSink.ProductId ||
		s.Serial != this->hdmiSink.Serial ||
		RtlCompareMemory(s.Name, this->hdmiSink.Name, sizeof(s.Name)) != sizeof(s.Name);
	RtlCopyMemory(&this->hdmiSink, &s, sizeof(s));
	this->hdmiUpdates++;
	KeReleaseSpinLock(&this->hdmiLock, irql);

	// Version 0: the display driver went away, back to "unknown".
	connected = (s.Version == 0) ? TRUE : (s.Connected != 0 && s.Audio != 0);
	jack_report(connected, other);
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
