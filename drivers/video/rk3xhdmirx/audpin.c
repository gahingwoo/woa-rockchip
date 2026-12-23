/*
 * audpin.c - the KS filter of the HDMI IN sound: one recording endpoint
 *
 * A filter of its own next to the camera's, made only with AudioIn = 1. It
 * has the shape the Windows audio service looks for: a streaming pin with PCM
 * data ranges, an ADC node, and a bridge pin whose KSPROPERTY_JACK_DESCRIPTION
 * says whether something is plugged in. The endpoint is there ("active")
 * while a source sends sound, "unplugged" otherwise; a change is told with
 * KSEVENT_PINCAPS_JACKINFOCHANGE.
 *
 * The pin takes 32 to 192 kHz, 2 channels, 16, 24 or 32 bits. Its rate is the
 * client's and stays; a source with another rate is converted (audio_math.c),
 * so a rate change of the source never invalidates a running recording.
 *
 * Written from the Microsoft AVStream and audio driver documentation.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "hdmirx.h"

static const GUID g_TypeAudio       = { STATIC_KSDATAFORMAT_TYPE_AUDIO };
static const GUID g_SubPcm          = { STATIC_KSDATAFORMAT_SUBTYPE_PCM };
static const GUID g_SpecWave        = { STATIC_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX };
static const GUID g_CatAudio        = { STATIC_KSCATEGORY_AUDIO };
static const GUID g_NodeLine        = { STATIC_KSNODETYPE_LINE_CONNECTOR };
static const GUID g_NodeAdc         = { STATIC_KSNODETYPE_ADC };
static const GUID g_SetPin          = { STATIC_KSPROPSETID_Pin };
static const GUID g_SetJack         = { STATIC_KSPROPSETID_Jack };
static const GUID g_SetAudio        = { STATIC_KSPROPSETID_Audio };
static const GUID g_EventPinCaps    = { STATIC_KSEVENTSETID_PinCapsChange };

/* {6E1D3A52-7C0B-4F8E-9D21-5B7A0C3E88F4}: the reference string in the INF */
static const GUID g_RefAudio =
    { 0x6e1d3a52, 0x7c0b, 0x4f8e, { 0x9d, 0x21, 0x5b, 0x7a, 0x0c, 0x3e, 0x88, 0xf4 } };

static const GUID g_FilterCategories[] = {
    { STATIC_KSCATEGORY_AUDIO },
    { STATIC_KSCATEGORY_CAPTURE },
};

#define AUD_PIN_STREAM      0
#define AUD_PIN_BRIDGE      1
#define AUD_NODE_ADC        0

/* ---- formats --------------------------------------------------------------- */

#define AUD_RANGE(bits)                                                     \
    {                                                                       \
        {                                                                   \
            sizeof(KSDATARANGE_AUDIO), 0, 0, 0,                             \
            { STATIC_KSDATAFORMAT_TYPE_AUDIO },                             \
            { STATIC_KSDATAFORMAT_SUBTYPE_PCM },                            \
            { STATIC_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX }                  \
        },                                                                  \
        2, (bits), (bits), HXA_RATE_MIN, HXA_RATE_MAX                       \
    }

static KSDATARANGE_AUDIO g_Ranges[] = { AUD_RANGE(16), AUD_RANGE(24), AUD_RANGE(32) };

static const PKSDATARANGE g_RangePtrs[] = {
    (PKSDATARANGE)&g_Ranges[0],
    (PKSDATARANGE)&g_Ranges[1],
    (PKSDATARANGE)&g_Ranges[2],
};

static KSDATARANGE g_BridgeRange = {
    sizeof(KSDATARANGE), 0, 0, 0,
    { STATIC_KSDATAFORMAT_TYPE_AUDIO },
    { STATIC_KSDATAFORMAT_SUBTYPE_ANALOG },
    { STATIC_KSDATAFORMAT_SPECIFIER_NONE }
};

static const PKSDATARANGE g_BridgeRangePtrs[] = { &g_BridgeRange };

