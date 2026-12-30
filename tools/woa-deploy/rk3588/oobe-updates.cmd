@echo off
rem ---------------------------------------------------------------------------
rem oobe-updates.cmd - Windows does not look for updates in its first setup.
rem
rem   oobe-updates.cmd <SOFTWARE hive, e.g. HKLM\WOAOFF> <Windows folder>
rem
rem That look takes minutes on the RK3588 and can end in a restart in the middle
rem of the setup. Only the setup is meant: Windows Update does its work on the
rem desktop. The values, read from Microsoft's own ARM64 images:
rem   TestZDPScanTimeoutSeconds  "Checking for updates" after the network page
rem                              gives up after so many seconds, 240 without it.
rem                              1 is the smallest that counts
rem   SkipZDP                    the same for the older plug-in of setup
rem   AllowOOBEUpdates           Microsoft's policy "Allow Updates in OOBE",
rem                              24H2 and later: the quality update at the end.
rem                              Older Windows would need a pause instead; this
rem                              installer does not take them
rem
rem A value the image has already stays. Each one written is noted below
rem Rockchip\Installer\OobeUpdates, and oobe-back.ps1 takes exactly those out
rem again at the first sign-in. SetupComplete.cmd, which Windows runs once at the
rem end of its setup, makes the task for that. Without that task the values do no
rem harm: nothing after the setup reads them.
rem
rem Copyright (c) 2026 Ga Hing Woo ^<gahing@gahingwoo.com^>
rem SPDX-License-Identifier: GPL-2.0-only
rem ---------------------------------------------------------------------------
setlocal enableextensions
set H=%~1
set W=%~2
set BAD=
if "%W%"=="" (
  echo Usage: oobe-updates.cmd ^<SOFTWARE hive^> ^<Windows folder^>
  exit /b 2
)
call :put "Microsoft\Windows\CurrentVersion\OOBE\TestHooks" TestZDPScanTimeoutSeconds 1
call :put "Microsoft\Windows\CurrentVersion\Setup\OOBE" SkipZDP 1
call :put "Policies\Microsoft\Windows\OOBE" AllowOOBEUpdates 0
set S=%W%\Setup\Scripts
mkdir "%S%" 2>nul
copy /y "%~dp0oobe-back.ps1" "%S%\" >nul || set BAD=1
rem An image with a SetupComplete.cmd of its own keeps it; ours comes after it.
if exist "%S%\SetupComplete.cmd" find /i "oobe-back" "%S%\SetupComplete.cmd" >nul && goto :done
>>"%S%\SetupComplete.cmd" (
  echo.
  echo rem oobe-back: takes back what the installer set for the first setup.
  echo schtasks /create /tn rockchip-oobe-back /ru SYSTEM /sc onlogon /f /tr "powershell -NoProfile -ExecutionPolicy Bypass -File %%SystemRoot%%\Setup\Scripts\oobe-back.ps1"
) || set BAD=1
:done
if defined BAD exit /b 1
exit /b 0

:put
reg query "%H%\%~1" /v %2 >nul 2>&1 && exit /b 0
reg add "%H%\Rockchip\Installer\OobeUpdates" /v "%~1|%2" /t REG_DWORD /d %3 /f >nul || set BAD=1
reg add "%H%\%~1" /v %2 /t REG_DWORD /d %3 /f >nul || set BAD=1
exit /b 0
