@echo off
rem ---------------------------------------------------------------------------
rem deploy-state.cmd - the state of an unattended install, kept on a FAT volume
rem so that a power cut or a reset in the middle is found at the next start.
rem
rem The caller sets WOA_STATE_DIR (a folder on the FAT volume WinPE started
rem from, for example E:\woa-deploy). The state is state.txt there:
rem   far=<n>      the furthest step that was ever begun (1..6)
rem   step=<n>     the step that was running when the file was written
rem   runs=<n>     starts of the install since "far" last moved forward
rem   done=<n>     the last step that finished in this run
rem   boots=<n>    starts of the installed Windows that did not reach the desktop
rem   reason=...   why it stopped, one line
rem   end=1        last line: a file without it was cut while being written
rem
rem A write never leaves a broken state: the new content goes to state.new,
rem then state.txt becomes state.bak and state.new becomes state.txt. FAT has
rem no atomic replace, so the reader takes the first complete file of
rem state.new, state.txt, state.bak.
rem
rem Steps: 1 partition, 2 apply, 3 drivers, 4 boot files, 5 check, 6 first start.
rem
rem   call deploy-state.cmd load
rem   call deploy-state.cmd start          a new run; exit 3 after WOA_STATE_MAX
rem                                        (3) runs with no step further than before
rem   call deploy-state.cmd begin <n>      step n starts
rem   call deploy-state.cmd done <n>       step n finished
rem   call deploy-state.cmd boot           the installed Windows is started once
rem                                        more; exit 3 after WOA_STATE_MAX
rem   call deploy-state.cmd reason <text>  remember why it stopped
rem   call deploy-state.cmd reset          forget everything (a new install)
rem
rem It sets ST_FAR ST_STEP ST_RUNS ST_DONE ST_BOOTS ST_REASON in the caller.
rem No setlocal here for that reason. WOA_STATE_CUT=<1..5> ends the process in
rem the middle of a write; only tests\deploy-state.ps1 sets it.
rem ---------------------------------------------------------------------------
if not defined WOA_STATE_DIR (
  echo deploy-state.cmd: WOA_STATE_DIR is not set.
  exit /b 2
)
if not defined WOA_STATE_MAX set WOA_STATE_MAX=3
if not exist "%WOA_STATE_DIR%\" mkdir "%WOA_STATE_DIR%" 2>nul
set "ST_F=%WOA_STATE_DIR%\state"
set "ST_ARG=%~2"
if /i "%~1"=="load"   goto :st_load
if /i "%~1"=="start"  goto :st_start
if /i "%~1"=="begin"  goto :st_begin
if /i "%~1"=="done"   goto :st_done
if /i "%~1"=="boot"   goto :st_boot
if /i "%~1"=="reason" goto :st_reason
if /i "%~1"=="reset"  goto :st_reset
echo deploy-state.cmd: unknown verb "%~1".
exit /b 2

:st_load
call :st_read
exit /b 0

:st_start
call :st_read
set /a ST_RUNS+=1
set ST_DONE=0
if %ST_RUNS% GTR %WOA_STATE_MAX% exit /b 3
call :st_write
exit /b %errorlevel%

:st_begin
call :st_read
set ST_STEP=%ST_ARG%
if %ST_ARG% GTR %ST_FAR% (
  set ST_FAR=%ST_ARG%
  set ST_RUNS=1
)
call :st_write
exit /b %errorlevel%

:st_done
call :st_read
set ST_DONE=%ST_ARG%
call :st_write
exit /b %errorlevel%

:st_boot
call :st_read
set /a ST_BOOTS+=1
if %ST_BOOTS% GTR %WOA_STATE_MAX% exit /b 3
call :st_write
exit /b %errorlevel%

:st_reason
call :st_read
set "ST_REASON=%ST_ARG%"
call :st_write
exit /b %errorlevel%

:st_reset
del /q "%ST_F%.new" "%ST_F%.txt" "%ST_F%.bak" 2>nul
call :st_read
exit /b 0

:st_read
rem A complete state.new is a write that was cut between its two renames:
rem finish it. An incomplete one was cut while being written: drop it.
if exist "%ST_F%.new" (
  find "end=1" "%ST_F%.new" >nul 2>&1 && (
    del /q "%ST_F%.bak" 2>nul
    if exist "%ST_F%.txt" ren "%ST_F%.txt" state.bak
    ren "%ST_F%.new" state.txt
  )
  if exist "%ST_F%.new" del /q "%ST_F%.new"
)
rem The first complete file wins: .new (newest, when the cut came between the
rem two renames), .txt, .bak. None: a fresh install.
set ST_SRC=
for %%e in (new txt bak) do if not defined ST_SRC if exist "%ST_F%.%%e" (
  find "end=1" "%ST_F%.%%e" >nul 2>&1 && set ST_SRC=%ST_F%.%%e
)
set ST_FAR=0
set ST_STEP=0
set ST_RUNS=0
set ST_DONE=0
set ST_BOOTS=0
set ST_REASON=
if not defined ST_SRC exit /b 0
for /f "usebackq tokens=1,* delims==" %%a in ("%ST_SRC%") do (
  if /i "%%a"=="far"    set /a ST_FAR=%%b
  if /i "%%a"=="step"   set /a ST_STEP=%%b
  if /i "%%a"=="runs"   set /a ST_RUNS=%%b
  if /i "%%a"=="done"   set /a ST_DONE=%%b
  if /i "%%a"=="boots"  set /a ST_BOOTS=%%b
  if /i "%%a"=="reason" set "ST_REASON=%%b"
)
exit /b 0

:st_write
del /q "%ST_F%.new" 2>nul
> "%ST_F%.new" (
  echo far=%ST_FAR%
  echo step=%ST_STEP%
  echo runs=%ST_RUNS%
)
if "%WOA_STATE_CUT%"=="1" exit 9
>> "%ST_F%.new" (
  echo done=%ST_DONE%
  echo boots=%ST_BOOTS%
  echo reason=%ST_REASON%
  echo end=1
)
if not exist "%ST_F%.new" exit /b 1
if "%WOA_STATE_CUT%"=="2" exit 9
del /q "%ST_F%.bak" 2>nul
if "%WOA_STATE_CUT%"=="3" exit 9
if exist "%ST_F%.txt" ren "%ST_F%.txt" state.bak
if "%WOA_STATE_CUT%"=="4" exit 9
ren "%ST_F%.new" state.txt || exit /b 1
if "%WOA_STATE_CUT%"=="5" exit 9
exit /b 0
