/*++

Copyright (c) Microsoft Corporation All Rights Reserved

Module Name:

    hw.h

Abstract:

    Declaration of Simple Audio Sample HW class. 
    Simple Audio Sample HW has an array for storing mixer and volume settings
    for the topology.
--*/

#ifndef _CSAUDIORK3X_HW_H_
#define _CSAUDIORK3X_HW_H_

// What the display driver says of the HDMI monitor (hdmisink.cpp).
#include "../../../../include/rk_hdmi_sink.h"

typedef enum {
    CSAudioEndpointTypeDSP,
    CSAudioEndpointTypeSpeaker,
    CSAudioEndpointTypeHeadphone,
    CSAudioEndpointTypeMicArray,
    CSAudioEndpointTypeMicJack
} CSAudioEndpointType;

typedef enum {
    CSAudioEndpointRegister,
    CSAudioEndpointStart,
    CSAudioEndpointStop,
    CSAudioEndpointOverrideFormat,
    //
    // Sent by a codec driver (es8323.sys for RKCP8388): the jack of
    // endpointType is now plugged (jackState.connected = 1) or not (0).
    // Appended, so the values above keep their numbers.
    //
    CSAudioEndpointJackState
} CSAudioEndpointRequest;

typedef struct CSAUDIOFORMATOVERRIDE {
    UINT16 channels;
    UINT16 frequency;
    UINT16 bitsPerSample;
    UINT16 validBitsPerSample;
    BOOL force32BitOutputContainer;
} CsAudioFormatOverride;

typedef struct CSAUDIOJACKSTATE {
    UINT32 connected;
} CsAudioJackState;

typedef struct CSAUDIOARG {
    UINT32 argSz;
    CSAudioEndpointType endpointType;
    CSAudioEndpointRequest endpointRequest;
    union {
        CsAudioFormatOverride formatOverride;
        CsAudioJackState jackState;
    };
} CsAudioArg, * PCsAudioArg;

#define USERKHW 1

#if USERKHW
#include "rk3x.h"
#include "sai.h"
#include <pl330dma.h>

union baseaddr {
    PVOID Base;
    UINT8* baseptr;
};

typedef struct _PCI_BAR {
    union baseaddr Base;
    PHYSICAL_ADDRESS PhysAddr;
    ULONG Len;
} PCI_BAR, * PPCI_BAR;

struct rk_stream {
    UINT32 bufferBytes;
    UINT32 startOffset;     // where this run started in the buffer
    BOOLEAN isActive;

    PHYSICAL_ADDRESS bufferBaseAddress;
    BOOLEAN recording;
    HANDLE dmaThread;
};

// Counters for diag_save() (hw.cpp), per direction.  Diagnostics only.
struct rk_diag {
    ULONG programCalls;
    ULONG programStatus;        // NTSTATUS of the last rk3x_program_dma
    ULONG getChannelNull;
    ULONG submitStatus;         // NTSTATUS of the last SubmitAudioDMA
    ULONG bufferPhysHigh;
    ULONG bufferPhysLow;
    ULONG bufferBytes;
    ULONG playCalls;
    ULONG playNoThread;
    ULONG playAlreadyActive;
    ULONG playStarted;
    ULONG stopCalls;
    ULONG freeChannelFail;
};

#include "adsp.h"

#define JACK_TPLG "i2s-jack"
#define HDMI_TPLG "hdmi"
#define DP_TPLG "dp"
// I2S/TDM to a codec that drives a speaker only (TaishanPi 1M: RK809 class D).
// One render endpoint, Speakers; no capture endpoint.
#define SPEAKER_TPLG "i2s-speaker"

#endif

//=============================================================================
// Defines
//=============================================================================
// BUGBUG we should dynamically allocate this...
#define MAX_TOPOLOGY_NODES      20

//=============================================================================
// Classes
//=============================================================================
///////////////////////////////////////////////////////////////////////////////
// CCsAudioRk3xHW
// This class represents virtual Simple Audio Sample HW. An array representing volume
// registers and mute registers.

class CCsAudioRk3xHW
{
public:
    int CsAudioArg2;
    void CSAudioAPICalled(CsAudioArg arg);

