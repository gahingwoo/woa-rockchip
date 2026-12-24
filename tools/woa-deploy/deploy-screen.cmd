@echo off
rem ---------------------------------------------------------------------------
rem deploy-screen.cmd - what the user reads during an unattended install, in
rem English and Chinese. It clears the screen first, so nothing stale stays
rem above it, and a monitor plugged in late shows this page.
rem
rem   call deploy-screen.cmd step <n> "<how long, English>"
rem   call deploy-screen.cmd stop <step> "<reason, English>" <log file>
rem   call deploy-screen.cmd kept
rem
rem Chinese is shown only when this WinPE can draw it: a CJK font in
rem X:\Windows\Fonts (a WinPE made from an English ISO has none, and the text
rem would be question marks). The Chinese texts are the UTF-8 files
rem screen-zh\*.txt next to this file, typed under code page 65001.
rem Step names: 1 partition, 2 apply, 3 drivers, 4 boot files, 5 check,
rem 6 first start.
rem ---------------------------------------------------------------------------
setlocal
set HERE=%~dp0
set ZH=
for %%f in (simsun.ttc msyh.ttc msyhl.ttc simhei.ttf) do if exist "%SystemRoot%\Fonts\%%f" set ZH=1
if not exist "%HERE%screen-zh\step.txt" set ZH=
if defined WOA_SCREEN_NOCLS (echo.) else cls
if /i "%~1"=="step" goto :step
if /i "%~1"=="stop" goto :stop
if /i "%~1"=="kept" goto :kept
exit /b 2

:step
set NAME=working
if "%~2"=="1" set NAME=preparing the disk
if "%~2"=="2" set NAME=copying Windows
if "%~2"=="3" set NAME=adding the drivers
if "%~2"=="4" set NAME=writing the boot files
if "%~2"=="5" set NAME=checking the installed Windows
if "%~2"=="6" set NAME=starting Windows for the first time
echo ======================================================================
echo  Installing Windows. DO NOT SWITCH OFF, do not press reset.
echo  Step %~2 of 6: %NAME%. %~3
echo  If the power is lost anyway, switch on again: the install goes on
echo  by itself.
call :zh step
if defined ZH echo  %~2 / 6
echo ======================================================================
echo.
exit /b 0

:stop
echo ======================================================================
echo  The install stopped: step %~2 failed 3 times in a row. It will not
echo  try again by itself, so that the eMMC is not worn out.
echo  Reason: %~3
echo  Log: %~4
echo.
echo  What to do:
echo   1. Check the power supply and cable, then type RETRY and press Enter.
echo   2. Or write the board again from Maskrom Studio on a computer.
echo   3. Send the log file to the project if it happens again.
call :zh stop
if defined ZH echo  %~2 / 6   %~4
echo ======================================================================
exit /b 0

:kept
echo ======================================================================
echo  A Windows that already reached the desktop is on this disk.
echo  It is NOT erased. Nothing was changed.
call :zh kept
echo ======================================================================
exit /b 0

:zh
if not defined ZH exit /b 0
set CP=
for /f "tokens=2 delims=:" %%c in ('chcp') do for %%d in (%%c) do set CP=%%d
chcp 65001 >nul 2>&1 || exit /b 0
echo.
type "%HERE%screen-zh\%~1.txt"
if defined CP chcp %CP% >nul 2>&1
exit /b 0
