/*
 * gpiotest.c - rk3xgpio.c as it is, on the registers of one v2 GPIO bank
 * (RK3566, RK3576, RK3588): each half of a 32-bit register has its own
 * address, and bits 31:16 of a write say which of bits 15:0 change.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include "../../drivers/gpio/rk3xgpio/rk3xgpio.c"

static int failures;
static unsigned long checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { if (failures++ < 20) { printf("FAIL line %d: ", __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } } while (0)

#define DR  0x00
#define DDR 0x08
#define VER 0x78
static uint32_t bank[0x100 / 4];
static void (*meanwhile)(void);     /* another processor, after the next register read */

uint32_t stub_read(const volatile void *a)
{
    uint32_t v = bank[(const volatile uint32_t *)a - bank];

    if (meanwhile) { void (*f)(void) = meanwhile; meanwhile = NULL; f(); }
    return v;
}
void stub_write(volatile void *a, uint32_t v)
{
    uint32_t *r = &bank[(volatile uint32_t *)a - bank];
    *r = (*r & ~(v >> 16)) | (v & (v >> 16));
}
static uint32_t reg(int off) { return bank[off / 4 + 1] << 16 | bank[off / 4]; }

PVOID MmMapIoSpaceEx(LARGE_INTEGER a, size_t n, ULONG p) { (void)a; (void)n; (void)p; return bank; }
ULONG WdfCmResourceListGetCount(WDFCMRESLIST l) { (void)l; return 2; }
PCM_PARTIAL_RESOURCE_DESCRIPTOR WdfCmResourceListGetDescriptor(WDFCMRESLIST l, ULONG i)
{
    static __typeof__(*(PCM_PARTIAL_RESOURCE_DESCRIPTOR)0) d[2];
    (void)l;
    d[0].Type = CmResourceTypeMemory; d[0].u.Memory.Length = 0x100;
    d[1].Type = CmResourceTypeInterrupt;
    return &d[i];
}

static SIM_GPIO_CONTEXT ctx;

static void setup(void)
{
    memset(bank, 0, sizeof(bank));
    bank[VER / 4] = GPIO_TYPE_V2_2;
    CHECK(RockchipGpioPrepareController(NULL, &ctx, NULL, NULL) == STATUS_SUCCESS, "prepare");
}
static void connect(PIN_NUMBER pin, GPIO_CONNECT_IO_PINS_MODE mode)
{
    GPIO_CONNECT_IO_PINS_PARAMETERS p = { 0, &pin, 1, mode };
    CHECK(RockchipGpioConnectIoPins(&ctx, &p) == STATUS_SUCCESS, "connect");
}
static void disconnect(PIN_NUMBER pin, GPIO_CONNECT_IO_PINS_MODE mode)
{
    GPIO_DISCONNECT_IO_PINS_PARAMETERS p = { 0, &pin, 1, mode, { 0 } };
    CHECK(RockchipGpioDisconnectIoPins(&ctx, &p) == STATUS_SUCCESS, "disconnect");
}
static void drive(PIN_NUMBER pin, int high)
{
    GPIO_WRITE_PINS_MASK_PARAMETERS p = { 0, high ? 1ull << pin : 0, high ? 0 : 1ull << pin };
    CHECK(RockchipGpioWriteGpioPins(&ctx, &p) == STATUS_SUCCESS, "write");
}

/* the other processor: an edge on pin 5, an ActiveBoth interrupt */
static void edge(void)
{
    GPIO_ENABLE_INTERRUPT_PARAMETERS p = { 0, 5, Latched, InterruptActiveLow };
    (void)RockchipGpioReconfigureInterrupt(&ctx, &p);
}
/* and a program that switches pin 7 on */
static void led(void) { drive(7, 1); }

static int after;
static void pin9(void)
{
    if (after-- > 0) { meanwhile = pin9; return; }
    connect(9, ConnectModeOutput);
}

int main(void)
{
    /* every pin on its own, both halves */
    for (PIN_NUMBER i = 0; i < 32; i++) {
        setup();
        connect(i, ConnectModeOutput);
        CHECK(reg(DDR) == 1u << i, "output %u: %08x", i, reg(DDR));
        drive(i, 1);
        CHECK(reg(DR) == 1u << i, "high %u: %08x", i, reg(DR));
        connect((PIN_NUMBER)((i + 1) % 32), ConnectModeOutput);
        drive((PIN_NUMBER)((i + 1) % 32), 1);
        drive(i, 0);
        CHECK(reg(DR) == 1u << (i + 1) % 32, "low %u: %08x", i, reg(DR));
        connect(i, ConnectModeInput);
        CHECK(reg(DDR) == 1u << (i + 1) % 32, "input %u: %08x", i, reg(DDR));
    }

    /* a pin is connected while an interrupt changes the direction register */
    setup();
    connect(5, ConnectModeInput);
    meanwhile = edge;
    connect(9, ConnectModeOutput);
    CHECK(reg(DDR) == 1u << 9, "direction %08x", reg(DDR));
    /* the interrupt is at one of its reads when the pin is connected */
    for (int at = 0; at < 8; at++) {
        setup();
        after = at;
        meanwhile = pin9;
        edge();
        if (meanwhile) { after = 0; meanwhile = NULL; pin9(); }
        CHECK(reg(DDR) == 1u << 9, "direction %08x, interrupt at read %d", reg(DDR), at);
    }

    /* a pin is given back while a program switches another one */
    setup();
    connect(7, ConnectModeOutput);
    connect(9, ConnectModeOutput);
    meanwhile = led;
    disconnect(9, ConnectModeOutput);
    if (meanwhile) { meanwhile = NULL; led(); }
    CHECK(reg(DR) == 1u << 7, "levels %08x", reg(DR));

    /* given back: an output is low, an input is never driven */
    setup();
    connect(9, ConnectModeOutput);
    drive(9, 1);
    disconnect(9, ConnectModeOutput);
    CHECK(reg(DDR) == 1u << 9 && reg(DR) == 0, "output given back: DDR %08x DR %08x", reg(DDR), reg(DR));
    connect(4, ConnectModeInput);
    disconnect(4, ConnectModeInput);
    CHECK(reg(DDR) == 1u << 9, "an input given back is driven: DDR %08x", reg(DDR));

    /* opened for reading and writing, as a pin of the 40-pin header can be */
    setup();
    connect(6, (GPIO_CONNECT_IO_PINS_MODE)(ConnectModeInput | ConnectModeOutput));
    CHECK(reg(DDR) == 0, "driven before the first write: DDR %08x", reg(DDR));
    drive(6, 1);
    CHECK(reg(DDR) == 1u << 6 && reg(DR) == 1u << 6, "written, and not driven: DDR %08x DR %08x", reg(DDR), reg(DR));
    disconnect(6, (GPIO_CONNECT_IO_PINS_MODE)(ConnectModeInput | ConnectModeOutput));
    CHECK(reg(DR) == 0, "left on: DR %08x", reg(DR));
    setup();
    connect(6, (GPIO_CONNECT_IO_PINS_MODE)(ConnectModeInput | ConnectModeOutput));
    disconnect(6, (GPIO_CONNECT_IO_PINS_MODE)(ConnectModeInput | ConnectModeOutput));
    CHECK(reg(DDR) == 0, "only read, and driven when it is given back: DDR %08x", reg(DDR));

    printf("gpiotest: %lu checks, %d failed\n", checks, failures);
    return failures != 0;
}
