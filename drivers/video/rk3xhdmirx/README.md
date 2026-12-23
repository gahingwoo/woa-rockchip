# rk3xhdmirx: HDMI IN on the RK3588 (Windows on ARM)

English | [简体中文](README.zh-CN.md)

HDMI capture for the JLCLab (LCKFB) TaishanPi 4M. An AVStream video capture
driver: the Camera app, Teams and browsers see it through Media Foundation,
OBS through DirectShow.

**Stage 4.** The driver serves an EDID ("TaishanPi 4M": 1080p60 preferred,
common 60 Hz modes, up to 4K30), drives HPD, locks to the source and
delivers its frames as NV12 or YUY2 when the pin format has the source's
size (1920x1080 or 1280x720 at 60 fps, 3840x2160 at 30 fps); otherwise the
pin shows colour bars. Tested with ffmpeg `-f dshow` and Media Foundation:
1080p60 and 2160p30 for 60 s each with no lost frames. 4K60 is not
supported yet (needs HDMI 2.0 scrambling).

## Needs

Firmware with `\_SB.HDRX` (`ACPI\RKCPDEE0`): edk2-rk3588 branch
`tspi4m-hdmirx`. It sets the pins, clocks and resets.

## Install

From the `rk3xhdmirx-signed-arm64` CI artifact, as administrator, with test
signing on:

```
certutil -addstore -f Root signer.cer
certutil -addstore -f TrustedPublisher signer.cer
pnputil /add-driver rk3xhdmirx.inf /install
```

"RK3588 HDMI IN" appears under Cameras.

## Check

```
reg query "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCPDEE0\0\Device Parameters"
```

| Value | Expected |
|---|---|
| `Stage` | 2 |
| `MmioBase`, `MmioLength` | 0xfdee0000, 0x6000 |
| `IrqCount`, `Irq0`..`Irq3` | 4: 210, 211, 209, then the GPIO interrupt |
| `ClocksOk` | 1 |
| `GrfChipId` | not 0 |
| `RegPhyConfig`, `RegPhyStatus` | not all 0 |
| `HpdTriggerLevel` | 1 |
| `Det5vLevel` | 1 with no cable, 0 with a source plugged in |
| `Det5vChanges` | goes up by 2 for each plug and unplug |

With a source plugged in:

| Value | Expected |
|---|---|
| `CrReadStatus` | 0 (the PHY answers) |
| `EdidBytes`, `EdidReadbackMismatch` | 256, 0 |
| `Plugged` | 1 |
| `HpdLevel`, `HpdResult` | the HPD level that worked, 1 |
| `Locked`, `TimingValid` | 1, 1 |
| `Mode` | the source's mode, e.g. `1920x1080p60.000 RGB 8bpc 148500 kHz HDMI` |

The source should list a display called "TaishanPi 4M" (`EdidProfile` 1:
mainline's "hdmi-4k-300" EDID, restart the device). If `HpdResult`
stays 0, the source never sent a signal with either HPD level.

To pin the HPD level, set `HpdLevelOverride` (DWORD, 0 or 1) in Device
Parameters and restart the device.

## Dump one frame

```
reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCPDEE0\0\Device Parameters" /v CaptureRequest /t REG_DWORD /d 1 /f
```

Use a new value each time. When `CaptureSeqDone` equals it, `CaptureStatus`
0 means `C:\Windows\Temp\hdmirx-frame.raw` holds the frame. Turn it into a
PNG with the `Capture*` values:

```
python3 tools/hdmirx/raw2png.py hdmirx-frame.raw frame.png W H PIXFMT STRIDEY STRIDEUV UVOFFSET
```

## Sound

Off by default, not tested on a board yet. Needs the pl330dma of the same
build (its capture interface); the firmware stays as it is. To turn it on:

```
reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCPDEE0\0\Device Parameters" /v AudioIn /t REG_DWORD /d 1 /f
pnputil /restart-device "ACPI\RKCPDEE0\0"
```

A recording device "Line In (HDMI IN)" is then active while a source sends
sound and shown as unplugged otherwise. L-PCM, 2 channels, 32 to 192 kHz;
compressed sound (Dolby, DTS) gives silence. The client keeps its sample rate;
a source with another one is converted. With `AudioIn` 1 the EDID offers all
rates up to 192 kHz, without it up to 48 kHz as before.

The values start with `Aud`:

| Value | Expected while recording |
|---|---|
| `AudFactory`, `AudStartStatus`, `AudDma`, `AudLastStart` | 0. `AudDma` 0xC00000BB: an old pl330dma is installed |
| `AudJack` | 1 with a source that sends sound |
| `AudSourceRate`, `AudSourceRateRaw` | the source's rate, and as measured from N, CTS and the TMDS clock |
| `AudClockKhz` | 128 times the rate, 6144 for 48 kHz |
| `AudRunning` | 3 (1: capture runs, muted) |
| `AudVerdict` | 0 (1 muted, 2 restart, 3 no source) |
| `AudFrames` | goes up |
| `AudFifoMin`, `AudFifoMax` | within 32 and 1504, around 512 |
| `AudPpm` | the trim of the clock, small and steady |
| `AudRestarts`, `AudOverruns`, `AudStalls`, `AudLate`, `AudDropped`, `AudDmaFault` | 0 or steady |

`AudioIgnoreMute` 1 plays on when the receiver says "muted", for looking for
faults only.

## Camera app

The Camera app needs a D3D11 video device (NV12 textures, a video
processor) from the GPU driver. Until the GPU driver has one it fails with
0xA00F429F / 0x887A0004. Applications that read frames in system memory get
the frames.

## Source

Register layout and sequences from mainline Linux
`drivers/media/platform/synopsys/hdmirx` and, for I2S7,
`sound/soc/rockchip/rockchip_i2s_tdm.c` (GPL-2.0). The KS code is written
from the Microsoft AVStream documentation. `tools/hdmirx/audiotest/run.sh`
tests the arithmetic of the sound on Linux.
