#include "definitions.h"
#include "hw.h"

//
// The PL330's driver, by name, and its interface. The target stays open
// while the interface is in use: Windows asks before pl330dma goes (disabled
// or updated in Device Manager), and that is refused while a stream has one
// of its channels. Device Manager then asks for a restart. With no stream
// running it goes, and the next stream looks for the new one.
//

typedef struct _DMA_TARGET_CONTEXT {
	CCsAudioRk3xHW* hw;
} DMA_TARGET_CONTEXT, * PDMA_TARGET_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DMA_TARGET_CONTEXT, GetDmaTargetContext)

static EVT_WDF_IO_TARGET_QUERY_REMOVE DmaEvtQueryRemove;
static EVT_WDF_IO_TARGET_REMOVE_CANCELED DmaEvtRemoveCanceled;
static EVT_WDF_IO_TARGET_REMOVE_COMPLETE DmaEvtRemoveComplete;

static NTSTATUS DmaEvtQueryRemove(WDFIOTARGET target) {
	NTSTATUS status = GetDmaTargetContext(target)->hw->dma_query_remove();
	if (NT_SUCCESS(status)) {
		WdfIoTargetCloseForQueryRemove(target);
	}
	return status;
}

static VOID DmaEvtRemoveCanceled(WDFIOTARGET target) {
	// It stays after all: the next stream opens it again.
	UNREFERENCED_PARAMETER(target);
}

static VOID DmaEvtRemoveComplete(WDFIOTARGET target) {
	GetDmaTargetContext(target)->hw->dma_removed();
	WdfIoTargetClose(target);
}

NTSTATUS CCsAudioRk3xHW::dma_query_remove() {
	NTSTATUS status = STATUS_SUCCESS;

	KeAcquireGuardedMutex(&this->dmaLock);
	if (this->outputStream.dmaThread || this->inputStream.dmaThread) {
		status = STATUS_UNSUCCESSFUL;	// no: a stream is running
	}
	else {
		this->dmaReady = FALSE;
		this->dmaGone = TRUE;
	}
	KeReleaseGuardedMutex(&this->dmaLock);
	return status;
}

void CCsAudioRk3xHW::dma_removed() {
	KeAcquireGuardedMutex(&this->dmaLock);
	this->dmaReady = FALSE;
	this->dmaGone = TRUE;
	KeReleaseGuardedMutex(&this->dmaLock);
}

void CCsAudioRk3xHW::disconnectDMA() {
	KeAcquireGuardedMutex(&this->dmaLock);
	this->dmaReady = FALSE;
	KeReleaseGuardedMutex(&this->dmaLock);

	if (this->dmaTarget) {
		WdfIoTargetClose(this->dmaTarget);
		WdfObjectDelete(this->dmaTarget);
		this->dmaTarget = NULL;
	}
}

NTSTATUS CCsAudioRk3xHW::connectDMA() {
	WDF_OBJECT_ATTRIBUTES objectAttributes;
	WDF_IO_TARGET_OPEN_PARAMS openParams;
	PL330DMA_INTERFACE_STANDARD DmaInterface;
	DECLARE_UNICODE_STRING_SIZE(busDosDeviceName, 45);
	NTSTATUS status;

	if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
		return STATUS_INVALID_DEVICE_STATE;
	}

	// A mutex that leaves the APCs of file I/O on.
	KeWaitForSingleObject(&this->dmaConnectLock, Executive, KernelMode, FALSE, NULL);
	if (this->dmaReady) {
		KeReleaseMutex(&this->dmaConnectLock, FALSE);
		return STATUS_SUCCESS;
	}
	disconnectDMA();

	WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&objectAttributes, DMA_TARGET_CONTEXT);
	objectAttributes.ParentObject = this->m_wdfDevice;

	status = WdfIoTargetCreate(this->m_wdfDevice,
		&objectAttributes,
		&this->dmaTarget
	);
	if (!NT_SUCCESS(status))
	{
		DbgPrint("Error creating IoTarget object - 0x%x\n",
			status);
		this->dmaTarget = NULL;
		goto exit;
	}
	GetDmaTargetContext(this->dmaTarget)->hw = this;

	status = RtlUnicodeStringPrintf(&busDosDeviceName, L"\\DosDevices\\%hs", this->rkTPLG.dma_name);
	if (!NT_SUCCESS(status)) {
		DbgPrint("Error building symbolic link name - 0x%x\n",
			status);
		goto exit;
	}

	WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(
		&openParams,
		&busDosDeviceName,
		(GENERIC_READ | GENERIC_WRITE));

	openParams.ShareAccess = FILE_SHARE_READ | FILE_SHARE_WRITE;
	openParams.CreateDisposition = FILE_OPEN;
	openParams.FileAttributes = FILE_ATTRIBUTE_NORMAL;
	openParams.EvtIoTargetQueryRemove = DmaEvtQueryRemove;
	openParams.EvtIoTargetRemoveCanceled = DmaEvtRemoveCanceled;
	openParams.EvtIoTargetRemoveComplete = DmaEvtRemoveComplete;

	this->dmaGone = FALSE;
	status = WdfIoTargetOpen(this->dmaTarget, &openParams);
	if (!NT_SUCCESS(status))
	{
		DbgPrint("Error opening IoTarget object - 0x%x\n",
			status);
		goto exit;
	}

	RtlZeroMemory(&DmaInterface, sizeof(DmaInterface));
	status = WdfIoTargetQueryForInterface(this->dmaTarget,
		&GUID_PL330DMA_INTERFACE_STANDARD,
		(PINTERFACE)&DmaInterface,
		sizeof(DmaInterface),
		1,
		NULL);
	if (!NT_SUCCESS(status)) {
		DbgPrint("WdfFdoQueryForInterface failed 0x%x\n", status);
		goto exit;
	}

	KeAcquireGuardedMutex(&this->dmaLock);
	if (this->dmaGone) {
		status = STATUS_DEVICE_NOT_CONNECTED;
	}
	else {
		this->m_DMAInterface = DmaInterface;
		this->dmaReady = TRUE;
	}
	KeReleaseGuardedMutex(&this->dmaLock);

exit:
	if (!NT_SUCCESS(status)) {
		disconnectDMA();
	}
	KeReleaseMutex(&this->dmaConnectLock, FALSE);
	return status;
}
