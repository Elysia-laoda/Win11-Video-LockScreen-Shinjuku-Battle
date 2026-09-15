@echo off
REM Stage 1 install: register the credential provider shell. Run elevated in the
REM guest. Touches exactly three registry locations and one directory, so the
REM rollback in uninstall.cmd is complete and enumerable.
setlocal
set "SRC=%~dp1"
set "TARGET=C:\Program Files\LogonVideo"
set "CLSID={D4E7A1B2-3C5F-4A8E-9B6D-71C2F0E5A934}"

echo === install %DATE% %TIME% ===

if not exist "%TARGET%" mkdir "%TARGET%"
copy /y "%~dp0LogonVideoProvider.dll" "%TARGET%\LogonVideoProvider.dll" >nul
if errorlevel 1 ( echo [FAIL] copy & exit /b 1 )
echo [1/4] copied to %TARGET%

REM InprocServer32 is what CoCreateInstance resolves. ThreadingModel=Apartment
REM matches the single-threaded provider implementation.
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%" /ve /d "LogonVideoProvider" /f >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\InprocServer32" /ve /d "%TARGET%\LogonVideoProvider.dll" /f >nul
reg add "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\InprocServer32" /v ThreadingModel /d "Apartment" /f >nul
if errorlevel 1 ( echo [FAIL] CLSID registration & exit /b 1 )
echo [2/4] CLSID registered

REM Installing means enabling: clear any suppression a previous Ctrl+Alt+F11
REM emergency stop left behind. Without this, an emergency-stopped machine
REM would stay silent through every future install, which is a very confusing
REM way to lose an afternoon.
reg delete "HKLM\SOFTWARE\LogonVideo" /v Disabled /f >nul 2>&1
echo [1b/4] emergency-stop suppression cleared

REM This key is what makes LogonUI enumerate the provider.
reg add "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\%CLSID%" /ve /d "LogonVideo" /f >nul
if errorlevel 1 ( echo [FAIL] provider registration & exit /b 1 )
echo [3/4] credential provider registered

reg query "HKLM\SOFTWARE\Classes\CLSID\%CLSID%\InprocServer32" /ve
reg query "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\%CLSID%" /ve
echo [4/4] verified

echo === install DONE ===
endlocal
exit /b 0
