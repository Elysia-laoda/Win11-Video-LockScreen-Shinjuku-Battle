@echo off
REM One entry point for everything that reports or changes the scene's state.
REM
REM   config.cmd status | enable | disable | hold [minutes] | videos <folder>
REM              | order random|listed | exit-when-done 0|1 | still [ms]
REM              | still-clear | logs [file]
REM
REM Verbs marked (admin) in the usage text need an elevated prompt.
setlocal
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
"%PS%" -NoProfile -NoLogo -ExecutionPolicy Bypass -File "%~dp0config.ps1" %*
exit /b %ERRORLEVEL%