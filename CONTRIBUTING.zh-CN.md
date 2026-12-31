# 参与进来

[English](CONTRIBUTING.md) | 简体中文

大小改动都欢迎。大部分不需要板子，也不需要 Windows。

- **告诉我们用得怎么样**：开一个 [issue](https://github.com/gahingwoo/woa-rockchip/issues/new)，写上板子、Windows 版本、什么能用、什么不能用。失败和成功一样有用。中文也可以。
- **改正或翻译一页文档**：直接点 GitHub 上的铅笔图标。英文页 `X.md` 的中文版是 `X.zh-CN.md`；[crashdump](docs/dev/crashdump.md) 和 [wifi](docs/dev/wifi.md) 还没有中文版。
- **修驱动**：往下看，一个晚上就够。

## 下载和测试

在 Linux（或 WSL）上，需要 git、gcc、make 和 python3：

```sh
git clone https://github.com/gahingwoo/woa-rockchip
cd woa-rockchip
tools/checks/run.sh     # 10 秒：INF、脚本、驱动逻辑
```

如果以前克隆过，而 `scripts` 这一项报换行符的问题，运行一次 `git rm -rq --cached . && git reset --hard`（先提交自己的改动）。

## 编译，不需要 Windows 电脑

GitHub 会在你自己的 fork 里免费编译并测试签名：

1. Fork 本仓库，在你的 fork 里打开 **Actions** 并启用。
2. 推送你的分支，然后 **Driver package** > **Run workflow** > 选你的分支。
3. 大约 10 分钟后，那次运行里有 `rockchip-drivers-arm64`：所有板子的全部驱动，带 `install.cmd`。

有 Windows ARM64 电脑、装了 Visual Studio 2022 和 WDK 的话，可以在本机编译单个驱动：[编译](docs/dev/building.zh-CN.md)。

## 在板子上试

Windows 要打开测试签名（`bcdedit /set testsigning on`），用我们的工具装的系统已经打开。解压下载的文件，用管理员运行：

```
install.cmd /online tspi3m
shutdown /r /t 0
```

板子名：`tspi3m`、`cm5io`、`rock4d`、`tspi1m`、`tspi4m`，其他 RK3576 板子用 `rk3576`，其他 RK3588 板子用 `rk3588`。

**出了问题，但 Windows 能启动：**设备管理器，找到设备，驱动程序，**回退驱动程序**。

**Windows 启动不了：**连续几次启动失败后会进入自动修复。疑难解答 > 高级选项 > 命令提示符，找到 Windows 所在的盘（这里是 `C:`），按 `oemNN.inf` 名字删掉你的驱动：

```
dism /image:C:\ /get-drivers /format:table
dism /image:C:\ /remove-driver /driver:oemNN.inf
```

eMMC 和 NVMe 驱动（`dwcsdhc`、`rk3xnvme`）是 Windows 启动用的，改它们只在可以重装的板子上试。

## 提交 PR

`git commit -s`，推送，向 `main` 开 PR。一个 PR 只做一件事；带着问题的草稿也可以。写明有没有在板子上跑过：哪块板、哪个 Windows 版本、看到了什么。“没有上板测试”也完全可以。代码或寄存器数值来自别处（Linux、手册）的，写上出处。

`contributor / check` 会自动运行，一两分钟，GitHub 繁忙时要多等一会儿。变红了，看那次运行的 summary，上面写着怎么办。改了 `drivers/` 还会编译驱动包。第一次提 PR 要等维护者点一下才开始检查；在自己的 fork 里不用等我们。

`-s` 会加一行 Signed-off-by，意思是代码是你写的，或者你有权提交（[DCO](https://developercertificate.org/)）。忘了加？`git rebase --signoff origin/main`。提交的作者始终是你。

## 代码在哪里

| 想改什么 | 看哪里 |
| --- | --- |
| 触摸、电源键 | `drivers/input` |
| 声音 | `drivers/audio`，[音频](docs/dev/audio.zh-CN.md) |
| Wi-Fi、蓝牙、有线网 | `drivers/net`、`drivers/bluetooth`，[无线](docs/dev/wireless.zh-CN.md) |
| eMMC、SD 卡 | `drivers/sd` |
| 哪块板子装哪些驱动 | `tools/rk3576-drivers/drivers.tsv`、`tools/rk3576-drivers/board-ids.tsv` |
| 把 Windows 装到 eMMC | `tools/woa-deploy/deploy-windows.cmd` |
| 托盘小工具 | `tools/rk-monitor` |
| 画面、GPU | [wddm-mali](https://github.com/gahingwoo/wddm-mali) |
| NPU | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) |

各部分怎样配合：[overview](docs/dev/overview.md)（英文）。
