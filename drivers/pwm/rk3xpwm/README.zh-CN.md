# rk3xpwm
Rockchip PWMv4 单通道(RK3576)的 KMDF 驱动,匹配 `ACPI\RKCP3007`。
状态:骨架。未用 WDK 编译,未上板。

- 每个通道一个 ACPI 设备:`_UID` 为通道号,一个 4 KiB 内存块,
  `_DSD` 给出 `clock-frequency`(Hz)和 `rockchip,pwm-name`。
  引脚复用和时钟由固件完成。
- 每个设备是一个 Windows PWM 控制器,只有一个引脚(pin 0)。注册
  `GUID_DEVINTERFACE_PWM_CONTROLLER`,处理 WDK `shared/pwm.h` 的十个
  `IOCTL_PWM_*`。
- 打开接口路径得到控制器,打开 `<路径>\0` 得到引脚。引脚只能打开一次,
  引脚 IOCTL 必须用引脚句柄。
- 周期:皮秒,取整到时钟周期数,2 到 2^32 - 1(24 MHz 时 83 ns 到 179 s)。
  超出范围返回 `STATUS_INVALID_PARAMETER`。
- 占空比:64 位分数,按当前周期取整。
- 引脚关闭和 D0Exit 时停止输出。

主机测试:`cd test && gcc -Wall -I.. test_pwm_logic.c ../pwm_logic.c && ./a.out`

待核对:
- WDK 编译(`build.cmd`),代码尚未经过编译器。
- 引脚文件名和共享规则,对照微软 PWM DDI 文档。
- `Windows.Devices.Pwm` 能否列出控制器;目前没有设置接口属性。
- CTRL 的极性位(duty / inactive)用示波器确认。
- 未比较 `_DSD` 的 UUID;INF 的安全描述符允许 Users 打开设备。
