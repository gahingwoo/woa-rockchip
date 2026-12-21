#include "driver.h"

/*
 * The transfer buffers are mapped here, at PASSIVE_LEVEL, before the
 * transfer starts. The ISR only ever touches the addresses saved in
 * pDevice->seg[]. MmGetSystemAddressForMdlSafe may allocate system PTEs
 * and must not run above DISPATCH_LEVEL; calling it from the ISR (as this
 * driver used to) runs the system PTE allocator at DIRQL. The mappings
 * belong to the MDLs and are torn down by whoever unlocks them (SpbCx or
 * the framework) when the request completes.
 */
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
MdlChainMap(
	PRK3XI2C_CONTEXT pDevice,
	PMDL pMdlChain,
	size_t Length)
{
	PMDL mdl = pMdlChain;
	size_t total = 0;
	ULONG n = 0;

	pDevice->segCount = 0;

	while (mdl != NULL && total < Length) {
		size_t count = MmGetMdlByteCount(mdl);

		if (count != 0) {
			PUCHAR va;

			if (n == RK3X_MAX_SEGS)
				return STATUS_INSUFFICIENT_RESOURCES;
			va = (PUCHAR)MmGetSystemAddressForMdlSafe(mdl,
				NormalPagePriority | MdlMappingNoExecute);
			if (va == NULL)
				return STATUS_INSUFFICIENT_RESOURCES;
			pDevice->seg[n].va = va;
			pDevice->seg[n].len = count;
			n++;
			total += count;
		}
		mdl = mdl->Next;
	}

	if (total < Length)
		return STATUS_INFO_LENGTH_MISMATCH;

	pDevice->segCount = n;
	return STATUS_SUCCESS;
}

/* ISR safe: no Mm calls, only the addresses MdlChainMap saved. */
static PUCHAR SegByte(PRK3XI2C_CONTEXT pDevice, size_t Index)
{
	for (ULONG i = 0; i < pDevice->segCount; i++) {
		if (Index < pDevice->seg[i].len)
			return pDevice->seg[i].va + Index;
		Index -= pDevice->seg[i].len;
	}
	return NULL;
}

NTSTATUS
SegGetByte(
	PRK3XI2C_CONTEXT pDevice,
	size_t Index,
	UCHAR* pByte)
{
	PUCHAR p = SegByte(pDevice, Index);

	if (p == NULL)
		return STATUS_INFO_LENGTH_MISMATCH;
	*pByte = *p;
	return STATUS_SUCCESS;
}

NTSTATUS
SegSetByte(
	PRK3XI2C_CONTEXT pDevice,
	size_t Index,
	UCHAR Byte)
{
	PUCHAR p = SegByte(pDevice, Index);

	if (p == NULL)
		return STATUS_INFO_LENGTH_MISMATCH;
	*p = Byte;
	return STATUS_SUCCESS;
}
