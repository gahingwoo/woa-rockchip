# Video encoder (experimental)

English | [简体中文](video-encoder.zh-CN.md)

Driver package 0.9.0. ffmpeg can record with the chip. OBS cannot use it,
Edge and Chrome do not take it, and other programs usually choose Microsoft's
software encoder.

| Board | Formats | |
| --- | --- | --- |
| TaishanPi 3M | H.264 | on by default, with firmware newer than 0.7.0 |
| TaishanPi 4M | H.264, HEVC | the driver is not installed by default |

## Turn it on (TaishanPi 4M)

1. Firmware setup, *Device Manager > Rockchip Platform Configuration > ACPI /
   Device Tree*: *Video encoder (experimental)*. It is on since firmware
   v1.1-tspi4m.3.
2. As administrator, in the folder of the [driver package](update.md), then
   restart:

       install.cmd /online tspi4m /optional

3. H.264 is on after the restart. For HEVC, in the same folder:

       powershell -ExecutionPolicy Bypass -File drivers\rkvenc\encoder.ps1 -On

## Use it

    ffmpeg -i in.mp4 -c:v h264_mf -hw_encoding 1 -profile:v 100 -b:v 6M out.mp4
    ffmpeg -i in.mp4 -c:v hevc_mf -hw_encoding 1 -b:v 4M out.mp4

HEVC is for the TaishanPi 4M only. It does about 260 pictures a second at 1080p.

## Turn it off

`encoder.ps1 -Off`, or `-Remove` to remove the driver too. If
Windows hangs with it, turn the firmware option off.

Quality, other programs, browsers: [details](dev/video-encoder.md).
