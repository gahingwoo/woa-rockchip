# NVMe 硬盘

[English](nvme.md) | 简体中文

| 板子 | 用途 |
|---|---|
| ROCK 4D | Windows 装在上面并从它启动 |
| ArmSoM CM5-IO | 作为数据盘 |
| TaishanPi 4M | 作为数据盘，需要 0.9.0 或更新的驱动包；Windows 也能从它启动 |
| 其他 RK3588 板子 | [可以把 Windows 装在上面](install-rk3588.zh-CN.md) |

## TaishanPi 4M

Windows 自带的 NVMe 驱动会让这块板在启动时卡死，所以顺序很重要：

1. 先不插硬盘，[安装驱动包](update.zh-CN.md)（0.9.0 或更新），重启。
2. 关机，断电，插上硬盘，开机。
3. 新硬盘要在“磁盘管理”里初始化一次。

Windows 24H2 在这块板上从 NVMe 启动过，可以用 [RK3588 板子的安装程序](install-rk3588.zh-CN.md)装上去。请保持休眠关闭，它没有和 NVMe 一起测试过：`powercfg /h off`。做 Windows 大版本更新前先拔掉硬盘，更新过程中可能没有我们的驱动。

Windows 更新会把自带的 NVMe 驱动（`stornvme`）装回来并打开。不用处理：硬盘仍然用我们的驱动。在 NVMe 系统盘的 Windows 24H2 上用 KB5127648 测过。

**Windows 转圈时卡死：** 拔掉硬盘，或在固件设置里把 *PCI Express 3.0 > Support State* 设为 Disabled，然后按上面的步骤做。

作为数据盘，在 Windows 26H2 上用一块硬盘（SSSTC CL1-3D128）测试过：4 GB 写入后读回一致，连续写十分钟没有错误，读取约 400 MB/s。
