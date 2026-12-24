# Rockchip Tools

English | [简体中文](README.zh-CN.md)

The user-facing programs for RK3576 and RK3588 boards under Windows on Arm
in one bundle that installs into `%ProgramFiles%\Rockchip Tools`:

| file | what it is | from |
|---|---|---|
| `rk-monitor.exe` | the tray monitor and desktop widget: CPU, GPU and NPU use, temperatures ([tools/rk-monitor](../rk-monitor/README.md)) | woa-rockchip |
| `npu\rknputest.exe` | the NPU driver's test tool (`rknputest info`, `rknputest m6`) | woa-rockchip-npu |
| `npu\charsiu_run.exe` | runs a language model (gguf) on the NPU | woa-rockchip-npu (charsiu, built for Windows) |
| `npu\bin\charsiu.cmd`, `npu\charsiu.ps1` | the `charsiu` command (on the machine Path): `charsiu`, `charsiu run`, `charsiu pull`, `charsiu serve`, `charsiu doctor` | woa-rockchip-npu (`win/`) |
| `npu\charsiu_serve.exe`, `npu\charsiu_check.exe`, `npu\zoo.txt`, `npu\config.ini` | what `charsiu serve` and `charsiu pull` use; Charsiu Desktop runs `charsiu serve` | woa-rockchip-npu |
| `npu\rknpu-perfcounters.ps1` | registers the NPU counters by hand (the installer does it on its own) | woa-rockchip-npu |
| `setup\` | the installer's scripts, kept for the first boot, the counter task and uninstalling | woa-rockchip |
| `setup\rk3576-browser-gpu.ps1` | takes out the browser switch an earlier bundle added ([BROWSER-GPU.md](BROWSER-GPU.md)) | woa-rockchip |
| `VERSION.txt` | the bundle version and the commits it was built from | CI |

CI builds it on every push of woa-rockchip as the artifact `rockchip-tools-arm64`:
rk-monitor from this repository, rknputest and charsiu (as its
`win/mkpkg.sh` packages it, without the installer) from woa-rockchip-npu at
the commit `NPU_REF` in `.github/workflows/ci.yml` names.

## Install on a running Windows

Unpack the artifact anywhere and run `install.cmd` (it asks for
administrator rights). It:

- copies `files\` to `%ProgramFiles%\Rockchip Tools` (again: an upgrade in place;
  a running rk-monitor is stopped first and started again for you);
- starts rk-monitor at every logon, for all users, with the desktop widget
  on (each user can turn it off in the tray menu), through the task
  `\Rockchip Tools\Rockchip Monitor` (any user's logon, run as that user, not
  elevated, no delay). It shows "..." for about 5 s until the first sample;
- adds `Start menu\Programs\Rockchip Tools`: Rockchip Monitor, Rockchip Tools
  folder, Charsiu chat, Uninstall Rockchip Tools (an older bundle's
  folders `RK3576` and `Rockchip` are removed); and the entry in Settings, Apps;
- puts `%ProgramFiles%\Rockchip Tools\npu\bin` on the machine Path, so `charsiu`
  works in every new console, cmd or PowerShell, elevated or not. It sets
  the NPU variables itself (`charsiu --show` prints them); models and the
  config are per user, in `%LOCALAPPDATA%\charsiu`
  ([charsiu on Windows](https://github.com/gahingwoo/woa-rockchip-npu/blob/main/docs/use.md));
- lets ordinary users open the NPU: `Device Parameters\UserAccess` = 1 on
  `ACPI\RKCP3576` and `ACPI\RKCP3588`, only where no value is set (a `0` someone chose stays).
  rknpu.sys reads it when the device starts, so **it works from the next
  restart**; until then only an administrator console or app gets the NPU,
  and charsiu says so and answers on the CPU. With the NPU off in the
  firmware there is no device yet: the counter task sets it at the first
  start after the NPU is turned on. On a machine with several users read
  "Who may use the NPU" in the page above first;
- registers the GPU (`RK3576 GPU`, maliwddm) and NPU (`RK3576 NPU`, rknpu)
  performance counters with lodctr, from the manifests in the driver store,
  and adds the task `\Rockchip Tools\Performance counters` (SYSTEM, 30 s after every
  start) that registers them again when a driver update has moved them. A
  driver that is not installed is skipped and picked up at a later start.
  The task first looks with a few registry reads
  (`setup\rk3576-counters.cmd`) and starts PowerShell only when something
  changed; `rk3576-counters.cmd /check` says whether it would.
- takes `--disable-direct-composition` back out of Edge, Chrome and
  WebView2 where an earlier bundle put it, with its task
  `\RK3576\Browser GPU` (`setup\rk3576-browser-gpu.ps1 -Action Install`).
  The fixed maliwddm needs no browser switch ([BROWSER-GPU.md](BROWSER-GPU.md)).

`install.cmd /quiet /nostart` installs without the pause and without
starting rk-monitor now. Log: `%ProgramData%\Rockchip Tools\setup.log`.

`install.cmd` changes nothing and exits 4 when the program
[Rockchip Tools](https://github.com/gahingwoo/rockchip-tools) is installed: it
lies in the same folder and brings the monitor and the NPU tools itself.

## Update from 0.8.1 or earlier

Up to 0.8.1 all of this was called RK3576. `install.cmd` moves it: files,
shortcuts, tasks, Run entries, Path entry, logs, and Maskrom Studio's desktop
folder ("RK3576 Tools") and time sync task. Each user's rk-monitor settings
stay. `%ProgramFiles%\RK3576` is then a junction to the new folder, so scripts
with the old path go on working. If a program holds the old folder open, the
task `\RK3576\Move to Rockchip Tools` finishes the move at the next start and
deletes itself. The registry keys keep `RK3576` in their names.

## Uninstall

Settings, Apps, Rockchip Tools; or the Start menu's Uninstall Rockchip Tools; or
`uninstall.cmd` (next to `install.cmd`, or in `%ProgramFiles%\Rockchip Tools\setup`).
It removes everything the install added: the folder, the junction, the shortcuts, the
logon task (and the Run entry of an offline install), the Path entry, the
NPU's `UserAccess` if the install set it, `HKLM\SOFTWARE\RK3576`,
the Apps entry, the counter task and the task folder, the
counter registrations it made, the browser switch of an earlier bundle (taken out of every
shortcut and command, policies given back), `%ProgramData%\Rockchip Tools`, and every user's
rk-monitor settings (`HKCU\Software\RK3576` and a per-user Run entry,
through the profiles' `NTUSER.DAT` for users who are not signed in). The
drivers are not touched.

## Offline install (for an image installer)

For a Windows that is not running: an image applied to a disk from WinPE,
or a mounted `install.wim`. Maskrom Studio uses this when it installs
Windows. `offline-install.cmd` needs only cmd and reg.exe (WinPE has no
PowerShell):

```
offline-install.cmd W:\ /hook
```

`W:\` is the root of the new Windows. The interface, should an installer
want to do the same itself:

**1. Files.** Copy the bundle's `files\` folder, unchanged, to
`<root>\Program Files\Rockchip Tools\`. `offline-install.cmd` also writes
`<root>\Program Files\RK3576\setup\firstboot.cmd`, which goes on to the one of
step 3, for installers that call the path of 0.8.1.

**2. Registry**, in the offline `SOFTWARE` hive
(`<root>\Windows\System32\config\SOFTWARE`, e.g. `reg load HKLM\X ...`):

| key (under the hive root) | value | type | data |
|---|---|---|---|
| `Microsoft\Windows\CurrentVersion\Run` | `Rockchip Monitor` | REG_EXPAND_SZ | `"%ProgramFiles%\Rockchip Tools\rk-monitor.exe" --autostart` |
| `RK3576\Monitor` | `Widget` | REG_DWORD | `1` |
| `RK3576` | `InstallDir` | REG_EXPAND_SZ | `%ProgramFiles%\Rockchip Tools` |
| `RK3576` | `Version` | REG_SZ | first line of `VERSION.txt` |
| `RK3576` | `FirstBootPending` | REG_DWORD | `1` (the first-boot step deletes it) |
| `Microsoft\Windows\CurrentVersion\Uninstall\RK3576Tools` | `DisplayName` `Rockchip Tools`, `DisplayVersion`, `Publisher` `woa-rockchip`, `InstallLocation`, `DisplayIcon`, `UninstallString` `"%ProgramFiles%\Rockchip Tools\setup\uninstall.cmd"`, `NoModify` 1, `NoRepair` 1 | | |

The `%ProgramFiles%` in the data is literal (REG_EXPAND_SZ), so the value
is right whatever drive letter the image has at install time. The Run entry
only covers the time until the first-boot step has run: that step creates
the logon task `\Rockchip Tools\Rockchip Monitor`, sets `RK3576\Monitor`
`AutostartTask` = 1 and deletes the Run entry.

**3. First boot.** Once, as SYSTEM, after Windows setup, run

```
call "%ProgramFiles%\Rockchip Tools\setup\firstboot.cmd"
```

The natural place is `<root>\Windows\Setup\Scripts\SetupComplete.cmd`.
`/hook` appends that line to it (or creates it). An installer that writes
its own `SetupComplete.cmd` after calling `offline-install.cmd` (Maskrom
Studio copies its own over it) should leave out `/hook` and put the line in
its file. The step adds the shortcuts, the Path entry, the NPU's `UserAccess`, the
logon task and the counter task and registers the counters; it always exits 0, logs to `%ProgramData%\Rockchip Tools`, and
`install.cmd` on the running system repairs anything it could not do.

`offline-install.cmd` exits 0 on success, 1 for usage, 2 when `<root>` is
not a Windows or the bundle is incomplete, 3 when copying or the registry
failed (the hive is unloaded again).

## Verify

| Check | Expected |
|---|---|
| after `install.cmd` | tray icon and widget (top right of the main screen); four entries under Start menu > Rockchip Tools |
| new console, `charsiu doctor` | the NPU device, its driver, `npu access` ok after a restart |
| `Get-ScheduledTask -TaskPath "\Rockchip Tools\"` | the tasks listed above |
| `Get-Counter -ListSet "RK3576 NPU","RK3576 GPU"` | both sets; `%ProgramData%\Rockchip Tools\counters.log` says what was registered |
| reboot and sign in | rk-monitor within a few seconds; no "Rockchip Monitor" in `HKLM\...\CurrentVersion\Run` |
| after a driver update | `counters.log` shows the new driver store folder; rk-monitor's NPU and GPU rows keep their numbers |
| after `uninstall.cmd` | folder, Start menu folder, tasks and counter sets gone; `reg query HKLM\SOFTWARE\RK3576` finds nothing |
