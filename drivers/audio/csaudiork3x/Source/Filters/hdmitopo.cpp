/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    hdmitopo.cpp

Abstract:

    Implementation of topology miniport for the hdmi
--*/

#pragma warning (disable : 4127)

#include "definitions.h"
#include "endpoints.h"
#include "mintopo.h"
#include "hdmitopo.h"
#include "hdmitoptable.h"


#ifndef JACKDESC2_PRESENCE_DETECT_CAPABILITY
#define JACKDESC2_PRESENCE_DETECT_CAPABILITY 0x00000001
#endif

#pragma code_seg("PAGE")
//=============================================================================
// KSPROPERTY_JACK_SINK_INFO on the bridge pin: KSJACK_SINK_INFORMATION
// (Microsoft Learn), the monitor's name in SinkDescription.  Not found
// while the display driver has reported nothing or no monitor is there.
static NTSTATUS
PropertyHandler_HdmiSinkInfo
(
    _In_ PPCPROPERTY_REQUEST      PropertyRequest,
    _In_ PCMiniportTopology       pMiniport
)
{
    PAGED_CODE();

    ULONG nPinId;

    if (PropertyRequest->InstanceSize < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;
    nPinId = *(PULONG(PropertyRequest->Instance));
    if (nPinId != KSPIN_TOPO_LINEOUT_DEST)
        return STATUS_INVALID_DEVICE_REQUEST;

    if (PropertyRequest->Verb & KSPROPERTY_TYPE_BASICSUPPORT)
    {
        return PropertyHandler_BasicSupport(
            PropertyRequest,
            KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_GET,
            VT_ILLEGAL);
    }
    if (PropertyRequest->ValueSize == 0)
    {
        PropertyRequest->ValueSize = sizeof(KSJACK_SINK_INFORMATION);
        return STATUS_BUFFER_OVERFLOW;
    }
    if (PropertyRequest->ValueSize < sizeof(KSJACK_SINK_INFORMATION))
        return STATUS_BUFFER_TOO_SMALL;
    if (!(PropertyRequest->Verb & KSPROPERTY_TYPE_GET))
        return STATUS_INVALID_DEVICE_REQUEST;

    KSJACK_SINK_INFORMATION info;
    if (!pMiniport->HdmiSinkInfo(&info))
        return STATUS_NOT_FOUND;
    RtlCopyMemory(PropertyRequest->Value, &info, sizeof(info));
    PropertyRequest->ValueSize = sizeof(info);
    return STATUS_SUCCESS;
}

//=============================================================================
NTSTATUS
PropertyHandler_HdmiTopoFilter
(
    _In_ PPCPROPERTY_REQUEST      PropertyRequest
)
/*++

Routine Description:

  Redirects property request to miniport object

Arguments:

  PropertyRequest -

Return Value:

  NT status code.

--*/
{
    PAGED_CODE();

    ASSERT(PropertyRequest);

    DPF_ENTER(("[PropertyHandler_HdmiTopoFilter]"));

    // PropertryRequest structure is filled by portcls. 
    // MajorTarget is a pointer to miniport object for miniports.
    //
    NTSTATUS            ntStatus = STATUS_INVALID_DEVICE_REQUEST;
    PCMiniportTopology  pMiniport = (PCMiniportTopology)PropertyRequest->MajorTarget;

    if (IsEqualGUIDAligned(*PropertyRequest->PropertyItem->Set, KSPROPSETID_Jack))
    {
        // IsConnected: the monitor is there and takes audio, as the display
        // driver reports it; connected while it has not (hdmisink.cpp).
        KSJACK_DESCRIPTION  jack = HdmiJackDescBridge;
        PKSJACK_DESCRIPTION jackDescriptions[] = { NULL, &jack };

        jack.IsConnected = pMiniport->IsJackConnected();

        if (PropertyRequest->PropertyItem->Id == KSPROPERTY_JACK_DESCRIPTION)
        {
            ntStatus = pMiniport->PropertyHandlerJackDescription(
                PropertyRequest,
                ARRAYSIZE(jackDescriptions),
                jackDescriptions
            );
        }
        else if (PropertyRequest->PropertyItem->Id == KSPROPERTY_JACK_DESCRIPTION2)
        {
            ntStatus = pMiniport->PropertyHandlerJackDescription2(
                PropertyRequest,
                ARRAYSIZE(jackDescriptions),
                jackDescriptions,
                pMiniport->HdmiKnown() ? JACKDESC2_PRESENCE_DETECT_CAPABILITY : 0
            );
        }
        else if (PropertyRequest->PropertyItem->Id == KSPROPERTY_JACK_SINK_INFO)
        {
            ntStatus = PropertyHandler_HdmiSinkInfo(PropertyRequest, pMiniport);
        }
    }

    return ntStatus;
} // PropertyHandler_HdmiTopoFilter

//=============================================================================
NTSTATUS
PropertyHandler_HdmiTopology
(
    _In_ PPCPROPERTY_REQUEST      PropertyRequest
)
/*++

Routine Description:

  Redirects property request to miniport object

Arguments:

  PropertyRequest -

Return Value:

  NT status code.

--*/
{
    PAGED_CODE();

    ASSERT(PropertyRequest);

    DPF_ENTER(("[PropertyHandler_HdmiTopology]"));

    // PropertryRequest structure is filled by portcls. 
    // MajorTarget is a pointer to miniport object for miniports.
    //
    PCMiniportTopology pMiniport = (PCMiniportTopology)PropertyRequest->MajorTarget;

    return pMiniport->PropertyHandlerGeneric(PropertyRequest);
} // PropertyHandler_HdmiTopology

//=============================================================================
#pragma code_seg()
NTSTATUS
EventHandler_HdmiJack
(
    _In_ PPCEVENT_REQUEST         EventRequest
)
/*++

Routine Description:

  KSEVENT_PINCAPS_JACKINFOCHANGE on the HDMI topology: the port keeps the
  list, CCsAudioRk3xHW::jack_report generates the event.  Not paged, see
  EventHandler_HeadphoneSaiJack.

--*/
{
    ASSERT(EventRequest);

    PCMiniportTopology pMiniport = (PCMiniportTopology)EventRequest->MajorTarget;

    switch (EventRequest->Verb)
    {
    case PCEVENT_VERB_SUPPORT:
        return STATUS_SUCCESS;

    case PCEVENT_VERB_ADD:
        if (EventRequest->EventEntry != NULL &&
            EventRequest->EventItem->Id == KSEVENT_PINCAPS_JACKINFOCHANGE)
        {
            pMiniport->AddEventToEventList(EventRequest->EventEntry);
            return STATUS_SUCCESS;
        }
        return STATUS_INVALID_PARAMETER;

    case PCEVENT_VERB_REMOVE:
        return STATUS_SUCCESS;

    default:
        return STATUS_INVALID_PARAMETER;
    }
} // EventHandler_HdmiJack

#pragma code_seg()
