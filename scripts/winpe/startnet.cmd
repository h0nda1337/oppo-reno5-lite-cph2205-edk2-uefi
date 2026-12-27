@echo off
rem SPDX-License-Identifier: BSD-2-Clause
rem This script runs only inside the test WinPE image on its RAM drive.
setlocal EnableExtensions DisableDelayedExpansion
if /i not "%SystemRoot%"=="X:\Windows" exit /b 90
if not exist "%SystemRoot%\System32\wpeutil.exe" exit /b 91
set "OPPO_KEY="
set "ERRORLEVEL="
title OPPO PE43 1 BEFORE VER
call :version
title OPPO PE43 2 CALLING WPEINIT - %OPPO_VER%
"%SystemRoot%\System32\wpeinit.exe" >"%SystemRoot%\Temp\oppo-init.txt" 2>&1
set "OPPO_INIT=%ERRORLEVEL%"
:panel
title OPPO PE43 3 WPEINIT=%OPPO_INIT% - %OPPO_VER%
"%SystemRoot%\System32\OppoPe43.exe"
set "OPPO_RC=%ERRORLEVEL%"
if "%OPPO_RC%"=="43" goto reboot
if "%OPPO_RC%"=="44" goto keyboard
if "%OPPO_RC%"=="45" exit /b 0
title OPPO PE43 APP=%OPPO_RC% WPEINIT=%OPPO_INIT% - %OPPO_VER%
exit /b 1
:keyboard
set "OPPO_KEY=V"
title OPPO PE43 4 KEY V - VER
call :version
goto panel
:version
set "OPPO_VER="
ver >"%SystemRoot%\Temp\oppo-ver.txt"
if errorlevel 1 goto missing
for /f "usebackq delims=" %%V in ("%SystemRoot%\Temp\oppo-ver.txt") do if not defined OPPO_VER set "OPPO_VER=%%V"
if defined OPPO_VER exit /b 0
:missing
set "OPPO_VER=VER FAILED"
exit /b 1
:reboot
title OPPO PE43 5 WPEUTIL REBOOT
"%SystemRoot%\System32\wpeutil.exe" reboot
exit /b %ERRORLEVEL%
