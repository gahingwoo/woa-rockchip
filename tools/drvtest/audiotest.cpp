/*
 * audiotest.cpp - csaudiork3x's streams on the host: hw.cpp, dma.cpp and
 * minwavertstream.cpp as they are, against a SAI made of plain registers
 * and a pl330dma that notes what it is asked to do.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "definitions.h"

#define _CSAUDIOACP3X_MINWAVERT_H_       /* the wave miniport is the stub below */
#include "../../drivers/audio/csaudiork3x/Source/Utilities/hw.cpp"
#include "../../drivers/audio/csaudiork3x/Source/Utilities/dma.cpp"

class CMiniportWaveRTStream;
class CMiniportWaveRT {
public:
    CCsAudioRk3xHW *hw;
    eDeviceType dir;
    void AddRef() {}
    void Release() {}
    void Diag(ULONG, ULONG) {}
    NTSTATUS UpdateDrmRights() { return STATUS_SUCCESS; }
    NTSTATUS StreamCreated(ULONG, CMiniportWaveRTStream *) { return STATUS_SUCCESS; }
    NTSTATUS StreamClosed(ULONG, CMiniportWaveRTStream *) { return STATUS_SUCCESS; }
    NTSTATUS AcquireDMA(CMiniportWaveRTStream *s, UINT32 bytes, UINT32 start);
    NTSTATUS StartDMA() { return hw->rk3x_play(dir); }
    NTSTATUS StopDMA() { return hw->rk3x_stop(dir); }
    NTSTATUS CurrentPosition(UINT32 *l, UINT64 *p) { return hw->rk3x_current_position(dir, l, p); }
};
#include "../../drivers/audio/csaudiork3x/Source/Main/minwavertstream.cpp"

NTSTATUS CMiniportWaveRT::AcquireDMA(CMiniportWaveRTStream *s, UINT32 bytes, UINT32 start)
{
    return hw->rk3x_program_dma(dir, s->m_pMDL, s->m_pPortStream, bytes, start);
}

static int failures;
static unsigned long checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: ", __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ------------------------------------------------------------ the SAI */

int stub_irql, stub_locks;
static uint32_t regs[0x1000 / 4];
static int unmapped;                    /* the bus device is gone, and its mapping with it */
static void (*meanwhile)(void);         /* another processor, at the next register read */

uint32_t stub_read(const volatile void *addr)
{
    size_t off = (const volatile uint8_t *)addr - (const volatile uint8_t *)regs;
    uint32_t v = off == SAI_STATUS ? 0xF : regs[off / 4];

    CHECK(!unmapped, "a read of register %zx after the bus device went", off);
    if (meanwhile && !stub_locks) {     /* it would wait for a lock */
        void (*f)(void) = meanwhile;
        meanwhile = NULL;
        f();
    }
    return v;
}

void stub_write(volatile void *addr, uint32_t v)
{
    size_t off = (volatile uint8_t *)addr - (volatile uint8_t *)regs;

    CHECK(!unmapped, "a write to register %zx after the bus device went", off);
    if (off == SAI_CLR) v = 0;          /* done at once */
    if (off == SAI_INTCR) v &= ~(SAI_INTCR_RXOIC | SAI_INTCR_TXUIC);
    regs[off / 4] = v;
}

/* ------------------------------------------------------------ pl330dma */

#define BUF 0x10000000u
static struct { int taken, runs; uint32_t sa, da, start; } chan[8];
static int have_from = 1;

/* The device: there or not, and which instance of the driver. Its functions
 * may be called only while the instance that gave them out is loaded. */
static int dma_present = 1, dma_instance, targets;
#define ALIVE(c) CHECK((c) == (PVOID)(intptr_t)(dma_instance + 1) && dma_present, "a call into a pl330dma that is gone")

