# 40 针排针 PWM(设计说明,泰山派 3M)

状态:尚未实现。GPIO、I2C、SPI、UART 见 [pin40.md](pin40.md);PWM 完全缺失。
本文汇总实现所需的信息。标注"待核实"的内容没有磁盘上的文件作为依据。

## 1. 带 PWM 功能的排针引脚

排针引脚到 SoC 引脚:[pin40.md](pin40.md) 的 TaishanPi 3M 一节。
PWM 功能和复用值:`linux-next-v8/arch/arm64/boot/dts/rockchip/rk3576-pinctrl.dtsi`
(`pwmNmM_chC` 组,第三个单元是复用值)。

| 排针引脚 | SoC 引脚 | PWM 功能(组名) | 复用值 | pin40.md 中的现有用途 |
|---|---|---|---|---|
| 12 | GPIO0_B5 | PWM1 ch1,M0(`pwm1m0_ch1`) | 12 | GPIO,Windows 引脚 2 |
| 35 | GPIO0_D2 | PWM1 ch5,M0(`pwm1m0_ch5`) | 12 | GPIO,Windows 引脚 12 |
| 29 | GPIO2_C0 | PWM1 ch0,M2(`pwm1m2_ch0`) | 13 | GPIO,Windows 引脚 8 |
| 13 | GPIO2_C6 | PWM1 ch5,M2(`pwm1m2_ch5`) | 13 | GPIO,Windows 引脚 3 |
| 32 | GPIO2_C7 | PWM0 ch1,M2(`pwm0m2_ch1`) | 13 | GPIO,Windows 引脚 10 |
| 22 | GPIO2_D6 | PWM2 ch6,M2(`pwm2m2_ch6`) | 13 | GPIO,Windows 引脚 7 |
| 36 | GPIO2_D7 | PWM2 ch7,M2(`pwm2m2_ch7`) | 13 | GPIO,Windows 引脚 13 |
| 33 | GPIO4_A7 | PWM2 ch6,M0(`pwm2m0_ch6`) | 13 | GPIO,Windows 引脚 11 |
| 8 | GPIO2_D0 | PWM2 ch0,M2(`pwm2m2_ch0`) | 13 | UART4 TX |
| 10 | GPIO2_D1 | PWM2 ch1,M2(`pwm2m2_ch1`) | 13 | UART4 RX |
| 26 | GPIO2_C1 | PWM1 ch1,M2(`pwm1m2_ch1`) | 13 | SPI1 CS1 |
| 19 | GPIO2_C2 | PWM1 ch2,M2(`pwm1m2_ch2`) | 13 | SPI1 MOSI |
| 21 | GPIO2_C3 | PWM0 ch0,M2(`pwm0m2_ch0`) | 13 | SPI1 MISO |
| 24 | GPIO2_C4 | PWM1 ch3,M2(`pwm1m2_ch3`) | 13 | SPI1 CS0 |
| 23 | GPIO2_C5 | PWM1 ch4,M2(`pwm1m2_ch4`) | 13 | SPI1 SCLK |

该文件中其余排针引脚没有 PWM 组:GPIO4_A4、GPIO4_A6、GPIO0_C6、GPIO0_C7、
GPIO3_A0 到 A3、GPIO2_A6、GPIO2_A7、GPIO2_B0、GPIO2_B6、GPIO2_B7。

板上已占用的部分:

- 背光是 PWM2 ch2(0x2ADE2000),风扇是 PWM2 ch3(0x2ADE3000,引脚
  `pwm2m3_ch3`,GPIO3_D0):见 edk2-rk3576 `origin/main` 的
  `Platform/LCKFB/TaishanPi3M/AcpiTables/Dsdt.asl` 第 277 行和
  `AcpiTables/Fan.asl` 第 71 行。这两个引脚都不在排针上,所以没有排针引脚因此被排除。
- 同一通道号出现在两个引脚上时是同一路输出。引脚 22 和 33 都是 PWM2 ch6;
  引脚 12 和 26 都是 PWM1 ch1;引脚 35 和 13 都是 PWM1 ch5。每个通道只提供一个引脚。
- 首选是目前作为普通 GPIO 的八个引脚(表的上半部分)。UART4 和 SPI1 的引脚应留给各自的总线。
- 主线的 3M 设备树(linux-next-v8 中的 `rk3576-lckfb-tspi-3m.dts`)完全没有
  `pwm`,既不能证实也不能否定以上内容。

## 2. RK3576 PWM 控制器

- 主线(linux-next-v8)没有驱动:`linux/drivers/pwm/` 下只有 `pwm-rockchip.c`,
  `drivers/` 和 `Documentation/` 中没有 `rk3576-pwm`,`rk3576.dtsi` 中没有 `pwm@` 节点。
- 有驱动的来源,见 edk2-rk3576 `origin/main` 的
  `Silicon/Rockchip/RK3576/Library/Rk3576PwmLib/Rk3576PwmLib.c` 中的引用:
  厂商内核的 `linux/drivers/pwm/pwm-rockchip.c`(`pwm_data_v4_rk3576`),以及 Armbian
  携带的 PWMv4 补丁
  (`patch/kernel/archive/rockchip64-7.3/rk3576-pwm-v5-with-fix-for-v7.2.patch`)。
  Rk3576PwmLib 本身是可用的 PWM2 代码,驱动着 3M 的风扇和背光,应以它为起点。
