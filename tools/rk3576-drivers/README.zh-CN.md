# Rockchip Windows 驱动包

[English](README.md) | 简体中文

RK3576 板子以及 TaishanPi 1M、4M 的全部 Windows 驱动打成一个 zip：`rockchip-drivers-arm64-<版本>.zip`
（同一个文件也有旧名字 `rk3576-drivers-arm64-<版本>.zip`），一个版本号，一个安装脚本。
Maskrom Studio 按所选的板子安装它。从[最新正式版](https://github.com/gahingwoo/woa-rockchip/releases/latest)下载
（[`ci` 预发布版](https://github.com/gahingwoo/woa-rockchip/releases/tag/ci)里是 `main` 未经测试的构建）。

## 里面有什么

哪个驱动装到哪块板子，由 `drivers.tsv` 决定。简单说：

- RK3576 板子：eMMC、SD/SDIO、GPIO、I2C、DMA、以太网、SPI、视频解码（VDPU383）、SARADC 按键、
  40-pin UART、LED、音频（SAI 总线、ES8388 codec、HDMI 和 codec 端点）、不需要驱动的设备
  （`rk3576-null`：RK806、引脚控制器、RTC、UART2、PCIe DBI）、GPU（maliwddm）和 NPU（rknpu）。
- JLCLab (LCKFB) TaishanPi 3M：另有 GT9271 触摸屏和蓝牙。
- CM5-IO 和 ROCK 4D：另有 RK806 电源键。ROCK 4D：HAT EEPROM。
- 仅 Windows 10 上的 CM5-IO 和 ROCK 4D：NVMe（`rk3xnvme`；自带的 stornvme 在那里会蓝屏）。
  装到 Windows 10 时还会从 `PCI\CC_010802` 的 DriverDatabase 条目中删去 `stornvme.inf`
  （离线用 `win10-nvme.cmd W:\`，在线由 SYSTEM 任务完成），见[它的 README](../../drivers/storage/rk3xnvme/README.md)。
  自己调用 DISM 而不用 `install.cmd` 的工具，要在 DISM 之后运行 `win10-nvme.cmd W:\`。
- TaishanPi 4M：NVMe（`rk3xnvme11`，同一个驱动的 Windows 11 版本；自带的 stornvme 会让 Windows 卡死，
  所以会被停用）。离线用 `win10-nvme.cmd W:\ tspi4m`。
- TaishanPi 3M 和 CM5-IO：Wi-Fi，带下层过滤驱动 `bwlsdflt.sys`：Windows 10 上是 `bcmwlwdi`（WDI），
  Windows 11（到 23H2）上是 `bcmwlwifi`（WiFiCx）。
- TaishanPi 3M 和 CM5-IO：蓝牙（`bcm4345bt`）。
- JLCLab (LCKFB) TaishanPi 1M（RK3566，`tspi1m`）：同上，但没有 SPI、40-pin UART、视频解码和 NPU；另有它自己的
  触摸屏（`ft5x06`）、背光（`gp7101`）和 codec（`rk809codec`）、电源键、Wi-Fi 和蓝牙（BCM43430），24H2 起还有 USB 2.0 口（`rkcp0d20-ehci`）。
- JLCLab (LCKFB) TaishanPi 4M（RK3588，`tspi4m`），Windows 11：eMMC、GPIO、I2C、DMA、以太网、GT9271 触摸屏、
  24H2 起的 USB 2.0 口（`rkcp0d20-ehci`）和口上的 USB 1.1 设备（`rkohci`）、作为摄像头的 HDMI IN（`rk3xhdmirx`）、视频解码（`vdpu383`）、USB-C DisplayPort 热插拔（`rkusbcpd`）、RTL8852BE Wi-Fi（`rtw8852bewifi`）、GPU（maliwddm，Mali-G610），
  以及 NPU：24H2 之前是 `rknpu-kmdf`（rknpu，KMDF），24H2 起是 `rknpumcdm`（MCDM）；两者都绑定 RKCP3588，所以按版本只装一个。SD 卡和音频用 worproject v0.2 正式版里的 RK3588 版本，未经改动
  （`wp-dwcmshc`、`wp-rk3xi2sbus`、`wp-csaudiork3x`、`wp-es8323`）：我们的同名驱动面向 RK3576。
  另有 Recovery 键（`rk3xsaradc`，作电源键）和状态 LED（`rkled`）。`rk3576-null` 给调试串口、PCIe 寄存器和引脚控制器起名字。
  只有加 `/optional` 才装的：实验性的[视频编码器](../../docs/video-encoder.zh-CN.md)（`rkvenc`）。
- 泰山派 3M：另有 RK3576 编码器用的 `rkvenc`（H.264）。CM5-IO 和 ROCK 4D 要加 `/optional`。
- 泰山派 3M 和 CM5-IO：另有 `rkusbcpd`，管 USB-C 口上的显示器和这个口的 5 V，固件要声明这个接口（"USB-C DisplayPort" 打开）。
- 其他任何 RK3576 板子，固件用 edk2-rk3576 构建（`rk3576`）：芯片自身的驱动，见[下文](#其他-rk3576-板子)。
- 其他任何 RK3588 或 RK3588S 板子（`rk3588`）：GPU、视频解码、NPU 和 USB 2.0 口，见[下文](#其他-rk3588-板子)。

Windows 10（19041 到 19045）和 Windows 11 各装适合自己版本号的驱动：Windows 10 上以太网用
`dwc_eqos10`（NetAdapterCx 2.0），不用 `dwc_eqos`。目标 Windows 版本还没有构建的驱动，`install.cmd` 会逐个说明。

固件没有发布对应设备的驱动不会绑定任何东西。驱动包是测试签名的，`certs\` 里是签名证书。

## 安装

必须打开测试签名（`bcdedit /set testsigning on`）。

装进正在运行的 Windows，在管理员命令提示符里运行，然后重启：

    install.cmd /online rock4d
    shutdown /r /t 0

它先按 CPU 核心和中断控制器检查电脑用的是不是这块板子的芯片，不是就不做任何改动。

装完尽快重启。重启之前不要停用、启用或重启任何设备，尤其是显卡：Windows 会在桌面运行时换掉它的驱动，关机可能卡住。

它只暂存驱动（`pnputil /add-driver`，从不加 `/install`：现在什么都不会启动），
并把没有驱动或驱动比包里旧的设备标记为下次启动时重装，现在不在线的设备也标记（回来时重装）。它从不标记 SD/eMMC 主控（dwcsdhc、dwcmshc），
因为 Windows 可能正从它们启动；以太网卡只有在没有驱动时才标记。对 SD/eMMC 主控，它改为把服务的 ImagePath
指向 DriverStore 里新包的 `.sys`，下次启动时这个服务的所有设备都加载新映像。只有新 INF 与旧 INF 仅 DriverVer 不同时才这样做，
否则新驱动要靠离线安装。日志里有在 WinPE 下撤销的命令。在没有设备绑定新包之前，不要从 DriverStore 删除它（`pnputil /delete-driver`）：服务正从它运行。

重启两分钟后，一个 SYSTEM 计划任务（`rk3576-drivers-verify`）检查每个被标记的设备，以及驱动包匹配的其他在线设备（重启后设备可能换了实例 ID），是否用上了新驱动，并用 `sc qc` 检查 SD/eMMC 主控服务是否在新映像上。
没用上的设备会再标记一次，需要再重启一次：没有用户登录时任务自己重启 Windows，有人登录时只提示
（消息、登录时的提示、应用程序事件日志）。之后任务删除自己。日志在 `%ProgramData%\RK3576\drivers\verify-bound.log`。

从 0.6.1 之前的驱动包升级时，旧的音频设备（`CSAUDIO\RK&CLTR\0` 等）会留下来，Windows 会在它们之后给新端点编号（“Microphone (4- Rockchip I2S Audio (WDM))”）。同一个任务会删除这些不在线的旧实例及其端点，并重新编号；名字在下次重启后生效。

屏幕上只显示每个驱动和接下来要做什么；设备、服务和文件的细节都在最后给出的日志里。想先看全部内容而不做任何改动：

    powershell -ExecutionPolicy Bypass -File install-online.ps1 -Board rock4d -Plan

装进没有运行的 Windows（在 WinPE 里，`W:` 下有 `W:\Windows`）：

    install.cmd W:\ cm5io

DISM 把驱动包放进镜像的 DriverStore。它是否会把已有的 SD/eMMC 主控服务切到新映像，还没在板子上确认过：
首次启动后运行一次 `install.cmd /online <board>`，没切过去它就切，已经切过去则什么也不做。它还会删除旧的音频设备（见上）。

板子写 `tspi3m`、`cm5io`、`rock4d`、`tspi1m` 或 `tspi4m`；其他 RK3576 板子写 `rk3576`，其他 RK3588 板子写 `rk3588`。

## 其他 RK3576 板子

适用于固件用 [edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576#from-a-new-board-to-windows-or-linux) 构建的板子，Windows 10（19041 起）或 Windows 11（到 23H2）。

    install.cmd /online rk3576
    install.cmd W:\ rk3576

第一行用于正在运行的 Windows：先检查 ARM64、管理员权限、Secure Boot、测试签名，以及固件是否描述了 GPU（`ACPI\RKCP7402`）。
缺什么就告诉你怎么做，并且不做任何改动。第二行用于 WinPE，不检查板子：新装的 Windows 第一次启动前就需要 eMMC、SD 和 NVMe 驱动。

| 安装的驱动 | 固件描述了什么就能用 |
|---|---|
| eMMC、SD 和 SDIO、GPIO、I2C、DMA、SPI、以太网、视频解码、GPU、显示、NPU | 对应的模块，公用的表里已有 |
| Windows 10 上的 NVMe（`rk3xnvme`） | PCIe |
| HDMI 音频、ES8388 codec（`es8323`） | 音频总线；I2C 上的 codec |
| ADC 按键和耳机检测（`rk3xsaradc`）、40-pin UART、LED（`rkled`） | 板子自己的表 |
| RK806 的电源键（`rk806pwrkey`） | `PwrKey.asl` |
| 用 FUSB302 的 USB-C 口（`rkusbcpd`）：DisplayPort、5 V | FUSB302，写成 `RKCP7302` |
| H.264 编码器（`rkvenc`，实验性） | `Venc.asl` |

没有对应设备的驱动只是等着，不改变任何东西。已经在用别人驱动的设备保持不变。Wi-Fi 和蓝牙模块、触摸屏、HAT EEPROM 属于某块板子自己的电路，所以不装。USB 用 Windows 自带的驱动。

## 其他 RK3588 板子

适用于装了 Windows 11 的 Orange Pi 5、ROCK 5B、NanoPC-T6 等。GPU 驱动我们只在 TaishanPi 4M 上测试。
固件必须描述 GPU：[用什么固件、怎么打开](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md)。
联网后（要下载 GPU 的固件），在管理员命令提示符里运行：

    install.cmd /online rk3588
    shutdown /r /t 0

它先检查 ARM64、Windows 11、管理员权限、Secure Boot、测试签名、GPU 设备，以及 GPU 上有没有别的驱动。
缺什么就告诉你怎么做，并且不做任何改动。要删除它装的东西（也只删这些），用同一个包：

    install.cmd /uninstall rk3588
    shutdown /r /t 0

先保存好工作，卸载后马上重启。显卡驱动是在桌面运行时卸掉的，这次关机可能卡住：如果“正在重新启动”超过十分钟，就按 RESET 或断电再上电。

| 安装的驱动 | 设备 | 需要 |
|---|---|---|
| `maliwddm` | GPU，`RKCP7410` | 固件描述 GPU |
| `vdpu383` | 视频解码，`RKCP0381` 和 `RKCP0981` | 固件里的视频解码选项 |
| `rknpumcdm`（24H2 起）或 `rknpu-kmdf` | NPU，`RKCP3588` | 固件里的 NPU 选项 |
| `rkcp0d20-ehci`（24H2 起） | USB 2.0 口，`RKCP0D20` | |
| `rkohci` | 接在这些口上的 USB 1.1 键盘和鼠标，`RKCP0D21` | |

选项没打开时，驱动先等着，设备出现后会自动装上。已经在用 worproject 驱动的 USB 口保持不变。

在 WinPE 里装进没有运行的 Windows：

    install.cmd W:\ rk3588
    install.cmd W:\ rk3588 /base

第一行装上面这些驱动，再加上新装的 Windows 启动所需的：eMMC、SD 卡、NVMe、GPIO、I2C、DMA 和以太网。
第二行只装启动所需的和 USB 2.0 口的驱动，并停用 Windows 自带的 SATA 驱动，它在这颗芯片上会卡死；
[安装程序](../../docs/install-rk3588.zh-CN.md)用的就是它。这两行都不检查板子。

在正在运行的 Windows 里，其余驱动是有意不装的：

- SD、eMMC、以太网、I2C、GPIO、DMA 和音频：这些板子大多已经在用 worproject 的
  [驱动](https://github.com/worproject/Rockchip-Windows-Drivers)。同一个设备有两个驱动会互相顶替，而 Windows 可能正从那块盘运行。
- 触摸、Wi-Fi、蓝牙、USB-C、HDMI IN、按键和 LED：取决于我们板子上的芯片和引脚。

固件不提供 GPU 温度时，驱动会自己保持固件设的 GPU 频率。重启两分钟后会弹出消息说明（家庭版没有），
`%ProgramData%\RK3576\drivers\verify-bound.log` 里也有。

## 固件里没有 GPU

适用于 `rk3588` 和 `rk3576`：安装时提示 “The firmware does not describe the GPU”，而你的板子又没有带 GPU 的固件。
带 GPU 的新固件仍然是更好的办法；以后换成这种固件时，这张表可以留着，它会自己隐藏。

    install.cmd /online rk3588 /gputable
    shutdown /r /t 0

（或 `rk3576`）。RK3588 的表里有 GPU 和视频解码，RK3576 的只有 GPU；加 `/nogpu` 或 `/novideo` 可以去掉其中一项。固件自己有的设备不会放进表里。除了驱动，它还把一张描述 GPU 的 ACPI 表放到 `System32\acpitabl.dat`，Windows 启动时会加载。
这张表也负责给 GPU 上电；上电不成功就没有 GPU，其余一切照旧。以下情况安装会停下，不做任何改动：

- 芯片和板子名不符，或者八个核心不全；
- 固件里已经有 GPU，或者别的设备在用 GPU 的寄存器；
- 已有一个不是这个包放的 `acpitabl.dat`；
- 测试签名没打开、Secure Boot 开着，或者休眠开着（`powercfg /h off`；这张表在的时候不要打开休眠）。

安装时会先说明以下几点，得到确认后才改动（`/yes` 表示直接同意）：

- 这张表不设置 GPU 的电压，芯片过热时也不会让板子复位。**请装散热片。**固件已经启用的过热复位会保留。
- 固件没有运行温度传感器时（edk2-rk3588 的正式版就是这样），RK3588 的 GPU 保持在约 297 MHz：桌面仍有每秒 60 帧，3D 大约是一半的速度。有传感器时驱动最高跑到 750 MHz，需要固件给出 750 mV。
- 这张表在的时候，休眠和快速启动必须一直关着。

表给不了 RK3588 板子的：NPU（供电来自板子上的稳压器），以及 USB 2.0 口上的 USB 1.1 设备（键盘、鼠标）。它们需要[我们的固件](https://github.com/gahingwoo/edk2-rk3588/releases/latest)。

重启两分钟后，`verify-bound.log` 会写明 GPU 来自固件还是来自这张表。要去掉这张表：

    install.cmd /uninstall rk3588
    shutdown /r /t 0

`/uninstall rk3588` 会连驱动一起删除，`/uninstall rk3576` 只删这张表。如果文件已经不是当初写入的那个，就不动它。

**装了以后 Windows 启动不了：**反复断电再上电，直到出现自动修复。疑难解答 > 高级选项 > 命令提示符，找到 Windows 所在的盘（这里是 `C:`），运行后重启：

    del C:\Windows\System32\acpitabl.dat

源码和理由：[`tools/gpu-table`](../gpu-table/rk3576-gpu.asl)。

## 从其他程序调用

已经问过用户的程序加上 `/window`：

    install.cmd /online rk3588 /gputable /window
    install.cmd /online rk3588 /keep /window
    install.cmd /uninstall rk3588 /window

只用于 `rk3588` 和 `rk3576`，需要管理员权限。它什么都不问；如果只差这两样，它会为这张表关闭休眠、打开测试签名；
最后输出一行 `##result ` 加 JSON：

    ##result {"format":1,"board":"rk3588","state":"refused","codes":["other_table"],"table":["gpu","video"]}

| `state` | 退出码 | |
|---|---|---|
| `done` | 0 | 重启 Windows |
| `restart` | 4 | 测试签名从下次启动起生效。什么都还没装：重启后再运行一次 |
| `refused` | 1 到 3 | 没有任何改动，原因在 `codes` 里 |
| `failed` | 1 | 有一步失败：用 `/uninstall` 删掉已经装进去的 |

`codes` 的名字见[英文版](README.md#from-another-program)，不会改名，以后可能增加。`/keep` 用于更新的包：
已经在用的我们的表会保留，各部分不变，也不会自己加上表。`manifest.json` 里的 `"interface": 1` 表示这个包支持这些。

## Wi-Fi 固件和蓝牙 patchram

Broadcom 固件不允许再分发，所以不在驱动包里。`install-firmware.ps1` 先找 U 盘（根目录或 `brcm` 文件夹），
没有再从固定的提交下载（GitHub，然后 jsDelivr），校验 SHA-256，
写到 `System32\drivers\brcm`；已经在位的文件保持不动。它也下载蓝牙 patchram（`BCM4345C5.hcd`、`BCM4362A2.hcd`）；
没有它，控制器跑 ROM 固件。`install.cmd` 安装 `bcmwlwdi`、`bcmwlwifi` 或 `bcm4345bt` 时会运行它：
在线安装总会运行，离线安装要有 PowerShell 和网络（普通 WinPE 两样都没有）。否则在第一次启动后用管理员身份运行，然后重启：

    powershell -ExecutionPolicy Bypass -File install-firmware.ps1 -Chip 43456   （TaishanPi 3M）
    powershell -ExecutionPolicy Bypass -File install-firmware.ps1 -Chip 43752   （CM5-IO）
    powershell -ExecutionPolicy Bypass -File install-firmware.ps1 -Chip 43430   （TaishanPi 1M）

`woa-wifi-fix.ps1` 查出 Wi-Fi 为什么不工作，补上缺少的文件，重启 Wi-Fi 设备并检查结果；参数和退出码写在脚本开头。
右键点它，选“使用 PowerShell 运行”。

TaishanPi 4M：`install.cmd` 还会运行 `install-gpu-firmware.ps1`（把 Mali-G610 的固件 `mali_csffw.bin` 放进
`System32\drivers`）和 `drivers\rtw8852bewifi\install-firmware.ps1`（把 RTL8852B 的文件放进
`System32\drivers\rtw89`），同样从固定的 linux-firmware 提交下载。

Windows 10 on Arm 的 Windows PowerShell 是 x86 程序；这时脚本经 `Sysnative` 写入，文件会到真正的 `System32`。

`drivers\bcmwlwdi` 和 `drivers\bcmwlwifi` 里也各有一份，给只暂存驱动文件夹的工具用（Maskrom Studio 的首次启动从那里运行它）。INF 没有列出它，所以目录文件、DISM 和 pnputil 都不管它。

## Windows 10 上板检查（ROCK 4D）

还没在 ROCK 4D 上跑过。把包 `install.cmd W:\ rock4d` 装进 19045 镜像后（或 `/online` 再重启）：

1. `pnputil /enum-devices /problem` 里没有 RK3576 设备（代码 10、31、39）。
2. `Get-PnpDevice -PresentOnly | ? Status -ne OK` 除了故意不装驱动的设备外为空。
3. NVMe：磁盘用的是 `rk3xnvme` 而不是 stornvme；来回拷几 GB 不蓝屏。
4. 以太网（`dwc_eqos10`）：拿到 DHCP 地址，能 ping 通网关。
5. 电源键（`rk806pwrkey`）按电源选项生效；LED（`rkled`）闪；`tools\eeprom` 能读 HAT EEPROM（`rkeeprom`）。
6. HDMI 音频和 codec 有声；SARADC 按键和耳机检测可用；`vdpu383test` 能解码；40-pin UART 和 SPI 示例能跑。
7. 前面板 USB 和蓝牙（系统自带驱动）：键盘可用，手机能配对。

第一次启动时设 `AutoReboot=0` 并准备好救援 Windows，蓝屏信息才能看清。

## 构建

`.github/workflows/drivers.yml` 用同一个提交构建并签名本仓库的驱动（`build-woa.ps1`），
从 wddm-mali 和 woa-rockchip-npu 最近一次成功的构建取 maliwddm 和 rknpu（rknpumcdm 取自同一次构建），按 SHA-256 取 worproject 的 v0.2 正式版，再运行 `assemble.py`；Windows 10 会装到的驱动若要求高于 KMDF 1.31，它会报错（GPU 和 NPU 只警告）。
`test_assemble.py` 测试它；工作流还会在 Windows runner 上为每块板子规划一次在线安装，
并用 `test_online.ps1` 拿虚构的设备跑一遍重启后的检查。`rk3576` 还会在 Windows on ARM runner 上暂存一遍，`rk3588` 真正安装并卸载一次，都没有对应硬件。
