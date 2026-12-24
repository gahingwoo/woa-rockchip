# 第一次启动前的检查

[English](deploy-check.md)

`deploy-windows.cmd` 的最后一步是 `precheck.cmd`。它不启动新装的 Windows，
只读它的文件，每发现一个问题打印一行：

    block   START-TYPE   sdstor   sdstor has Start=3 but must be 0 ...
    warn    ACPI-ID-TWICE   RKCP0D40   2 injected driver packages match ...

`block`：先不要重启，按这一行说的处理，再检查一次。`warn` 不拦任何事。
同样的内容（中英文）保存在 `W:\Windows\Logs\woa-precheck.txt`。

在 WinPE 命令行里手动运行：

    E:\woa-deploy\precheck.cmd W: S: RK3576

退出码 0：可以重启；2：被拦下；1：检查本身没能运行。

## 检查什么

| 发现 | 不处理会怎样 |
|---|---|
| `BCD-TESTSIGNING`、`BCD-NO-LOADER`、`BCD-UNREADABLE` | 0xc0000428，或没有 Windows 启动项 |
| `START-TYPE`、`SERVICE-MISSING`、`NOT-STAGED` | INACCESSIBLE_BOOT_DEVICE（0x7B） |
| `IMAGE-MISSING`、`WRONG-ARCH`、`NOT-ARM64-WINDOWS` | 引导程序停住 |
| `IMPORT-MISSING`、`IMPORT-MODULE` | 为更新的 Windows 构建的驱动加载不了 |
| `BUILD-TOO-OLD`、`BUILD-TOO-NEW` | 驱动集和 Windows 版本不配 |
| `BOOTSTART-FILE-MISSING`、`ELAM-THIRD-PARTY` | 别家的启动驱动 |
| `ACPI-ID-TWICE` | 一个设备有两个驱动包 |
| `BOOT-SET-NOT-STAGED` | `boot-set.tsv` 里的包没有装进这份 Windows |
| `STORNVME-ON-RK3588` | RK3588 上装着 NVMe 盘时 Windows 可能卡死 |
| `PENDING-ACTIONS`、`VOLUME-DIRTY` | 第一次启动很久或反复 |

哪些服务必须开机加载、必须关闭、适用哪些版本，写在
`tools/woa-deploy/precheck-services.tsv` 里，一行一个。

## 第一次启动还是蓝屏时

头几次启动时，蓝屏会停在屏幕上，显示停止代码和四个参数；小内存转储写到
`C:\Windows\Minidump`；Windows 不会进入自动修复。管理员第一次登录后恢复
正常设置（`C:\Windows\Setup\Scripts\woa-firststart-done.cmd`）。

## 测试

    tools/checks/run.sh precheck

它编译 `tools/woa-deploy/precheck/woa-precheck.c`，并在测试自己生成的
Windows 目录（注册表、驱动、BCD）上运行。要加规则，先在
`test_precheck.py` 里加一个用例。