/* The rate and container of a format this pin can deliver, or FALSE. */
static BOOLEAN
AudFormat(_In_reads_bytes_(Size) const KSDATAFORMAT *Format, _In_ ULONG Size,
          _Out_ ULONG *Rate, _Out_ ULONG *Bits)
{
    const WAVEFORMATEX *w;

    *Rate = 0;
    *Bits = 0;
    if (Size < sizeof(KSDATAFORMAT_WAVEFORMATEX) || Format->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX) ||
        Format->FormatSize > Size ||
        !IsEqualGUID(&Format->MajorFormat, &g_TypeAudio) ||
        !IsEqualGUID(&Format->Specifier, &g_SpecWave)) {
        return FALSE;
    }
    w = &((const KSDATAFORMAT_WAVEFORMATEX *)Format)->WaveFormatEx;
    if (w->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        const WAVEFORMATEXTENSIBLE *x = (const WAVEFORMATEXTENSIBLE *)w;

        if (Format->FormatSize < sizeof(KSDATAFORMAT) + sizeof(WAVEFORMATEXTENSIBLE) ||
            w->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX) ||
            !IsEqualGUID(&x->SubFormat, &g_SubPcm) ||
            x->Samples.wValidBitsPerSample > w->wBitsPerSample ||
            x->Samples.wValidBitsPerSample < 16) {
            return FALSE;
        }
    } else if (w->wFormatTag != WAVE_FORMAT_PCM) {
        return FALSE;
    }
    if (w->nChannels != 2 || !hxa_rate_supported(w->nSamplesPerSec) ||
        (w->wBitsPerSample != 16 && w->wBitsPerSample != 24 && w->wBitsPerSample != 32) ||
        w->nBlockAlign != w->wBitsPerSample / 8 * 2) {
        return FALSE;
    }
    *Rate = w->nSamplesPerSec;
    *Bits = w->wBitsPerSample;
    return TRUE;
}

/* ---- the streaming pin --------------------------------------------------------- */

typedef struct _HRX_AUD_PIN {
    PHRX_DEVICE Dev;
    ULONG       Rate;
    ULONG       Bits;
    ULONG       Block;
    LONG        Gen;
    ULONGLONG   Bytes;
} HRX_AUD_PIN, *PHRX_AUD_PIN;

static NTSTATUS
AudPinProcess(_In_ PKSPIN Pin)
{
    PHRX_AUD_PIN p = (PHRX_AUD_PIN)Pin->Context;
    PKSSTREAM_POINTER sp;

    if (p == NULL) {
        return STATUS_PENDING;
    }
    while ((sp = KsPinGetLeadingEdgeStreamPointer(Pin, KSSTREAM_POINTER_STATE_LOCKED)) != NULL) {
        ULONG frames = sp->OffsetOut.Remaining / p->Block, n;

        if (frames == 0) {
            /* the end of a buffer that is no multiple of a frame */
            KsStreamPointerAdvanceOffsetsAndUnlock(sp, 0, 0, TRUE);
            continue;
        }
        n = HrxAudRead(p->Dev, p->Gen, sp->OffsetOut.Data, frames, p->Bits);
        if (n == 0) {
            KsStreamPointerUnlock(sp, FALSE);
            break;
        }
        p->Bytes += (ULONGLONG)n * p->Block;
        /* a buffer goes back only when it is full */
        KsStreamPointerAdvanceOffsetsAndUnlock(sp, 0, n * p->Block, n == frames);
        if (n < frames) {
            break;
        }
    }
    return STATUS_PENDING;
}

