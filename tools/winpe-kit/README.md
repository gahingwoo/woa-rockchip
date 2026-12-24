# The WinPE kit

WinPE starts the board and installs Windows. Microsoft's terms do not let us
publish it, so a release has only our half, `rockchip-winpe-kit-<version>.zip`.
Maskrom Studio puts it together with the WinPE in the user's own Windows ISO
(`sources\boot.wim`), on Windows, macOS and Linux.

| In the zip | What it is |
|---|---|
| `media/` | goes onto the medium: drivers, deploy scripts, tools, licences |
| `offline/` | NVMe drivers that go only into `boot.wim` |
| `registry/<release>/` | what DISM writes into the SYSTEM hive for each storage driver |
| `image/startnet.cmd` | the first script WinPE runs |
| `kit.json` | which driver is for which SoC and Windows build |

The storage drivers are in the image. `woa-debug\load-drivers.cmd` loads the
others from the medium.

`.github/workflows/winpe.yml` makes the kit:

    registry.ps1 -Kit C:\kit                       (Windows, needs the ADK's DISM)
    python make-kit.py <version> C:\kit <out.zip>

To add a storage driver, add a row with `winpe` to
`tools/woa-deploy/boot-set.tsv` and a line to `offline` in `kit.json`;
`make-kit.py` stops when the two disagree.
