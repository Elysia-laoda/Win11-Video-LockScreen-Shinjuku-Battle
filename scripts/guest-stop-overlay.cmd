@echo off
REM Emergency stop. Run via vmrun, which does not depend on the logon screen
REM working at all -- that is the whole point of it.
REM
REM Order matters: the suppression flag is set first, so that if anything
REM re-triggers a launch (a credential provider scenario change, a fresh
REM LogonUI) the overlay does not come straight back.
set "ROOT=HKLM\SOFTWARE\LogonVideo"

reg add "%ROOT%" /v Disabled /t REG_DWORD /d 1 /f >nul 2>&1
echo suppression flag set

taskkill /f /im overlay.exe >nul 2>&1
echo overlay killed

"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command ^
  "$n=(Get-Process overlay -ErrorAction SilentlyContinue | Measure-Object).Count; 'overlay remaining=' + $n" 2>&1

exit /b 0
