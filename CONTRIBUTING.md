# How to help

English | [简体中文](CONTRIBUTING.zh-CN.md)

Every size is welcome. No board and no Windows are needed for most of this.

- **Tell us how it runs**: open an
  [issue](https://github.com/gahingwoo/woa-rockchip/issues/new) with your
  board, your Windows build, what worked and what did not. A failure is as
  useful as a success.
- **Correct or translate a page**: the pencil on GitHub is enough. An English
  page `X.md` has its Chinese twin in `X.zh-CN.md`;
  [crashdump](docs/dev/crashdump.md) and [wifi](docs/dev/wifi.md) have none
  yet.
- **Report a board test** in the [status table](docs/status.md): change
  `docs/dev/status.toml`, run `python3 tools/status-table.py`, commit both.
- **Fix a driver**: read on, one evening is enough.

## Get it and test it

On Linux (or WSL), with git, gcc, make and python3:

```sh
git clone https://github.com/gahingwoo/woa-rockchip
cd woa-rockchip
tools/checks/run.sh     # 10 seconds: INFs, scripts, driver logic
```

If `scripts` complains about line ends in a clone you had before, run
`git rm -rq --cached . && git reset --hard` once (commit your work first).

## Build it, without a Windows computer

GitHub builds and test-signs the drivers for you, free, in your own fork:

1. Fork the repository, open **Actions** in your fork and enable it.
2. Push your branch. **Driver package** > **Run workflow** > your branch.
3. About 10 minutes later the run has the artifact `rockchip-drivers-arm64`:
   every driver for every board, with `install.cmd`.

On a Windows ARM64 computer with Visual Studio 2022 and the WDK you can also
build one driver at home: [building](docs/dev/building.md).

## Try it on a board

Windows needs test signing (`bcdedit /set testsigning on`); an installation
made with our tools has it. Unpack the artifact and, as administrator:

```
install.cmd /online tspi3m
shutdown /r /t 0
```

The boards are `tspi3m`, `cm5io`, `rock4d`, `tspi1m`, `tspi4m`, `rk3576`
(any other RK3576 board) and `rk3588` (any other RK3588 board).

**It went wrong, but Windows starts:** Device Manager, the device, Driver,
**Roll Back Driver**.

**Windows does not start:** after a few failed starts it opens Automatic
Repair. Troubleshoot > Advanced options > Command Prompt, find the Windows
drive (here `C:`) and take your driver out by its `oemNN.inf` name:

```
dism /image:C:\ /get-drivers /format:table
dism /image:C:\ /remove-driver /driver:oemNN.inf
```

The eMMC and NVMe drivers (`dwcsdhc`, `rk3xnvme`) are the ones Windows starts
from: try a change to these only on a board you can install again.

## Send a pull request

`git commit -s`, push, open it against `main`. One topic each; a draft with a
question is fine. Say whether it ran on a board: which one, which Windows
build, what you saw. "Not tested on a board" is a fine answer. Name the source
of code or register values from elsewhere (Linux, a manual).

`contributor / check` runs by itself, a minute or two; when GitHub is busy it
waits longer. If it is red, the summary of its run says what to do. A change
of `drivers/` also builds the driver package. Your first pull request waits
for a maintainer to start the checks; your own fork never waits for us.

`-s` adds a Signed-off-by line: you wrote this or may pass it on
([DCO](https://developercertificate.org/)). Forgot it?
`git rebase --signoff origin/main`. You stay the author of your commits.

## Where things are

| You want to change | Look in |
| --- | --- |
| Touch, power button | `drivers/input` |
| Sound | `drivers/audio`, [audio](docs/dev/audio.md) |
| Wi-Fi, Bluetooth, Ethernet | `drivers/net`, `drivers/bluetooth`, [wireless](docs/dev/wireless.md) |
| eMMC, SD card | `drivers/sd` |
| Which board gets which driver | `tools/rk3576-drivers/drivers.tsv`, `tools/rk3576-drivers/board-ids.tsv` |
| Installing Windows on the eMMC | `tools/woa-deploy/deploy-windows.cmd` |
| The tray app | `tools/rk-monitor` |
| Picture, GPU | [wddm-mali](https://github.com/gahingwoo/wddm-mali) |
| NPU | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) |

How the parts fit together: [overview](docs/dev/overview.md).