    //
    // Headphone jack presence (csaudioapi.cpp).  The codec driver reports
    // it through the CsAudio callback; the headphone topology miniport of
    // the SAI endpoint registers its port events here, so a change raises
    // KSEVENT_PINCAPS_JACKINFOCHANGE on its bridge pin.  Until the codec
    // reports, the jack reads as plugged, as it always did.
    //
    void jack_register(_In_ PPORTEVENTS portEvents, _In_ ULONG pinId);
    void jack_unregister(_In_ PPORTEVENTS portEvents);
    BOOLEAN jack_connected();

    //
    // HDMI monitor presence and name (hdmisink.cpp), from the display
    // driver (wddm-mali) through \Callback\RkHdmiSink0.  The HDMI
    // topology reads them; a change goes through jack_report.  Until the
    // display driver answers the endpoint stays connected.
    //
    BOOLEAN hdmi_sink_info(_Out_ PKSJACK_SINK_INFORMATION info);
    BOOLEAN hdmi_known();
    // From the callback, at any IRQL up to DISPATCH_LEVEL: keeps the
    // state and queues hdmi_apply.
    void hdmi_take(_In_ const RK_HDMI_SINK_STATE* state);
    // The work item, PASSIVE_LEVEL: the jack event and the diagnostics.
    void hdmi_apply();

private:
    PCALLBACK_OBJECT hdmiObj;
    PVOID hdmiReg;
    KSPIN_LOCK hdmiLock;            // hdmiSink, hdmiDirty, hdmiQueued, hdmiForce
    RK_HDMI_SINK_STATE hdmiSink;    // Version 0: unknown
    ULONG hdmiPort;                 // HdmiPort, RK_HDMI_SINK_PORT_*
    ULONG hdmiUpdates;
    // A callback in progress and a queued work item each hold one;
    // hdmi_close waits for them.
    EX_RUNDOWN_REF hdmiRundown;
    PIO_WORKITEM hdmiWork;
    BOOLEAN hdmiRanDown;            // hdmi_close ran: reinitialise before the next open
    BOOLEAN hdmiDirty;              // a state the work item has not applied
    BOOLEAN hdmiQueued;             // the work item is queued or running
    BOOLEAN hdmiForce;              // another monitor since the last event
    NTSTATUS hdmi_open();
    void hdmi_close();

private:
    KGUARDED_MUTEX jackLock;
    PPORTEVENTS jackPortEvents;     // not referenced: the miniport unregisters first
    ULONG jackPinId;
    BOOLEAN jackIsConnected;
    BOOLEAN jackReported;
    ULONG jackReports;
    ULONG jackEvents;
    void jack_report(BOOLEAN connected, BOOLEAN force = FALSE);
    void jack_diag_save();

private:
    PCALLBACK_OBJECT CSAudioAPICallback;
    PVOID CSAudioAPICallbackObj;

    NTSTATUS CSAudioAPIInit();
    NTSTATUS CSAudioAPIDeinit();
    CSAudioEndpointType GetCSAudioEndpoint(eDeviceType deviceType);
    eDeviceType GetDeviceType(CSAudioEndpointType endpointType);

protected:
    LONG                        m_PeakMeterControls[MAX_TOPOLOGY_NODES];
    ULONG                       m_ulMux;            // Mux selection
    BOOL                        m_bDevSpecific;
    INT                         m_iDevSpecific;
    UINT                        m_uiDevSpecific;
#if USERKHW
    WDFDEVICE m_wdfDevice;
    RKDSP_BUS_INTERFACE m_rkdspInterface;
    PCI_BAR m_MMIO;
    PL330DMA_INTERFACE_STANDARD m_DMAInterface;

    //
    // pl330dma can go while this driver runs: disabled in Device Manager,
    // or updated. Its interface is only a table of functions in its image,
    // so it may be used only while the device behind it is there (dma.cpp).
    //
    WDFIOTARGET dmaTarget;
    KGUARDED_MUTEX dmaLock;         // the three below, and a channel being taken
    BOOLEAN dmaReady;               // m_DMAInterface may be used
    BOOLEAN dmaGone;                // it went away since dmaTarget was opened
    KMUTEX dmaConnectLock;          // one connectDMA at a time

public:
    NTSTATUS dma_query_remove();
    void dma_removed();

