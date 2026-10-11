@echo off
REM Registers the credential provider and stages both binaries. Run elevated.
REM
REM What it touches, so the rollback in uninstall.cmd stays complete and
REM enumerable: C:\Program Files\LogonVideo, two CLSID keys, one credential
REM provider key, and the two switches that can keep the scene away.
REM
REM The binaries are looked for beside this script first (a flat deployment),
REM then in the package layout ..\bin\x64, which is how the zip is arranged.
setlocal
set "HERE=%~dp0"
set "TARGET=C:\Program Files\LogonVideo"
set "CLSID={D4E7A1B2-3C5F-4A8E-9B6D-71C2F0E5A934}"
set "ROOT=HKLM\SOFTWARE\LogonVideo"

echo === install %DATE% %TIME% ===

set "SRC="
if exist "%HERE%LogonVideoProvider.dll" set "SRC=%HERE%"
if not defined SRC if exist "%HERE%..\bin\x64\LogonVideoProvider.dll" set "SRC=%HERE%..\bin\x64\"
if not defined SRC (
  echo [FAIL] LogonVideoProvider.dll not found beside this script or in ..\bin\x64
  exit /b 1
)
if not exist "%SRC%overlay.exe" (
  echo [FAIL] overlay.exe not found in %SRC%
  exit /b 1
)
echo [info] source: %SRC%

if not exist "%TARGET%" mkdir "%TARGET%"
copy /y "%SRC%LogonVideoProvider.dll" "%TARGET%\LogonVideoProvider.dll" >nul
if errorlevel 1 ( echo [FAIL] copy provider & exit /b 1 )
copy /y "%SRC%overlay.exe" "%TARGET%\overlay.exe" >nul
if errorlevel 1 ( echo [FAIL] copy overlay & exit /b 1 )
echo [1/5] binaries staged in %TARGET%

if not exist "%ProgramData%\LogonVideo" mkdir "%ProgramData%\LogonVideo"
if not exist "%ProgramData%\LogonVideo\logs" mkdir "%ProgramData%\LogonVideo\logs"
echo [2/5] %ProgramData%\LogonVideo ready

reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%" /ve /d "LogonVideoProvider" /f >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\InprocServer32" /ve /d "%TARGET%\LogonVideoProvider.dll" /f >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\InprocServer32" /v ThreadingModel /d "Apartment" /f >nul
if errorlevel 1 ( echo [FAIL] CLSID registration & exit /b 1 )
echo [3/5] CLSID registered

reg add "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\%CLSID%" /ve /d "LogonVideo" /f >nul
if errorlevel 1 ( echo [FAIL] provider registration & exit /b 1 )
echo [4/5] credential provider registered

REM Installing means arming. A scene left parked or switched off by an earlier
REM round of testing is exactly the failure this clears.
reg delete "%ROOT%" /v Disabled /f >nul 2>&1
reg delete "%ROOT%" /v HoldUntil /f >nul 2>&1
echo [5/5] armed: Disabled and HoldUntil cleared

echo --- media check ---
if exist "%ProgramData%\LogonVideo\video.mp4" (
  echo default video: %ProgramData%\LogonVideo\video.mp4
) else (
  echo [warn] no %ProgramData%\LogonVideo\video.mp4
)
reg query "%ROOT%" /v VideoPaths >nul 2>&1 && echo VideoPaths: configured
reg query "%ROOT%" /v VideoPath >nul 2>&1 && echo VideoPath: configured
echo [note] the scene needs H.264 MP4. Configure a playlist with:
echo        scripts\config.cmd videos "C:\ProgramData\LogonVideo\videos"

echo === install DONE: lock the screen (Win+L) or reboot to see it ===
echo Check state any time with: scripts\config.cmd status
endlocal
exit /b 0