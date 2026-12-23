# Hardware H.264 and HEVC encoder (experimental)

English | [简体中文](video-encoder.zh-CN.md)

On the JLCLab (LCKFB) TaishanPi 4M (RK3588), Windows programs can record
H.264 and HEVC (H.265) with the chip's encoder. It is experimental and off by
default. Both formats passed their test on that board.

It is not in release 0.8.1. Until the next release, take the driver package of
the [`ci`](https://github.com/gahingwoo/woa-rockchip/releases/tag/ci) build,
which is untested as a whole. The firmware must be newer than v1.1-tspi4m.1.

## Turn it on

1. In the firmware setup, turn on *Video encoder (experimental)*.
2. As administrator, in the folder of the
   [driver package](../tools/rk3576-drivers/README.md), then restart:

       install.cmd /online tspi4m /optional

3. After the restart, in the same folder:

       powershell -ExecutionPolicy Bypass -File drivers\rkvenc\encoder.ps1 -On

This lets every desktop program open the encoder driver. Add `-Store` to
allow Store apps too.

## Which programs use it

| Program | Uses it |
|---|---|
| ffmpeg | yes: `-c:v h264_mf -hw_encoding 1`, or `hevc_mf` for HEVC. Both tested on the board |
| Other programs that ask Media Foundation for a hardware encoder | they should, not tested |
| Programs that leave the choice to Windows | no: Windows prefers Microsoft's software encoder. Tested with its MP4 writer. Camera and Clipchamp may do the same, not tested |
| OBS 33.0.3 | no, it has no Media Foundation encoder. It needs [pull request 11993](https://github.com/obsproject/obs-studio/pull/11993) or a plugin |
| Edge, Chrome | only with an unsafe switch, see below |

With ffmpeg, name the profile; without it ffmpeg takes baseline, which needs
more bits for the same picture:

    ffmpeg -i in.mp4 -c:v h264_mf -hw_encoding 1 -profile:v 100 -b:v 6M out.mp4

HEVC, Main profile, 8 bit:

    ffmpeg -i in.mp4 -c:v hevc_mf -hw_encoding 1 -b:v 4M out.mp4

Ordinary 8-bit video (`yuv420p`) goes in as it is; `-pix_fmt nv12` is not needed.

`encoder.ps1 -On` first records a second of each. If HEVC fails there, it says
so and leaves HEVC out. The encoder has no B pictures.

Speed of the encoder on the board, both formats about the same: 720p 570,
1080p 260 and 2160p (HEVC) 66 pictures a second. At 4 Mbit/s HEVC came out
0.7 dB better than H.264 in a noisy 720p test scene; compare them on your own
video.

## Edge and Chrome

They load only encoders signed by Microsoft, and ours is not. They take ours
only when started with this switch, with all their windows closed first:

    msedge.exe --allow-third-party-modules

**What it costs:** any DLL, not only Microsoft's, can then load into the
browser's sandboxed processes. That removes a protection against malicious
websites and software. Use it for a test, not for everyday browsing. Nothing
in this project sets it. Edge was tested this way with a stand-in, not yet with
this encoder; Chrome was not tested.

## Turn it off

    powershell -ExecutionPolicy Bypass -File drivers\rkvenc\encoder.ps1 -Off

`-Remove` instead of `-Off` also removes the driver. Then turn the firmware
option off. Without any option the script shows what is on.

If Windows hangs or crashes with it, turn the firmware option off; more in the
[driver's README](../drivers/video/rkvenc/README.md#if-something-goes-wrong).
How it works: [design](VIDEO-ENCODE.md).