    RK_TPLG rkTPLG;
    BOOLEAN isJack;
    BOOLEAN isHdmi;     // "hdmi" topology
    BOOLEAN isSai;      // RK3576 SAI instead of the RK3588 I2S/TDM block
    PDEVICE_OBJECT diagPdo;     // set by CAdapterCommon::Init; NULL = no diag
    void diag_event(BOOLEAN capture, ULONG id, ULONG value);

protected:
    struct rk_stream outputStream;
    struct rk_stream inputStream;
    struct rk_diag outputDiag;
    struct rk_diag inputDiag;
    ULONG initCalls;
    ULONG evCount[2][DIAG_EV_COUNT];
    ULONG evLast[2][DIAG_EV_COUNT];
    void diag_save();

    UINT32 i2s_read32(UINT32 reg);
    void i2s_write32(UINT32 reg, UINT32 val);
    void i2s_update32(UINT32 reg, UINT32 mask, UINT32 val);
    void i2s_update32_isr(UINT32 reg, UINT32 mask, UINT32 val);
    KSPIN_LOCK regLock;         // i2s_update32

    NTSTATUS connectDMA();
    void disconnectDMA();

    // The reference that keeps the SAI's bus device in D0 (rk3xi2sbus:
    // WdfDeviceStopIdle, WdfDeviceResumeIdle): taken once, given back once.
    BOOLEAN busPowered;

    //
    // The registers, the interrupt and the DMA belong to the bus device and
    // to pl330dma, and are gone when this device has been removed; this
    // object lives on while a stream or a handle holds it. Whatever touches
    // the hardware is between hw_enter and hw_leave, which hw_quiesce ends.
    //
    EX_RUNDOWN_REF hwRundown;
    BOOLEAN interruptRegistered;
    BOOLEAN hw_enter() { return ExAcquireRundownProtection(&this->hwRundown); }
    void hw_leave() { ExReleaseRundownProtection(&this->hwRundown); }
    NTSTATUS init_hw();
    NTSTATUS deinit_hw();
    NTSTATUS play_hw(eDeviceType deviceType);
    NTSTATUS stop_hw(eDeviceType deviceType);
    NTSTATUS position_hw(eDeviceType deviceType, UINT32* linkPos, UINT64* linearPos);

    // SAI (RK3576), hw.cpp
    BOOLEAN sai_poll(UINT32 reg, UINT32 mask, UINT32 want);
    NTSTATUS sai_init();
    void sai_deinit();
    void sai_set_paths();
    void sai_play(eDeviceType deviceType);
    void sai_stop(eDeviceType deviceType);
    BOOLEAN sai_irq();
#endif

public:
    CCsAudioRk3xHW(_In_  PRKDSP_BUS_INTERFACE           AdspInterface, _In_ WDFDEVICE wdfDevice);
    ~CCsAudioRk3xHW();

    bool                        ResourcesValidated();

    void hw_quiesce();

    NTSTATUS rk3x_init();
    NTSTATUS rk3x_deinit();

    BOOLEAN rk3x_irq();

    struct rk_stream* rk_get_stream(eDeviceType deviceType);

    NTSTATUS rk3x_program_dma(eDeviceType deviceType, PMDL mdl, IPortWaveRTStream* stream, UINT32 byteCount, UINT32 startOffset);
    NTSTATUS rk3x_program_dma_inner(eDeviceType deviceType, PMDL mdl, IPortWaveRTStream* stream, UINT32 byteCount, UINT32 startOffset, struct rk_diag* diag);
    NTSTATUS rk3x_play(eDeviceType deviceType);
    NTSTATUS rk3x_stop(eDeviceType deviceType);
    NTSTATUS rk3x_current_position(eDeviceType deviceType, UINT32* linkPos, UINT64* linearPos);
    
    void                        MixerReset();
    BOOL                        bGetDevSpecific();
    void                        bSetDevSpecific
    (
        _In_  BOOL                bDevSpecific
    );
    INT                         iGetDevSpecific();
    void                        iSetDevSpecific
    (
        _In_  INT                 iDevSpecific
    );
    UINT                        uiGetDevSpecific();
    void                        uiSetDevSpecific
    (
        _In_  UINT                uiDevSpecific
    );
    ULONG                       GetMixerMux();
    void                        SetMixerMux
    (
        _In_  ULONG               ulNode
    );
    
    LONG                        GetMixerPeakMeter
    (   
        _In_  ULONG               ulNode,
        _In_  ULONG               ulChannel
    );

protected:
private:
};
typedef CCsAudioRk3xHW    *PCCsAudioRk3xHW;

#endif  // _CSAUDIORK3X_HW_H_
