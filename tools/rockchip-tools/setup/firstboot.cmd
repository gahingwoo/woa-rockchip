@echo off
rem firstboot.cmd - finish an offline install (offline-install.cmd) on the
rem first start. Run once as SYSTEM, from %WINDIR%\Setup\Scripts\SetupComplete.cmd:
rem
rem   call "%ProgramFiles%\Rockchip Tools\setup\firstboot.cmd"
rem
rem It adds the Start menu shortcuts, the charsiu Path entry, the NPU's
rem UserAccess, the "Rockchip Tools\Rockchip Monitor" logon task
rem (which replaces the offline install's Run entry) and the
rem "Rockchip Tools\Performance counters" task, and registers the GPU and NPU counters. It returns 0 even when that
rem fails, so it never holds up Windows setup; the log is
rem %ProgramData%\Rockchip Tools\setup.log, and install.cmd repairs it later.
rem
rem Copyright (c) 2026 Ga Hing Woo ^<gahing@gahingwoo.com^>
rem SPDX-License-Identifier: GPL-2.0-only
setlocal
if not exist "%ProgramData%\Rockchip Tools" mkdir "%ProgramData%\Rockchip Tools"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0rk3576-setup.ps1" -Action FirstBoot >> "%ProgramData%\Rockchip Tools\firstboot.log" 2>&1
exit /b 0
