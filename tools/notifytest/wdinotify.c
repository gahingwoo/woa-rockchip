/*
 * wdinotify.c - bcmwlwdi's pause and resume with WDI, which run on two CPUs:
 *
 *   TX  TxDataSend pauses WDI when the FIFO is full (or WDI had nothing to
 *       give); the worker restarts it when there is room again
 *   RX  WDI answers an indication with "paused" and calls RxResume later,
 *       maybe before the driver has looked at the answer
 *
 * Whatever the order, WDI must not stay paused with the FIFO empty, and
 * received frames must not stay in the driver after a resume.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "wdi.h"
#include "../../drivers/net/bcmwlsdio/wdital.c"

int Held, Wakes;
static int left, paused, taken, answer_paused;
static void (*other)(void);
static BWL_DEVICE_CONTEXT *ctx;
static PNET_BUFFER_LIST offer;

void
Preempt(void)
{
    if (left > 0 && --left == 0) {
        other();
    }
}

/* the core and the parts of the driver around the data path */
int BwlTxReady(const bwl_dev *d, unsigned p) { (void)d; (void)p; return 1; }
int BwlTxEth(bwl_dev *d, const u8 *e, u32 n, unsigned p) { (void)d; (void)e; (void)n; (void)p; return BWL_OK; }
int BwlService(bwl_dev *d) { (void)d; return 0; }
VOID BwlWifiScanBss(void *c, const bwl_bss *b, const u8 *f, u32 n) { (void)c; (void)b; (void)f; (void)n; }
VOID BwlPutULong(PBWL_DEVICE_CONTEXT c, PCWSTR n, ULONG v) { (void)c; (void)n; (void)v; }
ULONG BwlGetULong(PBWL_DEVICE_CONTEXT c, PCWSTR n, ULONG d) { (void)c; (void)n; return d; }
VOID BwlCrumb(PBWL_DEVICE_CONTEXT c, PCSTR s) { (void)c; (void)s; }
VOID BwlDelayMs(ULONG ms) { (void)ms; }

/* NDIS */
NDIS_HANDLE NdisAllocateNetBufferListPool(NDIS_HANDLE h, NET_BUFFER_LIST_POOL_PARAMETERS *p) { (void)h; (void)p; return &paused; }
void NdisFreeNetBufferListPool(NDIS_HANDLE h) { (void)h; }
PMDL NdisAllocateMdl(NDIS_HANDLE h, PVOID b, ULONG n) { (void)h; (void)b; (void)n; return calloc(1, 8); }
void NdisFreeMdl(PMDL m) { free(m); }
PNET_BUFFER_LIST
NdisAllocateNetBufferAndNetBufferList(NDIS_HANDLE h, int a, int b, PMDL m, ULONG o, SIZE_T n)
{
    PNET_BUFFER_LIST l = calloc(1, sizeof(*l));

    (void)h; (void)a; (void)b; (void)m; (void)o; (void)n;
    l->Nb = calloc(1, sizeof(*l->Nb));
    return l;
}
void NdisFreeNetBufferList(PNET_BUFFER_LIST l) { free(l->Nb); free(l); }
PVOID NdisGetDataBuffer(PNET_BUFFER b, ULONG n, PVOID s, ULONG a, ULONG o) { (void)b; (void)n; (void)a; (void)o; return s; }

/* WDI */
static void Dequeue(NDIS_HANDLE h, int q, UINT8 a, UINT16 b, PNET_BUFFER_LIST *o) { (void)h; (void)q; (void)a; (void)b; Out(); *o = offer; }
static void Transfer(NDIS_HANDLE h, int s, PNET_BUFFER_LIST l) { (void)h; (void)s; (void)l; Out(); }
static void SendDone(NDIS_HANDLE h, int s, UINT16 n, WDI_FRAME_ID *i, PVOID x) { (void)h; (void)s; (void)n; (void)i; (void)x; Out(); }
static void Pause(NDIS_HANDLE h, int a, int b, int c, int r) { (void)h; (void)a; (void)b; (void)c; (void)r; Out(); paused = 1; Out(); }
static void Restart(NDIS_HANDLE h, int a, int b, int c, int r) { (void)h; (void)a; (void)b; (void)c; (void)r; paused = 0; }
static void Confirm(NDIS_HANDLE h) { (void)h; }
static PWDI_FRAME_METADATA MetaNew(NDIS_HANDLE h) { (void)h; return calloc(1, sizeof(WDI_FRAME_METADATA)); }
static void MetaFree(NDIS_HANDLE h, PWDI_FRAME_METADATA m) { (void)h; free(m); }
static void PeerNew(NDIS_HANDLE h, int p, int i, WDI_MAC_ADDRESS a) { (void)h; (void)p; (void)i; (void)a; }
static void PeerGone(NDIS_HANDLE h, int p, int i, NDIS_STATUS *s) { (void)h; (void)p; (void)i; *s = 0; }