static HANDLE dma_get(PVOID c, int i) { ALIVE(c); if (chan[i].taken) return NULL; chan[i].taken = 1; return &chan[i]; }
static BOOLEAN dma_free(PVOID c, HANDLE h) { ALIVE(c); ((__typeof__(&chan[0]))h)->taken = 0; return TRUE; }
static void dma_stop(PVOID c, HANDLE h) { ALIVE(c); ((__typeof__(&chan[0]))h)->runs = 0; }
static void dma_regs(PVOID c, HANDLE h, UINT32 *, UINT32 *sa, UINT32 *da)
{
    ALIVE(c);
    if (sa) *sa = ((__typeof__(&chan[0]))h)->sa;
    if (da) *da = ((__typeof__(&chan[0]))h)->da;
}
static NTSTATUS dma_from(PVOID x, HANDLE h, BOOLEAN, UINT32 s, UINT32 d, UINT32, UINT32, UINT32 start)
{
    ALIVE(x);
    auto c = (__typeof__(&chan[0]))h;
    c->runs = 1; c->start = start; c->sa = s + start; c->da = d + start;
    return STATUS_SUCCESS;
}
static NTSTATUS dma_submit(PVOID c, HANDLE h, BOOLEAN r, UINT32 s, UINT32 d, UINT32 l, UINT32 p)
{
    return dma_from(c, h, r, s, d, l, p, 0);
}

struct stub_target { int open; long long context[8]; WDF_IO_TARGET_OPEN_PARAMS p; };
static WDFIOTARGET last;
void *stub_context(WDFIOTARGET t) { return t->context; }
NTSTATUS WdfIoTargetCreate(WDFDEVICE, WDF_OBJECT_ATTRIBUTES *, WDFIOTARGET *t)
{
    *t = last = (WDFIOTARGET)calloc(1, sizeof(stub_target)); targets++; return STATUS_SUCCESS;
}
NTSTATUS WdfIoTargetOpen(WDFIOTARGET t, WDF_IO_TARGET_OPEN_PARAMS *p)
{
    if (!dma_present) return STATUS_NO_SUCH_DEVICE;
    t->open = 1; t->p = *p; return STATUS_SUCCESS;
}
void WdfIoTargetClose(WDFIOTARGET t) { t->open = 0; }
void WdfIoTargetCloseForQueryRemove(WDFIOTARGET t) { t->open = 0; }
void WdfObjectDelete(WDFIOTARGET t) { if (t == last) last = NULL; free(t); targets--; }

/* Device Manager disables pl330dma: 0 when the answer is "after a restart" */
static int dma_disable(void)
{
    if (last && last->open) {
        if (last->p.EvtIoTargetQueryRemove) {
            if (!NT_SUCCESS(last->p.EvtIoTargetQueryRemove(last))) return 0;
        } else {
            WdfIoTargetClose(last);
        }
        CHECK(!last->open, "open during the removal");
    }
    dma_present = 0;
    if (last && last->p.EvtIoTargetRemoveComplete) last->p.EvtIoTargetRemoveComplete(last);
    return 1;
}
static void dma_enable(void) { dma_present = 1; dma_instance++; memset(chan, 0, sizeof(chan)); }