static NTSTATUS
AudPinCreate(_In_ PKSPIN Pin, _In_ PIRP Irp)
{
    PHRX_DEVICE dev = (PHRX_DEVICE)KsGetDevice(Pin)->Context;
    PKSALLOCATOR_FRAMING_EX framing;
    PHRX_AUD_PIN p;
    NTSTATUS status;
    ULONG packet;

    UNREFERENCED_PARAMETER(Irp);
    if (dev->Aud.Thread == NULL) {
        return STATUS_DEVICE_NOT_READY;
    }
    p = (PHRX_AUD_PIN)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), HRX_POOL_TAG);
    if (p == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = KsAddItemToObjectBag(Pin->Bag, p, NULL);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(p, HRX_POOL_TAG);
        return status;
    }
    if (!AudFormat(Pin->ConnectionFormat, Pin->ConnectionFormat->FormatSize, &p->Rate, &p->Bits)) {
        return STATUS_NO_MATCH;
    }
    p->Dev = dev;
    p->Block = p->Bits / 8 * 2;

    /* suggest packets of 10 ms */
    packet = p->Rate / 100 * p->Block;
    status = KsEdit(Pin, &Pin->Descriptor, HRX_POOL_TAG);
    if (NT_SUCCESS(status)) {
        status = KsEdit(Pin, &((PKSPIN_DESCRIPTOR_EX)Pin->Descriptor)->AllocatorFraming, HRX_POOL_TAG);
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }
    framing = (PKSALLOCATOR_FRAMING_EX)Pin->Descriptor->AllocatorFraming;
    framing->FramingItem[0].FramingRange.Range.MinFrameSize = packet;
    framing->FramingItem[0].FramingRange.Range.MaxFrameSize = packet;

    Pin->Context = p;
    HrxWriteDiagDword(dev, L"AudPinRate", p->Rate);
    HrxWriteDiagDword(dev, L"AudPinBits", p->Bits);
    HRX_LOG("audio pin: %u Hz, %u bits", p->Rate, p->Bits);
    return STATUS_SUCCESS;
}

