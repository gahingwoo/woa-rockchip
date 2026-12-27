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

## RK3576：只管这个口的 5 V

泰山派 3M 和 CM5-IO 在 Windows 下没人看着这个口：只有上电前就插好的设备才有 5 V。它们的 FUSB302 用 `ACPI\RKCP7302`，这时 `rkusbcpd` 只是一个主机口：每 200 ms 看一次 CC，来了设备就打开 VBUS，拔掉就关，充电器和电脑永远不给电。没有 PD、没有 DisplayPort、不碰 PHY 寄存器；通道保持固件设的样子，所以后插的 USB 3 设备如果反着插，就跑 USB 2.0 速度。默认不装（`install.cmd /optional`），只在模拟芯片上测过，没上过板。

设备要由固件发布，现在还没有。`_CRS` 里是 `I2cSerialBusV2` 和一个 `GpioIo`（VBUS 开关），不需要中断。

| | 泰山派 3M | CM5-IO |
|---|---|---|
| FUSB302 | `\_SB.I2C2` 0x22 | `\_SB.I2C0` 0x22 |
| VBUS 开关 | GPIO0_B6 | GPIO2_B6 |

VBUS 的 `GpioIo` 必须写 `IoRestrictionNoneAndPreserve`：不写的话，更新驱动时 rk3xgpio 会把脚拉低，口上的硬盘会断电。泰山派 3M 的这条总线上还有 RTC，固件的运行时服务读它时不经过 Windows：撞上时这边只丢一次读数，但读到的时间可能是错的。

## 上板测试

1. 带 ACPI 节点的固件、选项打开、装好驱动，开机不插任何东西。
2. 登录后插 USB-C 转 DP（pin C），两个方向各至少 5 次：有画面，`Pd_State` 4、`Pd_Lanes` 4。拔掉：显示器移除。
3. 扩展坞（pin D）：有画面，坞上 USB3 设备是 SuperSpeed。
4. 插着转接头开机：接管时不黑屏。
5. U 盘、手机充电器、电脑接到这个口：只有 sink 才给 VBUS。
6. 插拔 50 次后关机、重启都正常（无 WHEA）。