static void
RxIndicate(NDIS_HANDLE h, int m, int p, int t, PVOID x, NDIS_STATUS *s)
{
    PNET_BUFFER_LIST l = NULL, n;

    (void)h; (void)m; (void)p; (void)t; (void)x;
    if (answer_paused) {
        left = answer_paused;   /* no room now: the frames stay with the driver */
        answer_paused = 0;
        *s = NDIS_STATUS_PAUSED;
        Out();                  /* room again on another CPU, before we are back */
        return;
    }
    TalRxGetMpdus(ctx->Tal, 0, 0, &l);
    for (n = l; n != NULL; n = n->Next) {
        taken++;
    }
    TalRxReturnFrames(ctx->Tal, l);
    *s = NDIS_STATUS_SUCCESS;
}

static void Worker(void) { (void)BwlNetTxPump(ctx); }
static void Resume(void) { TalRxResume(ctx->Tal); }

static int
Tx(BOOLEAN Full)
{
    static const u8 frame[60];
    int at, bad = 0, ran = 1;

    other = Worker;
    for (at = 1; ran; at++) {
        BwlNetFlush(ctx);
        paused = 0;
        ctx->Tal->TxPaused = FALSE;
        while (Full && BwlFrameqPush(ctx->TxQ, frame, sizeof(frame), 0)) {
        }
        left = at;
        TalTxDataSend(ctx->Tal, 0, 0, 0, 1, 1, FALSE);
        ran = left == 0;
        left = 0;
        Worker();               /* its next round, at most IdlePollMs later */
        if (paused) {
            printf("FAIL TX %s, worker at point %d: WDI stays paused\n", Full ? "FIFO full" : "nothing given", at);
            bad = 1;
        }
    }
    printf("wdinotify: TX %s, %d points\n", Full ? "FIFO full" : "nothing given", at - 2);
    return bad;
}

static int
Rx(void)
{
    static const u8 eth[60] = { 2, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 2, 8, 0 };
    int at, bad = 0, ran = 1;

    other = Resume;
    for (at = 1; ran; at++) {
        taken = 0;
        answer_paused = at;     /* RxIndicate counts from its answer on */
        BwlNetRxEth(ctx, eth, sizeof(eth));
        ran = left == 0;
        left = 0;
        if (!ran) {
            Resume();           /* not during the call: later */
        }
        Worker();
        if (taken != 1) {
            printf("FAIL RX, resume at point %d after the answer: the frame stays in the driver\n", at);
            bad = 1;
        }
        Resume();
        Worker();
    }
    printf("wdinotify: RX, %d points\n", at - 2);
    return bad;
}

int
main(void)
{
    static NDIS_WDI_DATA_API api = { { sizeof(api) }, Dequeue, Transfer, SendDone, Pause, Restart, RxIndicate, Confirm,
                                     Confirm, MetaNew, MetaFree, PeerNew, PeerGone };
    NDIS_MINIPORT_WDI_DATA_HANDLERS h;
    TAL_TXRX_HANDLE tal;
    UINT32 extra;
    int bad;

    ctx = calloc(1, sizeof(*ctx));
    ctx->FwReady = TRUE;
    ctx->Bwl.Wlan.Link = BWL_LINK_UP;
    assert(BwlTalAlloc(ctx, NULL) == 0);
    assert(BwlTalInitialize(ctx, NULL, &api, &tal, &h, &extra) == 0);
    (void)TalStart(tal, NULL, NULL);
    TalAddPort(tal, 0, 0);
    bad = Tx(TRUE) | Tx(FALSE);
    BwlNetRxRelease(ctx);
    bad |= Rx();
    TalStop(tal);
    BwlTalDeinitialize(tal);
    BwlNetFree(ctx);
    free(ctx);
    printf("wdinotify: %s\n", bad ? "FAILED" : "all passed");
    return bad;
}