static NTSTATUS
AudPinClose(_In_ PKSPIN Pin, _In_ PIRP Irp)
{
    PHRX_AUD_PIN p = (PHRX_AUD_PIN)Pin->Context;

    UNREFERENCED_PARAMETER(Irp);
    if (p != NULL) {
        (VOID)HrxAudWant(p->Dev, NULL, 0);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
AudPinSetDataFormat(_In_ PKSPIN Pin, _In_opt_ PKSDATAFORMAT OldFormat,
                    _In_opt_ PKSMULTIPLE_ITEM OldAttributeList,
                    _In_ const KSDATARANGE *DataRange, _In_opt_ const KSATTRIBUTE_LIST *AttributeRange)
{
    PHRX_AUD_PIN p = (PHRX_AUD_PIN)Pin->Context;
    ULONG rate, bits;

    UNREFERENCED_PARAMETER(OldAttributeList);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(AttributeRange);

    if (!AudFormat(Pin->ConnectionFormat, Pin->ConnectionFormat->FormatSize, &rate, &bits)) {
        return STATUS_NO_MATCH;
    }
    if (OldFormat != NULL && p != NULL && (rate != p->Rate || bits != p->Bits)) {
        return STATUS_NO_MATCH;     /* another format is another pin */
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
AudPinSetDeviceState(_In_ PKSPIN Pin, _In_ KSSTATE ToState, _In_ KSSTATE FromState)
{
    PHRX_AUD_PIN p = (PHRX_AUD_PIN)Pin->Context;

    UNREFERENCED_PARAMETER(FromState);
    if (p == NULL) {
        return STATUS_SUCCESS;
    }
    if (ToState == KSSTATE_RUN) {
        p->Gen = HrxAudWant(p->Dev, Pin, p->Rate);
    } else {
        (VOID)HrxAudWant(p->Dev, NULL, 0);
        if (ToState == KSSTATE_STOP) {
            p->Bytes = 0;
        }
    }
    return STATUS_SUCCESS;
}

/* KS has matched the types; the rate comes from the source when it has one. */
static NTSTATUS
AudPinIntersect(_In_ PVOID Context, _In_ PIRP Irp, _In_ PKSP_PIN PinInstance,
                _In_ PKSDATARANGE CallerRange, _In_ PKSDATARANGE OurRange,
                _In_ ULONG BufferSize, _Out_writes_bytes_to_opt_(BufferSize, *DataSize) PVOID Data,
                _Out_ PULONG DataSize)
{
    const ULONG need = sizeof(KSDATAFORMAT) + sizeof(WAVEFORMATEXTENSIBLE);
    const KSDATARANGE_AUDIO *ours = (const KSDATARANGE_AUDIO *)OurRange;
    PKSFILTER filter = KsGetFilterFromIrp(Irp);
    PKSDATAFORMAT f;
    WAVEFORMATEXTENSIBLE *x;
    ULONG rate = 48000, bits, src;

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(PinInstance);

    *DataSize = 0;
    if (OurRange->FormatSize < sizeof(KSDATARANGE_AUDIO)) {
        return STATUS_NO_MATCH;
    }
    bits = ours->MaximumBitsPerSample;
    if (filter != NULL) {
        src = ((PHRX_DEVICE)KsFilterGetDevice(filter)->Context)->Aud.LastFs;
        if (hxa_rate_supported(src)) {
            rate = src;
        }
    }
    if (CallerRange->FormatSize >= sizeof(KSDATARANGE_AUDIO) &&
        IsEqualGUID(&CallerRange->Specifier, &g_SpecWave)) {
        const KSDATARANGE_AUDIO *c = (const KSDATARANGE_AUDIO *)CallerRange;

        if (c->MaximumChannels < 2 || c->MinimumBitsPerSample > bits || c->MaximumBitsPerSample < bits) {
            return STATUS_NO_MATCH;
        }
        if (rate < c->MinimumSampleFrequency || rate > c->MaximumSampleFrequency) {
            rate = c->MaximumSampleFrequency < 48000 ? 44100 : 48000;
            if (rate < c->MinimumSampleFrequency || rate > c->MaximumSampleFrequency) {
                return STATUS_NO_MATCH;
            }
        }
    }
    if (BufferSize == 0) {
        *DataSize = need;
        return STATUS_BUFFER_OVERFLOW;
    }
    if (BufferSize < need || Data == NULL) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    f = (PKSDATAFORMAT)Data;
    RtlZeroMemory(f, need);
    f->FormatSize = need;
    f->SampleSize = bits / 8 * 2;
    f->MajorFormat = g_TypeAudio;
    f->SubFormat = g_SubPcm;
    f->Specifier = g_SpecWave;
    x = (WAVEFORMATEXTENSIBLE *)(f + 1);
    x->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    x->Format.nChannels = 2;
    x->Format.nSamplesPerSec = rate;
    x->Format.wBitsPerSample = (WORD)bits;
    x->Format.nBlockAlign = (WORD)(bits / 8 * 2);
    x->Format.nAvgBytesPerSec = rate * x->Format.nBlockAlign;
    x->Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    x->Samples.wValidBitsPerSample = (WORD)(bits == 32 ? 24 : bits);
    x->dwChannelMask = KSAUDIO_SPEAKER_STEREO;
    x->SubFormat = g_SubPcm;
    *DataSize = need;
    return STATUS_SUCCESS;
}

/* ---- properties and the jack event ------------------------------------------------ */

static NTSTATUS
AudGetPosition(_In_ PIRP Irp, _In_ PKSIDENTIFIER Request, _Inout_ PVOID Data)
{
    PKSPIN pin = KsGetPinFromIrp(Irp);
    PKSAUDIO_POSITION pos = (PKSAUDIO_POSITION)Data;
    PHRX_AUD_PIN p = pin != NULL ? (PHRX_AUD_PIN)pin->Context : NULL;

    UNREFERENCED_PARAMETER(Request);
    if (p == NULL) {
        return STATUS_DEVICE_NOT_READY;
    }
    pos->PlayOffset = p->Bytes;
    pos->WriteOffset = p->Bytes;
    Irp->IoStatus.Information = sizeof(*pos);
    return STATUS_SUCCESS;
}

/* "Would you take this format?", without making a pin. */
static NTSTATUS
AudProposeFormat(_In_ PIRP Irp, _In_ PKSIDENTIFIER Request, _Inout_ PVOID Data)
{
    ULONG size = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG rate, bits;

    if (((PKSP_PIN)Request)->PinId != AUD_PIN_STREAM) {
        return STATUS_INVALID_PARAMETER;
    }
    return AudFormat((const KSDATAFORMAT *)Data, size, &rate, &bits) ? STATUS_SUCCESS : STATUS_NO_MATCH;
}

/* Room for one item after a KSMULTIPLE_ITEM; the size when none is given. */
static NTSTATUS
AudJackBuffer(_In_ PIRP Irp, _In_ PKSIDENTIFIER Request, _In_ ULONG Need)
{
    ULONG size = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;

    if (((PKSP_PIN)Request)->PinId != AUD_PIN_BRIDGE) {
        return STATUS_INVALID_PARAMETER;
    }
    if (size == 0) {
        Irp->IoStatus.Information = Need;
        return STATUS_BUFFER_OVERFLOW;
    }
    if (size < Need) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    Irp->IoStatus.Information = Need;
    return STATUS_SUCCESS;
}

static NTSTATUS
AudGetJack(_In_ PIRP Irp, _In_ PKSIDENTIFIER Request, _Inout_ PVOID Data)
{
    const ULONG need = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
    PKSFILTER filter = KsGetFilterFromIrp(Irp);
    PKSMULTIPLE_ITEM item = (PKSMULTIPLE_ITEM)Data;
    PKSJACK_DESCRIPTION jack;
    NTSTATUS status = AudJackBuffer(Irp, Request, need);

    if (status != STATUS_SUCCESS) {
        return status;
    }
    if (filter == NULL) {
        return STATUS_UNSUCCESSFUL;
    }
    item->Size = need;
    item->Count = 1;
    jack = (PKSJACK_DESCRIPTION)(item + 1);
    RtlZeroMemory(jack, sizeof(*jack));
    jack->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
    jack->ConnectionType = eConnTypeOtherDigital;
    jack->GeoLocation = eGeoLocRear;
    jack->GenLocation = eGenLocPrimaryBox;
    jack->PortConnection = ePortConnJack;
    jack->IsConnected = ((PHRX_DEVICE)KsFilterGetDevice(filter)->Context)->Aud.Jack != 0;
    return STATUS_SUCCESS;
}

static NTSTATUS
AudGetJack2(_In_ PIRP Irp, _In_ PKSIDENTIFIER Request, _Inout_ PVOID Data)
{
    const ULONG need = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION2);
    PKSMULTIPLE_ITEM item = (PKSMULTIPLE_ITEM)Data;
    PKSJACK_DESCRIPTION2 jack;
    NTSTATUS status = AudJackBuffer(Irp, Request, need);

    if (status != STATUS_SUCCESS) {
        return status;
    }
    item->Size = need;
    item->Count = 1;
    jack = (PKSJACK_DESCRIPTION2)(item + 1);
    jack->DeviceStateInfo = 0;
    jack->JackCapabilities = JACKDESC2_PRESENCE_DETECT_CAPABILITY;
    return STATUS_SUCCESS;
}

/*
 * The open filters. KS's own list may only be walked with the device mutex,
 * which the Stop dispatch may hold while it waits for the audio thread; this
 * one has a lock of its own.
 */
typedef struct _HRX_AUD_FILTER {
    LIST_ENTRY  Entry;
    PKSFILTER   Filter;
    PHRX_DEVICE Dev;
} HRX_AUD_FILTER, *PHRX_AUD_FILTER;

static NTSTATUS
AudFilterCreate(_In_ PKSFILTER Filter, _In_ PIRP Irp)
{
    PHRX_AUD_FILTER f;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Irp);
    f = (PHRX_AUD_FILTER)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*f), HRX_POOL_TAG);
    if (f == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = KsAddItemToObjectBag(Filter->Bag, f, NULL);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(f, HRX_POOL_TAG);
        return status;
    }
    f->Filter = Filter;
    f->Dev = (PHRX_DEVICE)KsFilterGetDevice(Filter)->Context;
    Filter->Context = f;
    ExAcquireFastMutex(&f->Dev->Aud.FilterLock);
    InsertTailList(&f->Dev->Aud.Filters, &f->Entry);
    ExReleaseFastMutex(&f->Dev->Aud.FilterLock);
    return STATUS_SUCCESS;
}

