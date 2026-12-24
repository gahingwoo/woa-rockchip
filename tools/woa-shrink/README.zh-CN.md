# 在 Windows 旁边给 Armbian 腾地方

`Shrink-ForArmbian.ps1` 把正在运行的 Windows 缩小，让空闲空间落在 eMMC 的末尾，
之后用 Maskrom Studio 把 Armbian 写进去。支持 Windows 10 19041+ 和 Windows 11。

1. 在这个文件夹里用管理员身份打开 PowerShell。
2. 先只看不改：`.\shrink-for-armbian.cmd -Check -SizeGB 16`
3. 缩小：`.\shrink-for-armbian.cmd -SizeGB 16`，输入 `YES`。
   最少 8 GB，建议 16。Windows 自己会留 4 GB。

磁盘开头的固件和其他分区在前后都会核对。哪一步失败，脚本会把改过的东西恢复，
并逐条说明。日志在 `C:\ProgramData\woa-shrink`。

| 提示 | 怎么办 |
| --- | --- |
| 11 空间不够 | 清理空间，或者少留一些 |
| 12 已加密 | `manage-bde -off C:`，等它完成 |
| 13 文件系统有错 | `chkdsk C: /f`，重启 |
| 14 等待重启 | 重启后再运行 |
| 16 有不能移动的文件 | 加 `-PreparePagefile`，重启，再运行（页面文件会自动恢复） |
| 20 C: 后面有恢复分区 | 加 `-MoveRecovery` 再运行（WinRE 搬进 `C:\Recovery`） |

新装系统：运行 `deploy-windows.cmd` 前设 `WOA_DEPLOY_ARMBIAN_GB=16`，一开始就留出空间。
