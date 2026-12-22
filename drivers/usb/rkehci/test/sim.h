/*
 * sim.h - a simulated EHCI controller with USB devices, for the host test
 *
 * It reads and writes the same descriptor memory as ehci_core.c, one bus
 * transaction at a time, and may run between any two memory accesses of the
 * core. A transaction works on a copy of the queue head and is written back
 * later, as in hardware, so a queue head that is changed while the
 * controller has it shows up as lost or wrong data. The rules the core has
 * to keep are checked with CHECK where they can be broken.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ehci_core.h"

#define CHECK(c) do { if (!(c)) { \
        fprintf(stderr, "%s:%d: %s (test %s, seed %u, frame %u)\n", __FILE__, __LINE__, #c, \
                sim_test, sim_seed, sim_uframes / 8); \
        abort(); } } while (0)

extern const char *sim_test;
extern unsigned sim_seed, sim_uframes;

#define DESC_PA     0x10000000u
#define BOUNCE_PA   0x20000000u
/* four slots for each pipe, then 48 for each isochronous stream */
#define BOUNCE_ISO  (EHCI_PIPES * EHCI_BULK_SLOTS * EHCI_SLOT_BYTES)
#define BOUNCE_SIZE (BOUNCE_ISO + EHCI_ISO_PIPES * EHCI_ISO_SLOTS * EHCI_SLOT_BYTES)
#define CAPLEN      0x10u

extern EU8 sim_desc[EHCI_DESC_BYTES];
extern EU8 sim_bounce[BOUNCE_SIZE];

/* One endpoint of a simulated device. */
typedef struct {
    int      used;
    EU8      address, number, in, type, speed, hub, port;
    EU16     mps;
    EU8      toggle;            /* what the device expects or sends next */
    unsigned nak;               /* percent */
    unsigned xact;              /* percent of transactions that fail once */
    int      dead;              /* unplugged */
    int      halted;
    long     stall_at;          /* byte count at which it stalls, -1: never */
    unsigned short_at;          /* IN: end the transfer with a short packet here, 0: never */
    unsigned total;             /* bytes moved since the start */
    unsigned pending;           /* interrupt IN: reports waiting, 8 bytes each */
    unsigned last_uframe;       /* interrupt: when it was served last */
    unsigned max_gap;
    int      full;              /* IN: only ever sends full packets */
    int      overshoot;         /* IN: send one byte more than asked for */
    EU8      mult;              /* isochronous */
    int      full_iso;          /* IN: packets of the full size, not of any size */
    /* default pipe */
    EU8      setup[8];
    int      stage;             /* 0 idle, 1 after SETUP, 2 status done */
    unsigned ctl_done;
    EU8      out[EHCI_MAX_CONTROL];
} SIM_EP;

extern SIM_EP sim_eps[64];

SIM_EP *sim_add_ep(EU8 address, EU8 number, EU8 in, EU8 type, EU8 speed, EU16 mps);
EU8 sim_byte(unsigned stream, unsigned offset);     /* the data every IN endpoint sends */

/*
 * What an isochronous endpoint moved, by the micro-frame it did it in (the
 * start split's, through a translator): at sim_iso_log(e, time).
 */
#define SIM_ISO_LOG 8192
typedef struct {
    unsigned time;              /* + 1 */
    unsigned length;
    unsigned sum;
} SIM_ISO;
SIM_ISO *sim_iso_log(SIM_EP *e, unsigned time);
unsigned sim_sum(const EU8 *data, unsigned length);
unsigned sim_frame(void);       /* the frame number, not wrapped */
extern int sim_skip;            /* micro-frames in which the periodic schedule is not run */

void sim_reset(unsigned seed);
void sim_attach(int speed);     /* EHCI_SPEED_*, on port 1 */
void sim_detach(void);
void sim_lose_power(void);      /* the registers are at their defaults */
unsigned sim_random(unsigned n);
int  sim_irq(EU32 *status);     /* acknowledge and return the enabled status bits */
void sim_uframe(void);          /* 125 us of bus time */
EU32 sim_reg(EU32 op);
int  sim_reachable(EU32 pipe);  /* the controller can still get to this queue head */

extern int sim_ports_companion; /* 1: a companion owns port 1 */
extern int sim_no_doorbell;     /* never answer the async advance doorbell */
extern int sim_race;            /* percent of memory accesses that let the controller run */
extern int sim_n_cc, sim_ppc;
extern int sim_unmapped;        /* any register access is an error */
extern int sim_wake;            /* raise a remote wake-up */
