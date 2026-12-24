/*
 * uarttest.c - rk3xuart's interrupt handler, uart.c as it is, on a small
 * DesignWare UART: what arrives comes out again in order, and every
 * interrupt it raises goes away, also the character timeout with an empty
 * FIFO that Linux works around in 8250_dw.c ("Avoid too much work from
 * bogus rx timeout interrupt").
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include "../../drivers/serial/rk3xuart/uart.c"

static int failures;
static unsigned long checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: ", __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t regs[0x100], fifo[64];
static unsigned level;
static int timeout;             /* the line, until RBR is read */

uint32_t stub_read(const volatile void *a)
{
    switch ((const volatile uint8_t *)a - regs) {
    case UART_RBR: {
        uint8_t c = fifo[0];
        if (level) memmove(fifo, fifo + 1, --level);
        timeout = level && level < 16;
        return c;
    }
    case UART_LSR: return LSR_THRE | LSR_TEMT | (level ? LSR_DR : 0);
    case UART_IIR: return 0xC0 | (level >= 16 ? IIR_RDA : timeout ? IIR_TIMEOUT : IIR_NONE);
    case UART_SRR: return 0;
    }
    return 0;
}
void stub_write(volatile void *a, uint32_t v)
{
    if ((volatile uint8_t *)a - regs == UART_SRR && (v & SRR_RFR)) level = 0;   /* the timeout stays */
}

static RKU_DEVICE dev;
PRKU_DEVICE RkuGetDevice(PVOID o) { (void)o; return &dev; }
static RKU_PIO_CONTEXT pio = { &dev };
PRKU_PIO_CONTEXT RkuGetPioContext(PVOID o) { (void)o; return &pio; }

static void arrive(unsigned n, uint8_t first)
{
    while (n-- && level < sizeof(fifo)) fifo[level++] = first++;
    timeout = level && level < 16;
}

int main(void)
{
    UCHAR out[64];
    unsigned n, i;

    dev.Regs = regs;
    for (n = 1; n <= 64; n++) {
        arrive(n, (uint8_t)n);
        CHECK(RkuEvtIsr(NULL, 0), "%u bytes: not claimed", n);
        CHECK(level == 0 && !timeout, "%u bytes: %u left, interrupt %d", n, level, timeout);
        CHECK(RkuEvtRxReadBuffer(NULL, out, sizeof(out)) == n, "%u bytes read", n);
        for (i = 0; i < n && out[i] == (uint8_t)(n + i); i++)
            ;
        CHECK(i == n, "%u bytes: wrong at %u", n, i);
    }
    CHECK(!RkuEvtIsr(NULL, 0), "claims an interrupt that is not there");

    /* the FIFO is purged just before the timeout is served */
    arrive(3, 1);
    RkuPurgeFifos(&dev, TRUE, FALSE);
    CHECK(timeout && level == 0, "model");
    CHECK(RkuEvtIsr(NULL, 0), "timeout with an empty FIFO: not claimed");
    CHECK(!timeout, "timeout with an empty FIFO: the interrupt stays for ever");
    CHECK(RkuEvtRxReadBuffer(NULL, out, sizeof(out)) == 0, "a byte out of nothing");

    printf("uarttest: %lu checks, %d failed\n", checks, failures);
    return failures != 0;
}
