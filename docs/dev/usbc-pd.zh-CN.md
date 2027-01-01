# USB-C 热插拔：rkusbcpd

[English](usbc-pd.md) | 简体中文

在泰山派 4M 上，以前只有固件在开机时协商一次 PD 和 DisplayPort Alt Mode，进 Windows 后没人应答这个口，开机后插上（或拔下再插）的 DP 转接头没有画面，只能重启。`rkusbcpd` 在 Windows 下接管这个口。2026-12-21 在泰山派 4M 上板通过：开机后再插转接头、重插 DP 线、翻面插转接头，画面都能恢复（配合 wddm-mali UsbcDp 2）。需要 main eeffc33 或更新的 rk3xi2c。

## 选择：一个小的 KMDF 驱动，不用 UcmCx

FUSB302 不是 TCPCI 芯片，`UcmTcpciCx` 驱动不了它。写 `UcmCx` 客户端照样要自己的 PD 栈，还多出不需要的东西（角色交换、充电界面、数据角色切换；这个口始终是主机）。`rkusbcpd` 只做板子缺的：PD 2.0（5 V 源、DFP）、VCONN、DP Alt Mode（发现、进入、配置、Attention）、VBUS、SBU 偏置脚和 USBDP PHY 的通道映射。USB 数据仍由系统自带的 xHCI 驱动负责。PD 代码移植自固件的 `Fusb302Lib`，它在这块板上进过 alt mode（2026-12-16）。

## 交接

ACPI `\_SB.I2C1.PDC0`（`RKCP0302`）只在设置里 "USB-C DisplayPort" 打开时出现（否则 AcpiPlatformDxe 把它的 `_STA` 置 0）。固件没有运行时部分，交接就是它留下的状态：

- 口空闲：FUSB302 复位、VBUS 关、HPD 位 00。驱动开始监视。
- 已进 alt mode：PD 会话保持（Rp、自动 GoodCRC），DP 已上电，HPD 强制为高。驱动接管：`Soft_Reset`（重置 MessageID，不退出模式）、重新签约、发现、`DP Status`。ACK 说明模式仍在；PHY 的通道数与引脚分配一致时不再发 `Configure`。`Soft_Reset` 没有应答：发 Hard Reset，从头再来。
- USB 设备或电源：像开机时一样重新探测。

## 与 maliwddm 的接口

命名回调对象 `\Callback\RkUsbcPort0`（`drivers/include/rk_usbc_port.h`），工作线程在 PASSIVE_LEVEL 调 `ExNotifyCallback`：`StateChanged`（插拔、HPD、IRQ_HPD）、`PhyPrepare`（PHY 复位前，maliwddm 停止访问 PMA、等 HwLock 后确认；不确认就推迟）、`PhyDone`（新映射就绪、DP 已上电，maliwddm 重新 `MwDpStart`）、`Query`（maliwddm 后启动时查询）。PHY 复位要所有监听者确认；PHY 里 DP 已上电而没有监听者（maliwddm `UsbcDp` 1，或开机时还没启动）就一直等。启动进度（`Services\rkusbcpd\Parameters` 的 `Stage`）和开关 `Disable` = 1 见 `drivers/usb/rkusbcpd/README.md`。`UsbcDp` = 2 时，开机没插也保留 DP 子设备。

Pin D 是 2 条 DP + USB3，pin C/E 是 4 条 DP、无 USB3（USB GRF 的 0x001C 为 0x1189：端口关掉但仍计数；0x1100 是打开，0x0188 会让端口消失）。改映射会复位 PHY，正在用的 USB3 链路会断开重连。

## RK3576：TaishanPi 3M 和 CM5-IO

这两块板的 FUSB302 用 `ACPI\RKCP7302`。驱动做什么，由固件声明的内容决定：

| `_CRS` | 固件设置项 | `rkusbcpd` |
|---|---|---|
| I2C、INT_N、三个 `GpioIo`（VBUS、SBU1、SBU2） | "USB-C DisplayPort"，且 PD_VO1 已上电 | 上面的全部功能，用两条 DP lane（`udphy76.c`） |
| I2C、一个 `GpioIo`（VBUS） | "USB-C port driver"（TaishanPi 3M） | 只管这个口的 5 V：没有 PD，不碰 PHY 寄存器 |

