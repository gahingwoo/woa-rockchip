;
; cache.asm - data cache maintenance for the capture buffers
;
; The receiver's DMA is not cache coherent (_CCA 0) and the capture buffers
; are cacheable, so the CPU must not see lines it cached before the DMA
; wrote, and no dirty line may be written back over DMA data. DC CIVAC
; (clean and invalidate by VA to the point of coherency) does both: a
; clean line is dropped, a dirty one is written back first. The buffers
; are only ever read by the CPU after the one clean at allocation, so in
; practice every line is clean and this is an invalidate.
;
; Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
; SPDX-License-Identifier: GPL-2.0-only
;

    AREA |.text|, CODE, READONLY

    EXPORT HrxDcacheCleanInvalidate

; VOID HrxDcacheCleanInvalidate(PVOID Va, SIZE_T Length)
HrxDcacheCleanInvalidate PROC
    cbz     x1, done
    add     x1, x0, x1              ; end
    mrs     x2, ctr_el0
    ubfx    x2, x2, #16, #4         ; DminLine: log2 of the line size in words
    mov     x3, #4
    lsl     x3, x3, x2              ; line size in bytes
    sub     x4, x3, #1
    bic     x0, x0, x4              ; first line
loop
    dc      civac, x0
    add     x0, x0, x3
    cmp     x0, x1
    b.lo    loop
    dsb     sy
done
    ret
    ENDP

    END
