# Video encoder (experimental)

English | [简体中文](video-encoder.zh-CN.md)

TaishanPi 4M only, driver package 0.9.0, off by default. ffmpeg can record
H.264 and HEVC with the chip. OBS cannot use it, Edge and Chrome do not take
it, and other programs usually choose Microsoft's software encoder.

## Turn it on

1. Firmware setup, *Device Manager > Rockchip Platform Configuration > ACPI /
   Device Tree*: *Video encoder (experimental)*. Needs firmware newer than
   v1.1-tspi4m.1.
2. As administrator, in the folder of the [driver package](update.md), then
   restart:

       install.cmd /online tspi4m /optional

3. After the restart, in the same folder:

       powershell -ExecutionPolicy Bypass -File drivers\rkvenc\encoder.ps1 -On

## Use it

    ffmpeg -i in.mp4 -c:v h264_mf -hw_encoding 1 -profile:v 100 -b:v 6M out.mp4
    ffmpeg -i in.mp4 -c:v hevc_mf -hw_encoding 1 -b:v 4M out.mp4

The encoder does about 260 pictures a second at 1080p.

## Turn it off

The same command with `-Off`, or `-Remove` to remove the driver too. If
Windows hangs with it, turn the firmware option off.

Quality, other programs, browsers: [details](dev/video-encoder.md).
