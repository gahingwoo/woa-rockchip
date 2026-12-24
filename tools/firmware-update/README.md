# Update the UEFI firmware from the board itself

English | [简体中文](README.zh-CN.md)

Writes the newest UEFI firmware to the board you are sitting at, without a
second computer. Your partitions, files and UEFI settings stay.

| Board | |
|---|---|
| TaishanPi 1M, 3M, 4M, ArmSoM CM5-IO (firmware in the eMMC) | yes |
| Radxa ROCK 4D (firmware in the SPI flash) | no: use [Maskrom Studio](https://github.com/gahingwoo/maskrom-studio) on a PC |

**Windows**: in the folder `firmware-update` of the tools package, double-click
`rockchip-firmware-update.cmd`.

**Linux**: `sudo ./rockchip-firmware-update.sh`, from
`rockchip-firmware-update-linux-arm64.tar.gz`, or from
[tools/armbian](../armbian) in this repository (needs gcc).

It shows the installed and the new version and asks before it writes. Then
restart.

| Option (Windows / Linux) | |
|---|---|
| `-Check` / `--check` | look only |
| `-File x.img -Sums SHA256SUMS.txt` / `--file` `--sums` | a file you downloaded; `.img.gz` too |
| `-Lang zh` / `--lang zh` | language |

## Before you start

- **Mains power, and leave it on.** Writing takes about a minute. There is only
  one copy of the UEFI firmware: if the power fails in that minute, the board
  does not start and you write the firmware with Maskrom Studio from a PC.
  Your files stay.
- **BitLocker**: have the recovery key. If the key is in a TPM, the tool stops
  and shows the command that suspends BitLocker for one restart.
- **Secure Boot**: nothing to do, its keys are part of the settings that stay.
- The board has to be started from the eMMC firmware, not from an SD card with
  a firmware of its own.

## Going back

The old firmware is saved first, in `C:\ProgramData\rockchip-firmware-update`
or `/var/lib/rockchip-firmware-update`. After the restart, write it back with
`-File old-firmware-....img -Sums old-firmware-....img.sha256`.
The file also holds your UEFI settings: do not share it.

"The write failed": do not restart, run the update again.

## How it works

`fwcore.c` has the board table and the order of the writes, `main.c` the disk
access for Windows and Linux. It refuses a file for another board, a wrong
checksum, and a partition table in which a partition reaches into the
firmware's place. First the idblock (DDR init, SPL), its second place before
the first; then the FIT (TF-A, EDK2). Of each, the first sector is cleared
first and written last, so a cut never leaves half a firmware that is started.
Only sectors that differ are written, and everything is read back.

    python3 tools/firmware-update/tests/test_update.py

runs it on made-up images of all four boards and cuts the power at every write.