NTSTATUS WdfIoTargetQueryForInterface(WDFIOTARGET, const GUID *, PINTERFACE i, USHORT, USHORT, PVOID)
{
    i->Context = (PVOID)(intptr_t)(dma_instance + 1);
    PPL330DMA_INTERFACE_STANDARD p = (PPL330DMA_INTERFACE_STANDARD)i;
    p->GetChannel = dma_get; p->FreeChannel = dma_free; p->StopDMA = dma_stop;
    p->GetThreadRegisters = dma_regs; p->SubmitAudioDMA = dma_submit;
    p->SubmitAudioDMAFrom = have_from ? dma_from : NULL;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------ rk3xi2sbus */

static int powered;
static RK_TPLG tplg;
static NTSTATUS bus_resources(PVOID, _PCI_BAR *bar, PTPLG_INFO t)
{
    bar->Base.Base = regs; bar->PhysAddr.QuadPart = 0x2A610000; bar->Len = sizeof(regs);
    t->rkTplg = &tplg; t->rkTplgSz = sizeof(tplg);
    return STATUS_SUCCESS;
}
static NTSTATUS bus_power(PVOID, DEVICE_POWER_STATE s) { CHECK(!unmapped, "power call to a bus device that is gone"); powered += s == PowerDeviceD0 ? 1 : -1; return STATUS_SUCCESS; }
static int handler;
#define ENABLES (SAI_INTCR_TXUIE | SAI_INTCR_RXOIE)
static NTSTATUS bus_irq(PVOID, PADSP_INTERRUPT_CALLBACK isr, PADSP_DPC_CALLBACK, PVOID hw)
{
    /* the interrupt is connected: one that is pending comes right here */
    regs[SAI_INTCR / 4] = SAI_INTCR_TXUIE;
    regs[SAI_INTSR / 4] = SAI_INTSR_TXUI_ACT;
    isr(hw);
    CHECK((regs[SAI_INTCR / 4] & SAI_INTCR_TXUIE) == 0, "the first interrupt is not served and comes for ever");
    regs[SAI_INTSR / 4] = 0;
    handler++;
    return STATUS_SUCCESS;
}
static NTSTATUS bus_noirq(PVOID)
{
    CHECK(!unmapped, "interrupt call to a bus device that is gone");
    CHECK((regs[SAI_INTCR / 4] & ENABLES) == 0, "the handler goes with interrupts on: INTCR %x", regs[SAI_INTCR / 4]);
    handler--;
    return STATUS_SUCCESS;
}

/* csaudioapi.cpp */
NTSTATUS CCsAudioRk3xHW::CSAudioAPIInit() { return STATUS_SUCCESS; }
NTSTATUS CCsAudioRk3xHW::CSAudioAPIDeinit() { return STATUS_SUCCESS; }
NTSTATUS CCsAudioRk3xHW::hdmi_open() { return STATUS_SUCCESS; }     /* hdmisink.cpp */
void CCsAudioRk3xHW::hdmi_close() {}
CSAudioEndpointType CCsAudioRk3xHW::GetCSAudioEndpoint(eDeviceType) { return CSAudioEndpointTypeHeadphone; }

PHYSICAL_ADDRESS IPortWaveRTStream::GetPhysicalPageAddress(PMDL, ULONG)
{
    PHYSICAL_ADDRESS a; a.QuadPart = BUF; return a;
}
static WAVEFORMATEX format = { 1, 2, 48000, 384000, 8, 32, 0 };
PWAVEFORMATEX GetWaveFormatEx(PKSDATAFORMAT) { return &format; }

/* ------------------------------------------------------------ tests */

static CCsAudioRk3xHW *new_hw(void)
{
    static RKDSP_BUS_INTERFACE bus = { sizeof(bus), 1, NULL, NULL, NULL,
        bus_resources, bus_power, bus_irq, bus_noirq, NULL };

    memset(&tplg, 0, sizeof(tplg));
    memset(regs, 0, sizeof(regs));
    memset(chan, 0, sizeof(chan));
    tplg.magic = RKTPLG_MAGIC; tplg.length = sizeof(tplg);
    strcpy(tplg.audio_tplg, "i2s-jack"); strcpy(tplg.dma_name, "DMA0");
    tplg.tx = 2; tplg.rx = 3; tplg.sai = 1; tplg.mclk_fs = 256;

    /* the driver's operator new gives zeroed memory */
    void *mem = calloc(1, sizeof(CCsAudioRk3xHW));
    CCsAudioRk3xHW *hw = new (mem) CCsAudioRk3xHW(&bus, NULL);
    CHECK(hw->ResourcesValidated(), "resources");
    CHECK(hw->rk3x_init() == STATUS_SUCCESS, "init");
    return hw;
}

static void delete_hw(CCsAudioRk3xHW *hw)
{
    hw->rk3x_deinit();                  /* as ~CAdapterCommon does */
    hw->~CCsAudioRk3xHW();
    free(hw);
}

static CMiniportWaveRTStream *new_stream(CMiniportWaveRT *w)
{
    static IPortWaveRTStream port;
    KSDATAFORMAT f = { 0 };
    PMDL mdl; ULONG size, off; MEMORY_CACHING_TYPE cache;
    void *mem = calloc(1, sizeof(CMiniportWaveRTStream));
    CMiniportWaveRTStream *s = new (mem) CMiniportWaveRTStream(NULL);

    CHECK(s->Init(w, &port, 0, w->dir == eInputDevice, &f, GUID()) == STATUS_SUCCESS, "stream");
    CHECK(s->AllocateAudioBuffer(7680, &mdl, &size, &off, &cache) == STATUS_SUCCESS && size == 7680, "buffer");
    return s;
}

static void delete_stream(CMiniportWaveRTStream *s) { s->~CMiniportWaveRTStream(); free(s); }

static long long play(CMiniportWaveRTStream *s) { KSAUDIO_POSITION p; s->GetPosition(&p); return (long long)p.PlayOffset; }

static void test_position(eDeviceType dir)
{
    CCsAudioRk3xHW *hw = new_hw();
    CMiniportWaveRT w = { hw, dir };
    CMiniportWaveRTStream *s = new_stream(&w);
    int c = dir == eOutputDevice ? 2 : 3;
    uint32_t *at = dir == eOutputDevice ? &chan[c].sa : &chan[c].da;
    KSAUDIO_POSITION p;

    CHECK(play(s) == 0, "a new stream is at %lld", play(s));
    s->SetState(KSSTATE_ACQUIRE);
    s->SetState(KSSTATE_PAUSE);
    s->SetState(KSSTATE_RUN);
    CHECK(chan[c].runs && chan[c].start == 0, "the first run starts at %u", chan[c].start);

    /* the channel's address registers still have an earlier transfer's value */
    *at = 0x0BAD0000;
    CHECK(play(s) == 0, "before the first burst at %lld", play(s));
    for (uint32_t o = 0; o <= 7680; o += 32) {
        *at = BUF + o;
        s->GetPosition(&p);
        CHECK(p.PlayOffset == o % 7680, "at %u: play %llu", o, (unsigned long long)p.PlayOffset);
        CHECK(p.WriteOffset < 7680, "at %u: write %llu", o, (unsigned long long)p.WriteOffset);
    }

    /* pause: the position stays, and the next run goes on from there */
    *at = BUF + 5000;
    s->SetState(KSSTATE_PAUSE);
    CHECK(!chan[c].runs && !chan[c].taken, "paused, and the channel runs");
    CHECK(play(s) == 5000, "paused at 5000, says %lld", play(s));
    s->SetState(KSSTATE_RUN);
    CHECK(chan[c].start == 5000, "goes on at %u", chan[c].start);
    CHECK(play(s) == 5000, "goes on from 5000, says %lld", play(s));

    /* whole frames only: never swap left and right */
    *at = BUF + 1236;
    s->SetState(KSSTATE_PAUSE);
    s->SetState(KSSTATE_RUN);
    CHECK(chan[c].start == 1232, "goes on inside a frame, at %u", chan[c].start);

    /* stop: back to the start */
    s->SetState(KSSTATE_PAUSE);
    s->SetState(KSSTATE_ACQUIRE);
    s->SetState(KSSTATE_STOP);
    CHECK(play(s) == 0, "stopped at %lld", play(s));
    s->SetState(KSSTATE_RUN);
    CHECK(chan[c].start == 0, "after a stop from %u", chan[c].start);
    *at = BUF + 640;
    s->SetState(KSSTATE_STOP);          /* the program went away */
    CHECK(!chan[c].runs && !chan[c].taken, "stopped, and the channel runs");

    /* a pl330dma without SubmitAudioDMAFrom: from the top, and says so */
    have_from = 0;
    dma_disable();
    dma_enable();
    s->SetState(KSSTATE_RUN);
    *at = BUF + 5000;
    s->SetState(KSSTATE_PAUSE);
    s->SetState(KSSTATE_RUN);
    *at = 0;
    CHECK(chan[c].runs && play(s) == 0, "old pl330dma: at %lld", play(s));
    s->SetState(KSSTATE_STOP);
    have_from = 1;

    delete_stream(s);
    delete_hw(hw);
}

/* Playback and capture started and stopped on two processors: whatever read
 * of a register the one is at, the other must not lose its bits. */
static CCsAudioRk3xHW *other_hw;
static eDeviceType other_dir;
static int other_after, other_play;
static void other(void)
{
    if (other_after-- > 0) { meanwhile = other; return; }
    if (other_play) other_hw->rk3x_play(other_dir); else other_hw->rk3x_stop(other_dir);
}

static void test_both(eDeviceType dir)
{
    other_dir = dir == eOutputDevice ? eInputDevice : eOutputDevice;
    uint32_t mine = dir == eOutputDevice ? SAI_XFER_TXS : SAI_XFER_RXS;
    uint32_t its = SAI_XFER_TXS + SAI_XFER_RXS - mine;
    uint32_t my_dma = dir == eOutputDevice ? SAI_DMACR_TDE : SAI_DMACR_RDE;
    uint32_t its_dma = SAI_DMACR_TDE + SAI_DMACR_RDE - my_dma;

    for (int at = 0; at < 12; at++) {
        for (int c = 0; c < 4; c++) {
            int play = c & 1;
            CCsAudioRk3xHW *hw = new_hw();
            CMiniportWaveRT w = { hw, dir }, o = { hw, other_dir };
            CMiniportWaveRTStream *s = new_stream(&w), *t = new_stream(&o);

            other_hw = hw; other_play = c >> 1; other_after = at;
            w.AcquireDMA(s, 7680, 0);
            o.AcquireDMA(t, 7680, 0);
            if (!play) hw->rk3x_play(dir);
            if (!other_play) hw->rk3x_play(other_dir);
            meanwhile = other;
            if (play) hw->rk3x_play(dir); else hw->rk3x_stop(dir);
            if (meanwhile) { meanwhile = NULL; other_after = 0; other(); }

            uint32_t x = regs[SAI_XFER / 4], d = regs[SAI_DMACR / 4];
            CHECK(!!(x & mine) == play && !!(x & its) == other_play && !!(d & my_dma) == play && !!(d & its_dma) == other_play,
                  "%s while the other direction %ss (at read %d): XFER %x DMACR %x",
                  play ? "start" : "stop", other_play ? "start" : "stop", at, x, d);
            hw->rk3x_stop(dir);
            hw->rk3x_stop(other_dir);
            delete_stream(s); delete_stream(t);
            delete_hw(hw);
        }
    }
}

/* The bus device outlives the audio device: every reference comes back. */
static void test_power(void)
{
    CCsAudioRk3xHW *hw;

    powered = 0;
    hw = new_hw();
    CHECK(powered == 1, "D0: %d references", powered);
    hw->rk3x_deinit();
    CHECK(powered == 0 && regs[SAI_XFER / 4] == 0, "D3: %d references", powered);
    hw->rk3x_init();
    CHECK(powered == 1 && regs[SAI_XFER / 4] == (SAI_XFER_CLK | SAI_XFER_FSS), "D0 again: %d", powered);
    delete_hw(hw);
    CHECK(powered == 0, "removed in D0: %d references left", powered);

    /* nothing played for 3 s, then the device is disabled */
    hw = new_hw();
    hw->rk3x_deinit();
    delete_hw(hw);
    CHECK(powered == 0, "removed in D3: %d references left", powered);
}

/* pl330dma disabled and enabled again, or replaced by an update */
static void test_dma_gone(void)
{
    CCsAudioRk3xHW *hw = new_hw();
    CMiniportWaveRT w = { hw, eOutputDevice };
    CMiniportWaveRTStream *s = new_stream(&w);

    s->SetState(KSSTATE_RUN);
    CHECK(!dma_disable(), "pl330dma went away under a running stream");
    chan[2].sa = BUF + 320;
    s->SetState(KSSTATE_PAUSE);
    CHECK(dma_disable(), "pl330dma cannot be disabled with nothing running");
    CHECK(!NT_SUCCESS(s->SetState(KSSTATE_RUN)), "runs without a DMA controller");
    dma_enable();
    CHECK(s->SetState(KSSTATE_RUN) == STATUS_SUCCESS && chan[2].runs, "no sound after pl330dma came back");
    CHECK(chan[2].start == 320, "from %u", chan[2].start);
    s->SetState(KSSTATE_STOP);
    CHECK(!chan[2].taken, "channel kept");

    delete_stream(s);
    delete_hw(hw);
    CHECK(targets == 0, "%d targets left", targets);
    CHECK(dma_disable(), "still held after the audio device went");
    dma_enable();
}

/*
 * The devices go under open streams (surprise removal: a stream may close
 * long after). idle: nothing played for 3 s, the device is in D3.
 */
static void test_remove(int playing, int idle)
{
    CCsAudioRk3xHW *hw = new_hw();
    CMiniportWaveRT w = { hw, eOutputDevice }, r = { hw, eInputDevice };
    CMiniportWaveRTStream *s = new_stream(&w), *t = new_stream(&r);

    powered = 1;
    if (playing) {
        s->SetState(KSSTATE_RUN);
        t->SetState(KSSTATE_RUN);
        CHECK(chan[2].runs && chan[3].runs, "start");
    }
    if (idle) hw->rk3x_deinit();

    hw->hw_quiesce();                   /* CAdapterCommon::Cleanup */
    CHECK(!chan[2].runs && !chan[3].runs, "the DMA runs on");
    CHECK(!chan[2].taken && !chan[3].taken, "channels kept");
    CHECK((regs[SAI_INTCR / 4] & ENABLES) == 0 && (regs[SAI_DMACR / 4] & (SAI_DMACR_TDE | SAI_DMACR_RDE)) == 0,
          "INTCR %x DMACR %x", regs[SAI_INTCR / 4], regs[SAI_DMACR / 4]);
    CHECK(handler == 0, "%d handlers left", handler);
    CHECK(powered == 0, "%d power references left", powered);
    CHECK(targets == 0, "pl330dma still open");

    /* now the parent has gone, and the program gets round to its stream */
    unmapped = 1;
    CHECK(dma_disable(), "pl330dma held");
    (void)play(s);
    s->SetState(KSSTATE_PAUSE);
    CHECK(!NT_SUCCESS(s->SetState(KSSTATE_RUN)), "a run on nothing");
    s->SetState(KSSTATE_STOP);
    t->SetState(KSSTATE_STOP);
    hw->rk3x_deinit();                  /* a late power change */
    CHECK(!NT_SUCCESS(hw->rk3x_init()), "up again on nothing");
    delete_stream(s);
    delete_stream(t);
    delete_hw(hw);
    CHECK(handler == 0 && powered == 0, "given back twice: handler %d, power %d", handler, powered);
    unmapped = 0;
    dma_enable();
}

int main(void)
{
    test_position(eOutputDevice);
    test_position(eInputDevice);
    test_dma_gone();
    test_power();
    test_both(eOutputDevice);
    test_both(eInputDevice);
    test_remove(0, 0);
    test_remove(0, 1);
    test_remove(1, 0);
    printf("audiotest: %lu checks, %d failed\n", checks, failures);
    return failures != 0;
}
