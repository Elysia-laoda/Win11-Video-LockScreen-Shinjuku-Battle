@echo off
REM ===========================================================================
REM DISABLED ON PURPOSE. Do not enable this during an experiment.
REM
REM This injects synthetic input, and the overlay treats any input as "hand the
REM screen back". So running it while testing kills the scene being tested and
REM makes the result look like the overlay is broken when it is not.
REM
REM It stays on disk rather than being deleted so that the reason is visible
REM here instead of being rediscovered later.
REM ===========================================================================
echo guest-inject is disabled by design; see the comment in this file.
exit /b 0

REM --- original body, kept for reference ---
"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -NoLogo ^
  -ExecutionPolicy Bypass -File "C:\Windows\Temp\guest-inject.ps1" > C:\lv-inject-stdout.txt 2>&1
echo wrapper_exit=%ERRORLEVEL% >> C:\lv-inject-stdout.txt
exit /b 0
