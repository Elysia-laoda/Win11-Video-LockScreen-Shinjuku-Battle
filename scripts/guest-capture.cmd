@echo off
REM Wrapper so the capture can be invoked with no arguments.
REM
REM Passing "-NoProfile -ExecutionPolicy Bypass -File <path>" straight through
REM vmrun proved unreliable: the guest program was reported as exiting with a
REM non-zero code and produced no output at all, which is the signature of the
REM arguments not arriving intact. A .cmd wrapper with zero arguments removes
REM that variable entirely.
set "OUT=C:\lv-capture-stdout.txt"
"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NoLogo ^
  -ExecutionPolicy Bypass -File "C:\Windows\Temp\guest-capture.ps1" > "%OUT%" 2>&1
echo wrapper_exit=%ERRORLEVEL% >> "%OUT%"
exit /b 0
