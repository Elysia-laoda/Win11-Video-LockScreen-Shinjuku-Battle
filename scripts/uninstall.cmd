@echo off
REM Removes everything install.cmd created. Safe to run repeatedly.
REM
REM The DLL cannot be deleted while LogonUI has it loaded, so removal of the
REM file is attempted and, if it fails, deferred to the next boot via
REM PendingFileRenameOperations. The registry entries -- which are what actually
REM disable the provider -- are removed unconditionally and first.
setlocal
set "TARGET=C:\Program Files\LogonVideo"
set "CLSID={D4E7A1B2-3C5F-4A8E-9B6D-71C2F0E5A934}"
set "ROOT=HKLM\SOFTWARE\LogonVideo"

echo === uninstall %DATE% %TIME% ===

reg delete "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\%CLSID%" /f >nul 2>&1
echo [1/4] provider registration removed

reg delete "HKLM\SOFTWARE\Classes\CLSID\%CLSID%" /f >nul 2>&1
echo [2/4] CLSID registration removed

REM Both switches go as well: leaving a parked or disabled scene behind would
REM make a reinstall look broken until somebody remembered to clear them.
reg delete "%ROOT%" /v Disabled /f >nul 2>&1
reg delete "%ROOT%" /v HoldUntil /f >nul 2>&1
echo [3/4] switches cleared

taskkill /f /im overlay.exe >nul 2>&1
del /f /q "%TARGET%\overlay.exe" >nul 2>&1
del /f /q "%TARGET%\LogonVideoProvider.dll" >nul 2>&1
if exist "%TARGET%\LogonVideoProvider.dll" (
    echo [4/4] DLL still loaded; deferring delete to next boot
    reg add "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager" /v PendingFileRenameOperations /t REG_MULTI_SZ /d "\??\%TARGET%\LogonVideoProvider.dll\0\0" /f >nul
) else (
    rmdir "%TARGET%" >nul 2>&1
    echo [4/4] binaries removed
)

echo --- residual check ---
reg query "HKLM\SOFTWARE\Classes\CLSID\%CLSID%" >nul 2>&1 && echo [WARN] CLSID key still present
reg query "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\%CLSID%" >nul 2>&1 && echo [WARN] provider key still present
dir /b "%TARGET%" 2>nul
echo [note] the lock screen image override, if you set one, is cleared by:
echo        scripts\config.cmd still-clear
echo === uninstall DONE (restart once if the DLL was deferred) ===
endlocal
exit /b 0