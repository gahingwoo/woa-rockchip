# 在板子上直接更新 UEFI 固件

[English](README.md) | 简体中文

不需要另一台电脑，直接把最新的 UEFI 固件写进正在使用的这块板子。分区、文件和 UEFI 设置都会保留。

| 板子 | |
|---|---|
| 泰山派 1M、3M、4M，ArmSoM CM5-IO（固件在 eMMC） | 支持 |
| Radxa ROCK 4D（固件在 SPI 闪存） | 不支持：请用电脑上的 [Maskrom Studio](https://github.com/gahingwoo/maskrom-studio) |

**Windows**：打开工具包里的 `firmware-update` 文件夹，双击 `rockchip-firmware-update.cmd`。

**Linux**：运行 `sudo ./rockchip-firmware-update.sh`。脚本在 `rockchip-firmware-update-linux-arm64.tar.gz` 里，也在本仓库的 [tools/armbian](../armbian)（需要 gcc）。

工具会显示当前版本和新版本，确认后才写入。写完请重启。

| 选项（Windows / Linux） | |
|---|---|
| `-Check` / `--check` | 只检查，不写入 |
| `-File x.img -Sums SHA256SUMS.txt` / `--file` `--sums` | 使用已下载的文件，也支持 `.img.gz` |
| `-Lang zh` / `--lang zh` | 语言 |

## 开始之前

- **接好电源，写入时不要断电。** 写入约一分钟。UEFI 固件只有一份，如果这时断电，板子就无法启动，需要用电脑上的 Maskrom Studio 重新写固件。你的文件不受影响。
- **BitLocker**：请先备好恢复密钥。如果密钥存在 TPM 里，工具会停下，并给出暂停 BitLocker 一次重启的命令。
- **安全启动**：不用做什么，密钥属于会保留的设置。
- 板子必须是从 eMMC 里的固件启动的，不能是从自带固件的 SD 卡启动的。

## 换回旧固件

写入前会先保存旧固件，位置是 `C:\ProgramData\rockchip-firmware-update` 或 `/var/lib/rockchip-firmware-update`。重启之后，用 `-File old-firmware-....img -Sums old-firmware-....img.sha256` 写回去。这个文件里也有你的 UEFI 设置，请不要发给别人。

如果提示“写入失败”：不要重启，再运行一次更新。

## 工作原理

`fwcore.c` 里是各板子的布局和写入顺序，`main.c` 负责在 Windows 和 Linux 上读写磁盘。文件属于别的板子、校验和不对，或者有分区占用了固件的位置，工具都会拒绝。先写 idblock（DDR 初始化和 SPL），其中第二个位置先于第一个；再写 FIT（TF-A、EDK2）。每一块都先清掉第一个扇区，最后才写回它，所以断电不会留下一份只写了一半却被启动的固件。只写有变化的扇区，写完全部读回核对。

    python3 tools/firmware-update/tests/test_update.py

用生成的镜像测试四种板子，并在每一次写入时模拟断电。
