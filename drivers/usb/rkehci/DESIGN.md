# rkehci design note

An EHCI 1.0 host controller driver for Windows on ARM64, so that the USB 2.0
ports of the RK3566 and RK3588 work on Windows builds whose own driver cannot
run there, without a patched Microsoft file.

**Status: tested against a simulated controller in CI. Never on a board.**
Statements about Windows or the hardware below come from the EHCI and USB
specifications, Microsoft's documentation, Linux and what rkohci showed on the
TaishanPi 4M, not from a run of this driver.

## The problem

The USB 2.0 hosts do not take part in cache coherency (`_CCA` 0), so Windows
gives their driver uncached descriptor memory. The inbox `usbehci` uses
interlocked operations on it. On these SoCs an exclusive access to uncached
memory aborts: WHEA 0x124 as soon as a device enumerates. From 24H2 the inbox
driver has a registry setting that avoids it (rkcp0d20-ehci). `_CCA` 1 is no
way out: the controller would not see what is in the caches.

## Decision: a pair to rkohci, not a port of sunxi_ehci

| | |
|---|---|
| Framework | UCX (ucx01000), like rkohci, sunxi_ehci and the inbox usbxhci. UdeCx is for emulated devices and does not fit a real root hub |
| Is it there on older Windows | ucx01000.sys is the inbox xHCI driver's own framework on every Windows 10 and 11. The driver links the UCX 1.4 stub, as rkohci does; UCX accepts a client with the same major and the same or a lower minor version. Not verified: that build 19041 has at least 1.4 |
| Why not sunxi_ehci as the base | rkohci is the same shape, is ours, and its UCX side works on a board. sunxi_ehci waits for the controller by spinning up to 5 ms with the lock held, sends one 64 KiB piece at a time with a pause between pieces, reports a stall as a transaction error if a retry came before it, reads every frame list entry into one chain of all interrupt endpoints, has no timeouts for a request, does not clear a hub's transaction translator, drops the data of a cancelled read, and memcpys on uncached memory, which faults on Windows 10 |
| What it gave us | the pitfalls its comments record from real hardware: a halted queue head must get its new Next before the halt is cleared; purge must not wait at DISPATCH_LEVEL; isochronous endpoints have to be accepted; which PortPath entry is the translator's port. No code was copied. [THIRD_PARTY.md](../../../THIRD_PARTY.md) names it |

## Parts

| File | |
|---|---|
| `ehci_core.c`, `.h` | the controller: queue heads, qTDs, schedules, ports. Plain C without a Windows header |
| `ehci_iso.c` | isochronous streams, likewise |
| `isoch.c` | isochronous requests |
| `driver.c` | WDF device, power, interrupt, timers |
| `platform.c` | settings, clock checks, start guard |
| `roothub.c`, `usbdevice.c` | UCX callbacks |
| `transfer.c` | the other requests, bounce memory, completion, cancel |
| `test/` | the simulated controller and the tests: `make -C test run`; `make -C test mutants` breaks the core on purpose and requires that the tests notice |

## Memory

- Descriptors (104 KiB) and bounce memory are WDF common buffers below 4 GiB:
  uncached, so there is nothing to flush or invalidate. Descriptors are
  touched only with aligned 32-bit loads and stores, bounce memory with
  `rk_devmem.h`. No interlocked operation, no memset or memcpy on them; CI
  looks for such instructions in the compiled `ehci_core.obj` and
  `ehci_iso.obj`.
- Client buffers are copied. A bulk pipe has four slots of 16 KiB; one qTD
  covers one slot, and a slot is filled again as soon as its qTD is done, so
  the bus does not wait for the copy. Reading uncached memory is slow: if a
  stick reads much slower than it does under 24H2, mapping the client buffer
  for DMA is the next step.
- Bounce memory grows by 64 KiB with the endpoints, to 4 MiB per host.

## Queues

- Every queue ends in an inactive qTD. A transfer starts with one 32-bit
  store, the token of that qTD; the queue head is not touched. All its qTDs
  have the queue's next end as Alternate Next, so a short packet leaves the
  controller where the next transfer will start.
- A queue head is changed only after the controller has let go of it: async,
  the Async Advance doorbell; periodic, two frames. Stalls, errors, cancels,
  timeouts and removals all go through that. Nothing spins: the interrupt or a
  timer goes on. A doorbell without an answer is given up after 100 ms
  (`DiagLostDoorbells`).
- A cancelled transfer reports the bytes that were moved, from the overlay.
- Interrupt endpoints: a tree of 1 to 32 ms, the emptiest phase and
  micro-frame, at most 80 percent of a micro-frame. More is refused as "not
  enough bandwidth".
