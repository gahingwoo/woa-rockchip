@echo off
rem uninstall.cmd - remove the Rockchip Tools (the one in %ProgramFiles%\Rockchip Tools\setup does it)
rem
rem Copyright (c) 2026 Ga Hing Woo ^<gahing@gahingwoo.com^>
rem SPDX-License-Identifier: GPL-2.0-only
rem (0.8.1 and earlier: %ProgramFiles%\RK3576)
set "U=%ProgramFiles%\Rockchip Tools\setup\uninstall.cmd"
if not exist "%U%" set "U=%ProgramFiles%\RK3576\setup\uninstall.cmd"
if not exist "%U%" (
  echo The Rockchip Tools are not installed.
  exit /b 0
)
call "%U%" %*
