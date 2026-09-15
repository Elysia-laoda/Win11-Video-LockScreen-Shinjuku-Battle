@echo off
REM Turns the audio-path diagnostic on or off.
REM
REM Zero-argument on purpose. Passing reg.exe switches through vmrun has failed
REM repeatedly ("A file was not found", "Guest program exited with non-zero exit
REM code"), so the switch lives here instead of on the command line.
set "ROOT=HKLM\SOFTWARE\LogonVideo"
set "OUT=C:\lv-testsound.txt"

if /i "%~1"=="off" goto off
reg add "%ROOT%" /v TestSound /t REG_DWORD /d 1 /f >nul 2>&1
echo [set] TestSound=1 (the scene will also play a Windows wav via winmm) > "%OUT%"
goto show

:off
reg delete "%ROOT%" /v TestSound /f >nul 2>&1
echo [set] TestSound removed (diagnostic off) > "%OUT%"

:show
reg query "%ROOT%" /v TestSound >> "%OUT%" 2>&1
exit /b 0