记录里的 `Pd_HostOnly` 说明是哪一种：1 表示只管 5 V，固件没能给 PD_VO1 上电时也是 1。TaishanPi 3M 上，驱动已经接管过开机前插好的显示器（2026-12-27）；为另一个方向重新设置 PHY，还没有在板子上成功过。

| | TaishanPi 3M | CM5-IO |
|---|---|---|
| FUSB302 | `\_SB.I2C2` 0x22 | `\_SB.I2C0` 0x22 |
| INT_N | GPIO0_B4 | GPIO0_B4 |
| VBUS 开关 | GPIO0_B6 | GPIO2_B6 |
| SBU1、SBU2 偏置 | GPIO4_C4、GPIO4_C5 | GPIO4_C4、GPIO4_C5 |

和 RK3588 不同的地方：

- 不管哪种 pin assignment 都只用两条 DP lane，另外两条留给 USB3。所以只有 DisplayPort 插头的方向和 PHY 现有的方向相反时，才重新设置 PHY。PHY 现有的方向是开机时插着的方向，口空着时按正插。
- 复位 PHY 期间，在 USB GRF 里关掉 `XHC0` 的 USB3 端口并改用 UTMI 时钟（0x1189），端口数不变：没有时钟的 USB3 端口在读寄存器时会返回总线错误，Windows 会因此蓝屏。这期间控制器的 PIPE 一侧保持复位（GUSB3PIPECTL 位 31），和主线的 dwc3-rockchip.c 一样：否则切换时钟之后，PHY 的 LCPLL 有时锁不住。驱动等锁定 1 秒，最多试三次。设置失败时，这个口只有 USB 2.0，没有 DisplayPort；下次插上显示器会重新设置。
- 上一次设置的情况：`Pd_PhyStep`（0 成功，1 参考时钟不是 24 MHz，2 PMA 一直在复位，3 PMA 写不进去，4 LCPLL 锁不住）、`Pd_PhyTries`、`Pd_PhyLockUs`、`Pd_PhyLcpll`（含 0xC0 为已锁定）；以及设置之前读到的：`Pd_PhyGate`（PMU1CRU GATE_CON0，位 12 和 15 是 PHY 的时钟门控）、`Pd_PhyU3`（USB3 端口）、`Pd_PhyPipe`（GUSB3PIPECTL）。
- `Remap`（Device Parameters）：1（默认）如上；0 从不重新设置，反着插的显示器不亮（`Pd_WrongSide` 为 1），把插头翻过来即可；2 对 USB 设备也重新设置，否则反着插的 USB 设备只有 USB 2.0 速度。
- `HostOnly` 设为 1（Device Parameters）：不管固件声明什么，只管 5 V。
- 固件已经供电的设备，驱动启动时不会断电：Windows 可能就装在上面。对方给出 Rp（充电器、电脑）时，这边的 5 V 总是关着。

VBUS 的 `GpioIo` 必须写 `IoRestrictionNoneAndPreserve`：不写的话，更新驱动时 rk3xgpio 会把脚拉低，口上的硬盘会断电。TaishanPi 3M 的这条总线上还有 RTC；两个设置项只要开了一个，固件的运行时服务就不再碰它，Windows 也不会把时间存进去。

## 上板测试

1. 带 ACPI 节点的固件、选项打开、装好驱动，开机不插任何东西。
2. 登录后插 USB-C 转 DP（pin C），两个方向各至少 5 次：有画面，`Pd_State` 4、`Pd_Lanes` 4。拔掉：显示器移除。
3. 扩展坞（pin D）：有画面，坞上 USB3 设备是 SuperSpeed。
4. 插着转接头开机：接管时不黑屏。
5. U 盘、手机充电器、电脑接到这个口：只有 sink 才给 VBUS。
6. 插拔 50 次后关机、重启都正常（无 WHEA）。
