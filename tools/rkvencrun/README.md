# rkvencrun

Encodes H.264 or HEVC with the RK3588's video encoder through
[rkvenc](../../drivers/video/rkvenc). Run it as administrator.

    rkvencrun info                      version register, IOMMU, counters
    rkvencrun check                     the driver must refuse wrong requests
    rkvencrun encode out.h264           a generated 1920x1080 picture at QP 26

Options of `encode`:

| Option | Meaning |
|---|---|
| `--qp N` | 0 (best) to 51 |
| `--size WxH` | 64 to 4096, even |
| `--profile N` | 66 baseline, 77 main, 100 high (default), `hevc` |
| `--in picture.nv12` | encode this picture, NV12 without padding |
| `--save-source source.nv12` | also write the pictures that were encoded |
| `--count N` | N pictures of a moving scene; with `--in`, N times the same |
| `--gop N` | an IDR picture every N; without it only the first one is |
| `--scene N` | another scene every N pictures |
| `--noise N` | new noise of up to N on the brightness of every pixel, for a scene that needs bits |
| `--bitrate N` | hold N kbit/s instead of a fixed QP |
| `--vbr` | with `--bitrate`: let the rate vary more |
| `--low-latency` | with `--bitrate`: pay back large pictures sooner |
| `--fps N` | pictures per second the bit rate is for, 30 |
| `--still` | the encoder's tuning for still scenes; HEVC: only adaptive QP, with `--bitrate` |
| `--log pictures.csv` | type, QP, bits and time of each picture |

Compare the result with its source on a PC:

    ffmpeg -i out.h264 -f rawvideo -pix_fmt nv12 -s 1920x1080 -i source.nv12 -lavfi psnr -f null -

    msbuild tools\rkvencrun\rkvencrun.vcxproj /p:Configuration=Release /p:Platform=ARM64
