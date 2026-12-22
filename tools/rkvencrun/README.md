# rkvencrun

Encodes one H.264 picture with the RK3588's video encoder through
[rkvenc](../../drivers/video/rkvenc). Run it as administrator.

    rkvencrun info                      version register, IOMMU, counters
    rkvencrun check                     the driver must refuse wrong requests
    rkvencrun encode out.h264           a generated 1920x1080 picture at QP 26

Options of `encode`:

| Option | Meaning |
|---|---|
| `--qp N` | 0 (best) to 51 |
| `--size WxH` | 64 to 4096, even |
| `--profile N` | 66 baseline, 77 main, 100 high (default) |
| `--in picture.nv12` | encode this picture, NV12 without padding |
| `--save-source source.nv12` | also write the picture that was encoded |
| `--count N` | encode it N times |

Compare the result with its source on a PC:

    ffmpeg -i out.h264 -f rawvideo -pix_fmt nv12 -s 1920x1080 -i source.nv12 -lavfi psnr -f null -

    msbuild tools\rkvencrun\rkvencrun.vcxproj /p:Configuration=Release /p:Platform=ARM64