static NTSTATUS
AudFilterClose(_In_ PKSFILTER Filter, _In_ PIRP Irp)
{
    PHRX_AUD_FILTER f = (PHRX_AUD_FILTER)Filter->Context;

    UNREFERENCED_PARAMETER(Irp);
    if (f != NULL) {
        ExAcquireFastMutex(&f->Dev->Aud.FilterLock);
        RemoveEntryList(&f->Entry);
        ExReleaseFastMutex(&f->Dev->Aud.FilterLock);
        Filter->Context = NULL;
    }
    return STATUS_SUCCESS;
}

/* From the audio thread: the audio service reads the jack description again. */
VOID
HrxAudSendJackEvent(_In_ PHRX_DEVICE Dev)
{
    HRX_AUD *a = &Dev->Aud;
    PLIST_ENTRY e;

    ExAcquireFastMutex(&a->FilterLock);
    for (e = a->Filters.Flink; e != &a->Filters; e = e->Flink) {
        KsFilterGenerateEvents(CONTAINING_RECORD(e, HRX_AUD_FILTER, Entry)->Filter, &g_EventPinCaps,
                               KSEVENT_PINCAPS_JACKINFOCHANGE, 0, NULL, NULL, NULL);
    }
    ExReleaseFastMutex(&a->FilterLock);
}

