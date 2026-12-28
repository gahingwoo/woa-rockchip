# Video playback

English | [简体中文](video.zh-CN.md)

With the [driver package](update.md) these programs decode video on the chip:

| Board | Formats | Programs tested |
|---|---|---|
| CM5-IO, TaishanPi 3M, ROCK 4D | H.264, HEVC, VP9, AV1 | Edge, Chrome, mpv |
| TaishanPi 4M | the same | Edge, Chrome, ffmpeg |
| TaishanPi 1M | none, the CPU decodes | |

TaishanPi 4M: needs driver package 0.9.0 and firmware
[v1.1-tspi4m.3](https://github.com/gahingwoo/edk2-rk3588/releases/latest) or later, where
the decoder is on. With older firmware turn on *Video decoder (experimental)* in
the setup: *Device Manager > Rockchip Platform Configuration > ACPI / Device
Tree*.

## Does my video use it?

- In Edge or Chrome open `edge://gpu` or `chrome://gpu`: "Video Decode:
  Hardware accelerated".
- mpv: start it with `--hwdec=d3d11va`.
- Other programs may still decode on the CPU: by default the driver offers
  the decoder to browsers, mpv, ffmpeg and VLC only.

If playback is slow, first check that line in `edge://gpu`. If it says
"Software only", turn the firmware option on and
[update the drivers](update.md).

10-bit video (TaishanPi 4M) is
[off by default](https://github.com/gahingwoo/wddm-mali/blob/main/docs/user-settings.md).
Recording with the chip: [video encoder](video-encoder.md).