- One request per endpoint at a time, but for isochronous ones.

## Isochronous streams

`ehci_iso.c` (core), `isoch.c` (requests). Webcams and USB sound, in and out:
iTDs at high speed, siTDs at full speed through a hub's translator.

- A stream has 32 descriptors, one a frame, linked into the frame list for as
  long as the endpoint is configured. A frame starts when the active bits of
  its descriptor are stored, one plain 32-bit store each. Nothing is linked
  while a stream runs.
- The controller may have fetched the running frame and the next one, so only
  frames at least two away are written. A stream starts three frames ahead.
- Requests are queued without limit and given out up to 31 frames ahead. A
  request ends when each packet has a result, and a packet whose frame has
  passed has one. So an unplugged device, a missed micro-frame or a busy CPU
  cannot hang it.
- Results: `ISO_NOT_ACCESSED_BY_HW` when the controller did not get to a
  packet, `ISO_NOT_ACCESSED_LATE` when the request came too late for its frame,
  the transaction's error otherwise. The request itself fails only if every
  packet did.
- `StartFrame` counts as `GetCurrentFrameNumber` does. `ASAP` follows the last
  request without a gap; the frame used is written back. A start more than
  1024 frames away, or before the end of the last request, is refused.
- Cancelling ends a request at once. Its frames that are fetched already run
  into bounce memory and are dropped.
- Bandwidth is in the same accounting as the interrupt endpoints. Behind a
  translator also its full speed bus: 188 bytes a micro-frame, everything in
  one frame. Full speed IN is therefore limited to 752 bytes a packet (Linux
  has the same limit), OUT to 1023. What does not fit is refused when the
  setting is selected, and the class driver tries a smaller one.
- Limits: 8 streams a host, whole frames in a request, intervals to 32 ms.
- A 3 x 1024 byte camera needs 768 KiB of bounce memory; the host may use 4 MiB
  in all. Its 24 MB/s are copied by the CPU from uncached memory.

## Ports

- `CONFIGFLAG` 1 gives every port to EHCI. A low speed device (seen on the
  lines) or a full speed one (not enabled after a reset) gets `PORT_OWNER` and
  belongs to the companion until it is unplugged. The hub driver sees a reset
  that ended with an empty port.
- Full and low speed devices behind a high speed hub: split transactions.
  Start split in micro-frame 0 to 3, complete splits 2 to 4 later, so no
  transaction crosses a frame. When a control or bulk transfer to such a
  device is cancelled, UCX has the hub clear its translator buffer first
  (`GUID_USB_CAPABILITY_CLEAR_TT_BUFFER_ON_ASYNC_TRANSFER_CANCEL`); after 5
  seconds without an answer the request is completed anyway. Not done after a
  transaction error.
- Port power is switched if the controller says it can; the boards switch
  VBUS with GPIOs, which is the firmware's work. Over-current is reported to
  the hub driver; `IgnoreOverCurrent` turns that off.

## Power

Sleep: the ports are suspended, the controller halted and its state checked
when it comes back; if that is gone it is set up again and the devices show up
as new. Removal, disable and shutdown: the controller is reset and its ports go
to the companion, so with rkohci a keyboard still works there. Wake from a
device is handled at the port; waking the system is not offered.

## Companions

| | EHCI | OHCI | Companion driver |
|---|---|---|---|
| RK3588 | 0xFC800000, 0xFC880000 | 0xFC840000, 0xFC8C0000, `RKCP0D21` | rkohci |
| RK3566 | 0xFD800000, 0xFD880000 | 0xFD840000, 0xFD8C0000, `PRP0001` | none yet: the TaishanPi 1M firmware has to name them `RKCP0D21`, and rkohci has to know their addresses |

## Not there

- WinPE on a stick in such a port: usbehci is preloaded there, and rkehci is
  not a boot driver.
- Direct DMA to client buffers, chained MDLs, more than one request per bulk
  or interrupt endpoint, selective suspend.

## Open risks for the board

1. How usbhub3 takes a reset that ends with an empty port, when a device goes
   to the companion.
2. UCX's order of calls for the translator clear is from the documentation.
3. The controller reset after a host system error tells UCX the state is lost;
   no driver here has seen that path run.
4. RK3566: the clock gate and reset bits checked before the first access are
   from Linux and were not read on a board.
5. Speed of the copies from uncached memory, and their share of a CPU. A
   camera at full rate is the hardest case.
6. How far ahead these controllers really fetch isochronous descriptors
   (assumed: at most one frame, the most EHCI 1.0 allows).
7. What usbvideo and usbaudio ask for: request sizes, start frames, how they
   take a refused bandwidth.
