# Hardware video encode on Windows: design

Work in progress. Apps cannot encode with the hardware today. What exists
is for board tests:

- [rkvenc](../drivers/video/rkvenc), a test driver that encodes single
  H.264 intra pictures on the RK3588, and [rkvencrun](../tools/rkvencrun),
  which runs it. Not in the release package, not run on a board yet.
- "Video encoder (experimental)" in the TaishanPi 4M's firmware setup, off
  by default.
- [mftenctest](../tools/mftenctest), an encoder without hardware that shows
  whether Media Foundation and Edge would pick one of ours.

Decoding is described in [video-decode.md](dev/video-decode.md).

## Decision

A Media Foundation hardware encoder (an asynchronous MFT, H.264 first) over
our own KMDF driver, `rkvenc`. RK3588 first, then RK3576, then RK3566.

| App | What it uses | Reached by this design |
|---|---|---|
| Edge, Chrome | Hardware MFTs. The newer D3D12 encoder is on for Intel and NVIDIA GPUs only ([Chrome](https://developer.chrome.com/blog/d3d12-video-encoding)) | Yes, once the sandboxed GPU process can reach the driver |
| Teams | Not documented by Microsoft. It runs in WebView2, so probably the same MFTs | Probably |
| Camera, Clipchamp and other Media Foundation apps | Probably the encoder MFT that Windows offers | Probably |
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
  whose values come from the RFC below.
- VEPU510: no manual. A GPL-2.0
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

User mode sends what to encode, never registers or addresses.

- `GET_INFO`: chip, codecs, limits, interface version.
- `OPEN_STREAM`: size, profile, level, entropy coding. The driver allocates
  reconstruction and downscaled buffers and picks one of the two cores.
- `ALLOC`, `FREE`: source and bitstream buffers, mapped into the caller.
- `ENCODE`: source and output handle, picture type, QP and its range, bit
  target. Returns bytes written, average QP and status.

Each stream has its own IOMMU directory, as decoder sessions do. The driver
checks every field again before it calls the builder.

Chromium's GPU process cannot open a device of ours. The decoder solves this
with an escape through the display driver (wddm-mali
`docs/CHROMIUM-VIDEO.md`); the encoder needs the same path.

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

A DLL with our own certificate is therefore expected to be refused, without
an entry in its log. `edge-encode.ps1` checks this on the board. Our
Direct3D driver is loaded before the sandbox closes. If the test confirms
the cause, the encoder has to be in memory by then too, for example as part
of that driver, or carry Microsoft's signature.

## Rate control

1. The MFT picks a QP and a bit target for each picture: constant bit rate
   with a leaky bucket, plus fixed QP. It corrects them from the bytes and
   average QP of the last picture.
2. Inside a picture the core moves the QP after each macroblock row, within
   the given range. The builder already programs this.
3. No B pictures and no lookahead. Apps can force an IDR picture and change
   the bit rate while encoding.

## Milestones

| | Result | Needs |
|---|---|---|
| E0 | Register builder, host test, test driver, firmware option, MFT without hardware. Done | nothing |
| E1 | One 1080p intra picture on an RK3588 board, decoded by ffmpeg on a PC | a board session |
| E2 | P pictures, both cores, rate control, error recovery | E1 |
| E3 | The MFT: Camera and a Media Foundation test program record H.264 | E2 |
| E4 | Edge through the display driver, and a DLL that its GPU process loads | E3, change in wddm-mali |
| E5 | HEVC, zero-copy from GPU textures, RK3576, RK3566 | E3 |

The steps for E1 are in the [driver's README](../drivers/video/rkvenc/README.md).
The first run also decides the `src_range`
setting, and later runs compare the two tuning sets of the RFC.

## Effort

- E2 is medium. The RFC did it on this core; the RK3576 shows it can stall.
- E3 is the largest part. There is no code of ours to start from, and
  Media Foundation's rules for asynchronous encoders are strict.
- E4 is medium: the decoder's proxy with other messages.

Board time decides the schedule, so there are no dates here.

## Risks

- P pictures hang the RK3576 core for a reason not yet known.
  Casanova's driver supports that core and is the place to compare.
- An encoder MFT without Microsoft's merit certificate may be ranked last or
  skipped by some apps. `mftenctest` answers this before E3 is written.
- Edge does not load `mftenctest` on the TaishanPi 4M. See "Edge" above.
- The tuning values are undocumented; wrong ones probably
  cost quality, not function.
- System-memory input copies every picture. 1080p60 is about 190 MB/s,
  acceptable for a first version but not for 4K60.
- The builder takes sizes from 64x64 to 4096x4096. Wider pictures need an
  external line buffer.

## Host test

```
tools/rkvenctest/run.sh
```

It downloads register images that others
[captured from Rockchip's library on an RK3588](https://github.com/jeff-hykin/rockchip-h264-rust)
at eight sizes and compares them with the builder's: 1118 registers each,
all equal. Addresses, start registers and the two-core register 0x304 are
left out. The captures cover High profile with row rate control only. The
SPS, PPS and slice header fields are checked by decoding small streams with
ffmpeg. CI runs it on every push.
