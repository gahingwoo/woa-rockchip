# Hardware video encode on Windows: design

Experimental, off by default. How to use it:
[video-encoder.md](../video-encoder.md). This page is the design. What exists:

- [rkvenc](../../drivers/video/rkvenc), a driver that encodes H.264 and
  HEVC on the RK3588, and [rkvencrun](../../tools/rkvencrun), which runs it. On the TaishanPi 4M it encoded 120 intra pictures without
  an error: 1080p in 3.7 ms each, 44.8 dB luma PSNR at QP 26. P pictures
  and rate control ran there too, over 2000 pictures without an error. The bit
  rate came within 4 % of what was asked for, with noise and scene changes.
  The time depends mostly on the size: about 1.7 ms for 720p.
- [rkvencmft](../../tools/rkvencmft), the encoder for Media Foundation on top of
  that driver. It passed its test on the board, with ffmpeg as
  administrator and as a normal user.
- "Video encoder (experimental)" in the TaishanPi 4M's firmware setup, off
  by default.
- [mftenctest](../../tools/mftenctest), an encoder without hardware that shows
  whether Media Foundation and Edge would pick one of ours.

Decoding is described in [video-decode.md](video-decode.md).

## Decision

A Media Foundation hardware encoder (an asynchronous MFT, H.264 first) over
our own KMDF driver, `rkvenc`. RK3588 first, then RK3576, then RK3566.