- PWM2:八个通道,每个通道独占一个 4 KiB 块,地址 0x2ADE0000 + n * 0x1000。
- 每个通道的寄存器(Rk3576PwmLib.c):

  | 偏移 | 名称 | 内容 |
  |---|---|---|
  | 0x000 | VERSION | [31:24] 主版本,PWMv4 为 0x04 |
  | 0x004 | ENABLE | bit 0 PWM_CLK_EN,bit 1 PWM_EN,bit 2 CTRL_UPDATE_EN(写 1 提交 CTRL/PERIOD/DUTY/OFFSET) |
  | 0x008 | CLK_CTRL | [15] 全局时钟选择,[14:13] 时钟源(0 = CRU 时钟),其下为预分频和分频 |
  | 0x00C | CTRL | 模式(1 = 连续),bit 2 占空极性,bit 3 空闲极性,bit 5 非对齐 |
  | 0x010 | PERIOD | 以 PWM 时钟周期计,普通 32 位 |
  | 0x014 | DUTY | 以 PWM 时钟周期计,普通 32 位 |
  | 0x018 | OFFSET | 普通 32 位 |

  ENABLE、CLK_CTRL、CTRL 的高 16 位是写掩码(ENABLE 的掩码在 [18:16],见
  Fan.asl)。PERIOD、DUTY、OFFSET 没有掩码。先写 PERIOD 和 DUTY 再使能;
  库中记录了相反的顺序在 3M 上失败。
- PWM2 时钟(CRU 在 0x27200000):PCLK_PWM2 门控 CLKGATE_CON(20) bit 4;
  CLK_PWM2 选择 CLKSEL_CON(74) bits 7:6 (cpll/10、cpll/20、xin24m),门控
  CLKGATE_CON(20) bit 5。固件选择 xin24m,计数器以 24 MHz 运行。
- 待核实:PWM0(2 通道)和 PWM1(6 通道)的基地址、通道块布局、时钟和复位。
  磁盘上的主线代码没有这些信息,需从厂商的 `rk3576.dtsi` 和 `clk-rk3576.c` 取得。
  Rk3576PwmLib 也没有记录 PWM2 的复位。

## 3. Windows 一侧

只对照 `~/Desktop/wdk-headers-26100/wdk-headers-10.0.26100.0` 检查。

- 没有 `pwmcx.h`,也没有 PWM 类扩展头文件。存在的是 `shared/pwm.h` 和
  `km/pwmutil.h`(本文未阅读后者)。
- 因此 KMDF 驱动要自己实现 `shared/pwm.h` 中的接口。
- 设备接口:`GUID_DEVINTERFACE_PWM_CONTROLLER`,
  `{60824B4C-EED1-4C9C-B49C-1B961461A819}`。
- 头文件中的 IOCTL:
  - `IOCTL_PWM_CONTROLLER_GET_INFO`(`PWM_CONTROLLER_INFO`)
  - `IOCTL_PWM_CONTROLLER_GET_ACTUAL_PERIOD`
  - `IOCTL_PWM_CONTROLLER_SET_DESIRED_PERIOD`
  - `IOCTL_PWM_PIN_GET_ACTIVE_DUTY_CYCLE_PERCENTAGE`
  - `IOCTL_PWM_PIN_SET_ACTIVE_DUTY_CYCLE_PERCENTAGE`
  - `IOCTL_PWM_PIN_GET_POLARITY`
  - `IOCTL_PWM_PIN_SET_POLARITY`
  - `IOCTL_PWM_PIN_START`
  - `IOCTL_PWM_PIN_STOP`
  - `IOCTL_PWM_PIN_IS_STARTED`
- 待对照微软 PWM DDI 文档核实:引脚如何打开(控制器接口下的文件名)、共享规则、
  周期和占空比的单位,以及 `Windows.Devices.Pwm` 能否不经 rhproxy 通过该接口找到控制器。
- 头文件的模型是每个控制器一个周期、每个引脚一个占空比。RK3576 的每个通道有自己的
  PERIOD 寄存器,所以最直接的映射是每个通道一个 Windows 控制器,只含一个引脚。

## 4. 计划

1. 固件:新增设置项 "40-pin PWM (experimental)",默认关闭,与现有两项并列;
   不并入 GPIO/I2C/SPI 选项。
2. 打开时:按上表设置引脚复用,以 24 MHz 打开通道时钟,安装一个 SSDT,
   每个提供的通道一个设备。
3. ACPI 设备:新的 `_HID`(下一个空闲的 `RKCP` 编号,待定),`_CRS` 给出通道的
   4 KiB MMIO 块,`_DSD` 给出时钟频率和友好名称,例如 `PWM2_CH7`。
4. 作为 PWM 提供的引脚要从 rhproxy 的 GPIO 列表中移除,做法与 UART 引脚相同。
   把可作 PWM 的引脚放在 GPIO 列表末尾,其余引脚的 Windows 编号不变。
5. 先只做 PWM2 通道(引脚 22 或 33,以及 36):Rk3576PwmLib 已覆盖 PWM2。
   PWM0 和 PWM1 在基地址确认后再加。
6. 驱动:`rk3xpwm` (drivers/pwm),KMDF,每个通道一个设备,实现 `shared/pwm.h`
   的 IOCTL 和 `GUID_DEVINTERFACE_PWM_CONTROLLER`。
7. 驱动不碰 PWM2 ch2 和 ch3(背光、风扇);固件不描述它们即可。
8. 用户访问:如果第 3 节的核实成立,用 `Windows.Devices.Pwm`;另附一个小命令行工具
   `pwmtest`(列出、设周期、设占空比、启动、停止),直接使用 IOCTL。
9. 上板测试:引脚 36 接示波器或 LED,1 kHz,占空比 25、50、75;风扇和背光不变;
   选项关闭时 GPIO 列表与现在相同。