/* ---- descriptors ------------------------------------------------------------------- */

static DEFINE_KSPROPERTY_TABLE(g_PinAudioItems) {
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_AUDIO_POSITION, AudGetPosition, sizeof(KSPROPERTY),
                           sizeof(KSAUDIO_POSITION), NULL, NULL, 0, NULL, NULL, 0),
};

static DEFINE_KSPROPERTY_SET_TABLE(g_PinPropertySets) {
    DEFINE_KSPROPERTY_SET(&g_SetAudio, ARRAYSIZE(g_PinAudioItems), g_PinAudioItems, 0, NULL),
};

static DEFINE_KSAUTOMATION_TABLE(g_PinAutomation) {
    DEFINE_KSAUTOMATION_PROPERTIES(g_PinPropertySets),
    DEFINE_KSAUTOMATION_METHODS_NULL,
    DEFINE_KSAUTOMATION_EVENTS_NULL
};

static DEFINE_KSPROPERTY_TABLE(g_FilterPinItems) {
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_PIN_PROPOSEDATAFORMAT, NULL, sizeof(KSP_PIN),
                           sizeof(KSDATAFORMAT), AudProposeFormat, NULL, 0, NULL, NULL, 0),
};

static DEFINE_KSPROPERTY_TABLE(g_FilterJackItems) {
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_JACK_DESCRIPTION, AudGetJack, sizeof(KSP_PIN), 0,
                           NULL, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_JACK_DESCRIPTION2, AudGetJack2, sizeof(KSP_PIN), 0,
                           NULL, NULL, 0, NULL, NULL, 0),
};

static DEFINE_KSPROPERTY_SET_TABLE(g_FilterPropertySets) {
    DEFINE_KSPROPERTY_SET(&g_SetPin, ARRAYSIZE(g_FilterPinItems), g_FilterPinItems, 0, NULL),
    DEFINE_KSPROPERTY_SET(&g_SetJack, ARRAYSIZE(g_FilterJackItems), g_FilterJackItems, 0, NULL),
};

static DEFINE_KSEVENT_TABLE(g_FilterPinCapsEvents) {
    DEFINE_KSEVENT_ITEM(KSEVENT_PINCAPS_JACKINFOCHANGE, sizeof(KSEVENTDATA), 0, NULL, NULL, NULL),
};

static DEFINE_KSEVENT_SET_TABLE(g_FilterEventSets) {
    DEFINE_KSEVENT_SET(&g_EventPinCaps, ARRAYSIZE(g_FilterPinCapsEvents), g_FilterPinCapsEvents),
};

