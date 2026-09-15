@echo off
REM Locks the console session, which is what makes LogonUI run and therefore
REM what makes it enumerate credential providers. Used to verify that the
REM provider is actually loaded, as opposed to merely registered.
REM
REM Zero arguments on purpose: arguments passed through vmrun have proven
REM unreliable, and this needs to work first time every time.
rundll32.exe user32.dll,LockWorkStation
exit /b 0