| App | What it uses | Reached by this design |
|---|---|---|
| Edge, Chrome | Hardware MFTs. The newer D3D12 encoder is on for Intel and NVIDIA GPUs only ([Chrome](https://developer.chrome.com/blog/d3d12-video-encoding)) | Only when started with a switch that weakens its sandbox, see "Edge" |
| Teams | Not documented by Microsoft. It runs in WebView2, so probably the same MFTs | Probably not, for the reason that Edge does not |
| Camera, Clipchamp and other Media Foundation apps | Probably the encoder MFT that Windows puts first | Not known: that may be Microsoft's software encoder |
| ffmpeg | `h264_mf` with `-hw_encoding 1` | Yes |
| OBS 33.0.3 | NVENC, AMF, Quick Sync, x264 | No. It needs the open [pull request 11993](https://github.com/obsproject/obs-studio/pull/11993) (hardware MFTs on Windows on Arm) or a plugin |

The other routes:

- D3D12 video encode needs a D3D12 user-mode driver, which wddm-mali does
  not have, and Chromium would not use it on our GPU.
- D3D11 and DXVA have no DDI for video encoding.
- An OBS plugin alone would serve one app. It can come later on the same
  driver interface.

`edge://gpu` saying "Video Encode: Hardware accelerated" proves nothing: it
is the state of a feature switch. The list of encode profiles further down
the page is the better sign, and an empty one means no encoder was found.

## Hardware

| Chip | H.264 and HEVC | JPEG |
|---|---|---|
| RK3588 | two VEPU580, 0xFDBD0000 and 0xFDBE0000 | five VEPU121 (Hantro), 0xFDB50000 and from 0xFDBA0000 |
| RK3576 | two VEPU510, 0x27A00000 and 0x27A10000 | one Rockchip encoder, 0x27910800, no Hantro block |
| RK3566 | one older core (Rockchip calls it VEPU540), 0xFDF40000 | one VEPU121, 0xFDEE0000 |

No chip here encodes AV1 or VP9.

What is described well enough to program:

- VEPU580: yes. The public RK3588 TRM V1.0 part 1, 5.5.28 to 5.6.8, lists
  the start, frame and rate control registers and the buffer sizes. It does
  not describe the tuning and scaling tables (0x1700, 0x2000, 0x2200),
  whose values come from the RFC below. The version register reads
  0x50603312 on a TaishanPi 4M; the TRM gives 0x5060030B.
- VEPU510: no manual. rkvenc has it since 2026-12-24, H.264 only, not run
  on a board ([README](../../drivers/video/rkvenc/README.md#rk3576)). A GPL-2.0
  [RFC for the RK3576](https://lore.kernel.org/all/20260722073417.2064667-1-gahing@gahingwoo.com/)
  encodes intra pictures on a ROCK 4D; its P pictures hang the core.
- RK3566: no manual found. A GPL-2.0
  [RFC for the RV1126](https://lore.kernel.org/all/cover.1794666330.git.daniel@makrotopia.org/)
  covers the same family and names the RK3568.
- JPEG: mainline Linux drives the Hantro cores, and the RK3576 TRM part 2
  describes that chip's own encoder. Low value on Windows, so not planned.

## Sources and licences

The kernel driver is GPL-2.0-only.

| Source | Licence | Use in the driver |
|---|---|---|
| Mainline Linux (JPEG only) | GPL-2.0 | may be copied, with credit |
| [VEPU580 RFC](https://lore.kernel.org/all/20261110-rkvenc-v1-0-ea8b47122d8c@gmail.com/), Arun Iyengar. Withdrawn in favour of the driver below, not for a fault | GPL-2.0 | may be copied, with credit. The builder is based on it |
| [Kernel](https://gitlab.collabora.com/detlev/linux) and [Mesa](https://gitlab.freedesktop.org/detlev.c/mesa) work, Detlev Casanova | kernel GPL-2.0, Mesa part MIT | may be copied. The best reference for P pictures |
| Rockchip kernel, `mpp_rkvenc2.c` | GPL-2.0+ or MIT | may be copied: start, reset, errors |
| Rockchip MPP, encoder files | Apache-2.0 only | do not copy: Apache-2.0 does not go with GPL-2.0-only. Read it for facts |
| TRM | copyrighted text | facts only |

The MFT is a separate program that talks to the driver through ioctls. It
gets the MIT licence and contains only our own code. H.264 is also covered
by patents, which none of these licences settle.

## Register blocks (VEPU580)

| Offset | Contents | Written by |
|---|---|---|
| 0x0010 to 0x002C, 0x0038 | start, clear, interrupts, watchdog | driver |
| 0x0030, 0x0034, 0x0054 | bus byte order, functions | builder |
| 0x0280 to 0x02DC | addresses: source, reconstruction, downscaled copy, bitstream | builder |
| 0x0300 to 0x03F4 | size, format, QP, search, SPS, PPS and slice fields | builder |
| 0x1000 to 0x10E0 | rate control, adaptive QP, chroma weights | builder |
| 0x1700 to 0x21E4 | tuning of mode decision | builder |
| 0x2200 to 0x2C98 | scaling lists | builder |
| 0x4000, 0x400C | slice bytes, sum of QP | read after the interrupt |
| 0xF000, 0xF040 | the core's two IOMMU instances | driver |

The core writes the slice with its start code and header. Software writes
the SPS and PPS in front.

One picture: force clear, unmask and clear the interrupts, set the watchdog,
write the builder's ranges in order (the write pointer 0x2BC must follow
0x2B0 to 0x2B8), write 1 << 8 to 0x10. After an error: safe clear, force
clear, then a CRU reset, which also clears the IOMMU.

## Kernel interface

User mode sends what to encode, never registers or addresses
([rkvenc_ioctl.h](../../drivers/video/rkvenc/rkvenc_ioctl.h)).

- `GET_INFO`: interface version, state and counters.
- `ALLOC`, `FREE`: source and bitstream buffers, mapped into the caller.
- `HEADERS`: the SPS and PPS of a stream, before its first picture.
- `ENCODE`: source and output handle, size, profile, level, IDR or P, QP and
  its range, bit target. Returns the slice, its bytes and average QP, and for
  an IDR picture the SPS and PPS.

Each open handle is one stream. The driver keeps the last reconstruction and
the picture counters, so a wrong P picture cannot be asked for: without a
last picture of the same size and profile it answers `NEED_IDR`. The last
picture can be encoded once more at another QP (`REDO`), which the rate
control uses for scene changes.

All streams share one IOMMU directory. That is safe because every address the
core gets comes from the driver. One core is used; the second is for later.

## Registration

The MFT registers with `MFTRegister`, `MFT_ENUM_FLAG_HARDWARE` and
`MFT_ENUM_HARDWARE_VENDOR_ID_Attribute` = `VEN_50434B52`. On the TaishanPi
4M, Windows returns the encoder for our graphics adapter with exactly this
text: `VEN_` and the adapter's DXGI `VendorId` in hex. `VEN_RKCP`, the bare
number and forms with a device ID do not match. Entries in the display
driver's INF are not needed. Chromium searches per adapter only, so without
a match it never sees the encoder.

## Edge

Chromium's sources, read in December 2026, set these conditions:

- The feature `video_encode` must be on. Edge turns it off when it draws in
  software or when a blocklist entry matches; none matches our vendor.
- The GPU process searches after it has entered its sandbox. From then on it
  loads only DLLs signed by Microsoft (`MicrosoftSignedOnly`), unless Edge
  runs with `--allow-third-party-modules`. Edge 159 on Windows on
  Arm has this rule in force.
- It then activates the encoder. If that fails, it lists no H.264 profile.

`edge-encode.ps1` confirmed this with Edge 159 on the TaishanPi 4M. By
default the DLL is refused, and Windows logs that it is not signed by
Microsoft (CodeIntegrity event 3033). With `--allow-third-party-modules` all
six configurations encode through it: baseline, main and high, quality and
real time.

So Edge and Chrome use a hardware encoder of ours only if you start them
with that switch:

    msedge.exe --allow-third-party-modules

Security cost: any DLL, not only Microsoft's, can then load into the
browser's sandboxed processes, for example one from a tool that hooks into
every program. Use it for a test, not for everyday browsing. Nothing in this
project sets it for your browser. Close every Edge window first, or the switch is ignored.

## Rate control

1. [ratecontrol.c](../../tools/rkvencmft/ratecontrol.c), used by the
   MFT and rkvencrun, picks a QP and a bit target for each picture: constant
   or variable bit rate with a leaky bucket, or fixed QP. It corrects them
   from the bytes and average QP of the last pictures. A picture that comes
   out far too large, a scene change, is encoded a second time.
2. Inside a picture the core moves the QP after each macroblock row, within
   the given range. The builder already programs this.
3. No B pictures and no lookahead. Apps can force an IDR picture and change
   the bit rate while encoding.

## Milestones

| | Result | Needs |
|---|---|---|
| E0 | Register builder, host test, test driver, firmware option, MFT without hardware. Done | nothing |
| E1 | Intra pictures on an RK3588 board, decoded by ffmpeg. Done | a board session |
| E2 | P pictures, rate control, several streams. Done | E1 |
| E3 | The MFT: ffmpeg and Media Foundation apps record H.264. Done for ffmpeg; other apps not tried | E2 |
| E4 | HEVC Main, I and P pictures, and planar input. Done | E3 |
| E5 | zero-copy from GPU textures, the second core, RK3576, RK3566 | E3 |

E2 comes before the MFT because intra pictures alone need several times the
bit rate that apps ask for. 
### Tuning

The RFC has two tuning sets. We use the one for moving scenes. On the board,
720p, 60 pictures of the same scene:

| Source | QP | Moving | Still |
|---|---|---|---|
| clean | 24 | 995 kbit/s, 47.95 dB | 1322 kbit/s, 45.18 dB |
| clean | 32 | 647 kbit/s, 39.81 dB | 933 kbit/s, 37.01 dB |
| with noise | 24 | 1988 kbit/s, 39.05 dB | 1794 kbit/s, 38.83 dB |
| with noise | 32 | 701 kbit/s, 36.72 dB | 873 kbit/s, 36.07 dB |

Moving is better in three cases and about equal in the third. The other set
stays reachable with `rkvencrun --still`.

## Effort

- E2 is medium. The RFC did it on this core; the RK3576 shows it can stall.
- E3 is the largest part. Media Foundation's rules for asynchronous encoders
  are strict.

Board time decides the schedule, so there are no dates here.

## Risks

- P pictures hang the RK3576 core under the Linux RFC, for a reason not yet
  known. The [README](../../drivers/video/rkvenc/README.md#rk3576) says what
  rkvenc does otherwise.
- An encoder MFT without Microsoft's merit certificate may be ranked last or
  skipped by some apps. On the TaishanPi 4M the MP4 writer picked
  Microsoft's software encoder over `mftenctest` and over `rkvencmft`. The registry's
  `Preferred` list does not help: its H.264 entry is Microsoft's decoder,
  and Windows protects the key.
- Browsers use the encoder only with an unsafe switch. See "Edge" above.
- The tuning values are undocumented; wrong ones probably
  cost quality, not function.
- System-memory input copies every picture. 1080p60 is about 190 MB/s,
  acceptable for a first version but not for 4K60.
- The builder takes sizes from 64x64 to 4096x4096. Wider pictures need an
  external line buffer.

## The two Linux drivers for this encoder

Our register values come from the first. Compared on 2026-12-23:

- [RFC](https://lore.kernel.org/all/20261110-rkvenc-v1-0-ea8b47122d8c@gmail.com/)
  by Arun Iyengar, H.264 and HEVC, GPL-2.0, tested on an RK3588S. Withdrawn in
  favour of the second one, not for a fault.
- [Kernel](https://gitlab.collabora.com/detlev/linux) and
  [Mesa](https://gitlab.freedesktop.org/detlev.c/mesa) driver by Detlev
  Casanova, H.264 only so far.

H.264, ours against theirs. No difference is a fault of ours:

| | Ours | RFC | Casanova | |
|---|---|---|---|---|
| Buffers, reference, slice header, search window, deblocking | | same | same | fine |
| Lambda table | 11 at QP 0 | same | 8 at QP 0, the same growth | quality, not measured against each other |
| Rounding, inter pictures | 583, 341 | same | 683, 341 | quality |
| Motion search and intra cost settings, chroma weights, anti-ringing | on | same | 0 or off | quality |
| Scaling table for the 8x8 transform | flat, with a bit that captures have | flat, without it | zeros, fewer bits in his test | quality; the most promising to try |
| Motion predictor settings | none for I pictures, vector limit by level | same | reset values | fine |
| Registers between jobs | all that a picture uses are written | same | all cleared | fine; HEVC ones are cleared before H.264 |

## HEVC

Main profile, 8 bit, one slice, one reference, the coding structure the
hardware has: CTUs of 64x64, blocks from 8x8, no asymmetric partitions,
`max_transform_hierarchy_depth` 0. SAO and temporal motion vectors are on.
The PPS must not switch on weighted prediction: Rockchip's library for a
sibling core does, but this one has no register for it.

`RKVENC_FLAG_STILL` only turns on adaptive QP. The RFC measured 0.3 to 0.7 dB
less with it at the same rate, so it is off by default.

What CI proves: our register images equal the RFC driver's, and ffmpeg decodes
our VPS, SPS and PPS with slice headers that say what the registers say, for
I and P pictures.

On the TaishanPi 4M (2026-12-23) ffmpeg decoded every HEVC picture the encoder
made, with rate control within 4 % of the target at a constant rate and 10 %
above it at a variable one. H.264 came out the same byte for byte before and after HEVC. With
the picture that `rkvencrun` draws:

| | HEVC | H.264 |
|---|---|---|
| 720p, QP 26 | 2069 kbit/s, 43.51 dB | 879 kbit/s, 45.78 dB |
| 1080p, QP 26 | 3949 kbit/s, 45.62 dB | 2711 kbit/s, 45.64 dB |
| 720p with noise 6, QP 30 | 1666 kbit/s, 35.37 dB | 987 kbit/s, 35.48 dB |
| 720p with noise 8, 4 Mbit/s asked | 4149 kbit/s, 34.39 dB | 4074 kbit/s, 33.67 dB |
| Speed, 720p / 1080p / 2160p | 570 / 262 / 66 pictures/s | 597 / 267 / not in this test |

At a fixed QP HEVC looks worse here. That is the picture, not a register: its
lower quarter is a pattern of 4x4 pixel squares, drawn on a 4x4 grid in the
first picture, which suits H.264. x264 and x265 on a copy of the scene (luma
only), with one reference, no B pictures and the same QPs, differ even more:

| | x265 | x264 |
|---|---|---|
| clean, QP 26 | 2288 kbit/s, 43.97 dB | 786 kbit/s, 46.41 dB |
| noise 6, QP 30 | 1986 kbit/s, 36.35 dB | 660 kbit/s, 36.67 dB |
| clean, QP 26, without the pattern | 58 kbit/s, 53.97 dB | 88 kbit/s, 55.06 dB |
| noise 6, QP 30, without the pattern | 71 kbit/s, 38.10 dB | 120 kbit/s, 37.87 dB |

So do not judge HEVC's tuning by this scene. The lambda tables, rounding and
weights are the RFC's and Rockchip's; no natural video was measured yet.

## Host test

```
tools/rkvenctest/run.sh
```

It downloads register images that others
[captured from Rockchip's library on an RK3588](https://github.com/jeff-hykin/rockchip-h264-rust)
at eight sizes, an I and a P picture each, and compares them with the
builder's: 1118 registers each, all equal. Addresses, start registers and the
two-core register 0x304 are left out. The captures cover High profile with row rate control only. The
SPS, PPS and slice header fields are checked by decoding small streams with
ffmpeg. Both builders are also compared with the RFC driver's registers
(`tools/rkvenctest/rfc`), and the H.264 one with its state that passed the
board test. The rate control runs against a simulated encoder. CI runs it on
every push.
