# rkvdisplay：虚拟显示器

[English](README.md) | 简体中文

不接显示器也有一块屏幕，给远程桌面软件（RustDesk、Sunshine 这类显示真实桌面的软件）和不接显示器的板子用。一台虚拟显示器，800x600 到 2560x1440，60 Hz。需要 ARM64 版 Windows 10 2004 或更新版本。装好后默认关闭，`install.cmd` 不会装它。

这一版只负责让这块屏幕存在：驱动收下每一帧就丢掉，画面由远程桌面软件照常从 Windows 读取。Windows 自带的远程桌面不需要这个驱动。

## 安装

从 "Virtual display" 工作流下载 `rkvdisplay-signed-arm64`，在板子上解压。用管理员 PowerShell 进入该目录：

```powershell
Import-Certificate signer.cer -CertStoreLocation Cert:\LocalMachine\Root
Import-Certificate signer.cer -CertStoreLocation Cert:\LocalMachine\TrustedPublisher
.\rkvdisplay.exe install
```

更新时用新包再执行这三行，设置会保留。

## 使用

```powershell
.\rkvdisplay.exe on 1920x1080    # 打开，每次开机也打开
.\rkvdisplay.exe auto            # 只在没有真实显示器时打开
.\rkvdisplay.exe off             # 关闭
.\rkvdisplay.exe status          # 状态
.\rkvdisplay.exe modes           # 可用的分辨率
```

有时会接显示器的板子用 `auto`：接上真实显示器 1.5 秒后虚拟的撤掉，窗口由 Windows 移过去；最后一台真实显示器拔掉 3 秒后它再回来。板载屏也算真实显示器。

用 `on` 时，虚拟显示器和真实显示器并存，是扩展桌面。在桌面上执行 `on` 会让真实显示器保持主显示器；通过 SSH 做不到，请在桌面上执行一次 `rkvdisplay main real`，或在“设置 > 显示”里设，Windows 会记住。`main virtual` 则相反。

开机后，虚拟显示器最多等真实显示器 10 秒再出现，免得登录界面和任务栏跑到看不见的屏幕上。

## 卸载

```powershell
.\rkvdisplay.exe remove
Get-ChildItem Cert:\LocalMachine\Root, Cert:\LocalMachine\TrustedPublisher |
    Where-Object Subject -eq 'CN=woa-rockchip rkvdisplay test signing' | Remove-Item
```

## 出问题时

- **桌面跑到虚拟显示器上，看不见了。** 按 Win+P，用方向键和回车换一种布局；或通过 SSH 执行 `rkvdisplay off`。
- **`auto` 一直不打开。** `status` 会显示 Windows 认到几台真实显示器。没有 GPU 驱动时 Windows 总会认到一台（固件的屏幕），这时用 `on`。
- **虚拟显示器是黑的。** 第一次登录后，Windows 会在主显示器上弹出全屏页面，其他显示器显示黑色：完成或关掉那个页面。锁屏时也一样。
- **显示 “because the GPU failed”。** GPU 一分钟内出错五次，驱动就请 Windows 改用 CPU 画；再错五次就拔掉虚拟显示器。`rkvdisplay on` 重新开始。`rkvdisplay render cpu` 直接用 CPU 画。

工作原理见[英文 README](README.md#how-it-works)。CI 会在 Windows on ARM 的机器上安装、使用并卸载它，那台机器没有 GPU（Windows 11 26200，1920x1080 每秒 54 帧）。**还没有在板子上测试过**，也没有在 Windows 10 上测试过。
