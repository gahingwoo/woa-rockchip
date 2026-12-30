# 更新记录

[English](CHANGELOG.md) | 简体中文

对用户有影响的改动，新版本在前。0.9.4 之前的版本见[发布页](https://github.com/gahingwoo/woa-rockchip/releases)。

## 0.9.5

新增：

- RK3588 和 RK3588S 板子的安装程序：用 U 盘把 Windows 11 24H2 或更新的版本装到 eMMC、SD 卡或 NVMe 硬盘上，盘上的固件会保留。
  [一步一步来](docs/install-rk3588.zh-CN.md)。
- `install.cmd W:\ rk3588` 可以把驱动装进没有运行的 Windows。

改动：

- RK3588：Vulkan 1.4 默认打开。[能跑什么、怎么关掉](docs/3d.zh-CN.md#rk3588-上的-vulkan)。

## 0.9.4

新增：

- 其他 RK3588 和 RK3588S 板子：固件里没有 GPU 和视频解码时也能用上它们，不用刷固件：
  `install.cmd /online rk3588 /gputable`。[它能做什么、不能做什么](tools/rk3576-drivers/README.zh-CN.md#固件里没有-gpu)。
- 其他 RK3576 板子，固件用 edk2-rk3576 构建：板子名写 `rk3576` 就能安装这种芯片的驱动，在 Windows 里和 WinPE 里都可以。
  [装哪些驱动](tools/rk3576-drivers/README.zh-CN.md#其他-rk3576-板子)。

改动：

- `install.cmd /online` 会先看芯片。写成了别的芯片的板子名时，它会停下，不做任何改动。
- `install.cmd /online` 只显示做了什么、接下来做什么和怎么退回，细节写进日志。

修复：

- 更新有时停在最后一步（“mark-reinstall.ps1 did not run”）并被撤回，其实什么都没坏。