static DEFINE_KSAUTOMATION_TABLE(g_FilterAutomation) {
    DEFINE_KSAUTOMATION_PROPERTIES(g_FilterPropertySets),
    DEFINE_KSAUTOMATION_METHODS_NULL,
    DEFINE_KSAUTOMATION_EVENTS(g_FilterEventSets)
};

static const KSPIN_DISPATCH g_PinDispatch = {
    AudPinCreate,           /* Create */
    AudPinClose,            /* Close */
    AudPinProcess,          /* Process */
    NULL,                   /* Reset */
    AudPinSetDataFormat,    /* SetDataFormat */
    AudPinSetDeviceState,   /* SetDeviceState */
    NULL,                   /* Connect */
    NULL,                   /* Disconnect */
    NULL,                   /* Clock */
    NULL,                   /* Allocator */
};

static DECLARE_SIMPLE_FRAMING_EX(
    g_PinFraming,
    STATIC_KSMEMORY_TYPE_KERNEL_NONPAGED,
    KSALLOCATOR_REQUIREMENTF_SYSTEM_MEMORY | KSALLOCATOR_REQUIREMENTF_PREFERENCES_ONLY,
    8,
    FILE_LONG_ALIGNMENT,
    1280,                   /* 10 ms of 32 kHz, 16 bits */
    15360);                 /* 10 ms of 192 kHz, 32 bits */

static const KSPIN_DESCRIPTOR_EX g_PinDescriptors[] = {
    {
        &g_PinDispatch,
        &g_PinAutomation,
        {
            0, NULL,                        /* Interfaces: standard streaming */
            0, NULL,                        /* Mediums: default */
            ARRAYSIZE(g_RangePtrs), g_RangePtrs,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_SINK,
            &g_CatAudio,                    /* Category */
            NULL,                           /* Name */
            0                               /* Reserved */
        },
        KSPIN_FLAG_PROCESS_IN_RUN_STATE_ONLY | KSPIN_FLAG_DO_NOT_INITIATE_PROCESSING |
            KSPIN_FLAG_CRITICAL_PROCESSING,
        1,                                  /* InstancesPossible */
        0,                                  /* InstancesNecessary */
        &g_PinFraming,
        AudPinIntersect,
    },
    {
        NULL,                               /* Dispatch: a bridge pin is never made */
        NULL,
        {
            0, NULL,
            0, NULL,
            ARRAYSIZE(g_BridgeRangePtrs), g_BridgeRangePtrs,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_BRIDGE,
            &g_NodeLine,                    /* Category: a line connector */
            NULL,
            0
        },
        0,
        0,
        0,
        NULL,
        NULL,
    },
};

static const KSNODE_DESCRIPTOR g_Nodes[] = {
    { NULL, &g_NodeAdc, NULL },
};

/* node pins as the port class numbers them: 1 in, 0 out */
static const KSTOPOLOGY_CONNECTION g_Connections[] = {
    { KSFILTER_NODE, AUD_PIN_BRIDGE, AUD_NODE_ADC, 1 },
    { AUD_NODE_ADC, 0, KSFILTER_NODE, AUD_PIN_STREAM },
};

static const KSFILTER_DISPATCH g_FilterDispatch = {
    AudFilterCreate,        /* Create */
    AudFilterClose,         /* Close */
    NULL,                   /* Process */
    NULL,                   /* Reset */
};

const KSFILTER_DESCRIPTOR HrxAudFilterDescriptor = {
    &g_FilterDispatch,
    &g_FilterAutomation,
    KSFILTER_DESCRIPTOR_VERSION,
    0,                                      /* Flags */
    &g_RefAudio,                            /* ReferenceGuid */
    ARRAYSIZE(g_PinDescriptors), sizeof(KSPIN_DESCRIPTOR_EX), g_PinDescriptors,
    ARRAYSIZE(g_FilterCategories), g_FilterCategories,
    ARRAYSIZE(g_Nodes), sizeof(KSNODE_DESCRIPTOR), g_Nodes,
    ARRAYSIZE(g_Connections), g_Connections,
    NULL,                                   /* ComponentId */
};
