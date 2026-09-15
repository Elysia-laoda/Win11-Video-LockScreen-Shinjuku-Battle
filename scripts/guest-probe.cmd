@echo off
REM Guest-side probe. Writes one file so the host can read facts back with a
REM single copy, instead of trying to pass a complex command line through
REM bash -> vmrun -> cmd, where quoting is unreliable.
set "OUT=C:\lv-probe.txt"
set "LV=C:\ProgramData\LogonVideo"

if not exist "%LV%" mkdir "%LV%"

echo === probe %DATE% %TIME% === > "%OUT%"
echo --- identity --- >> "%OUT%"
whoami >> "%OUT%" 2>&1
whoami /groups | findstr /i "Mandatory" >> "%OUT%" 2>&1
echo --- session / shell --- >> "%OUT%"
tasklist /fi "imagename eq explorer.exe" /fo csv /nh >> "%OUT%" 2>&1
tasklist /fi "imagename eq LogonUI.exe" /fo csv /nh >> "%OUT%" 2>&1
echo --- os --- >> "%OUT%"
ver >> "%OUT%" 2>&1
echo --- video present --- >> "%OUT%"
dir /b "%LV%\video.mp4" >> "%OUT%" 2>&1
for %%f in ("%LV%\video.mp4") do echo size=%%~zf >> "%OUT%"
echo --- overlay present --- >> "%OUT%"
dir /b "%LV%\overlay.exe" >> "%OUT%" 2>&1
echo --- existing provider count --- >> "%OUT%"
reg query "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers" 2>nul | find /c "{" >> "%OUT%"
echo --- our provider registered? --- >> "%OUT%"
reg query "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\{D4E7A1B2-3C5F-4A8E-9B6D-71C2F0E5A934}" >> "%OUT%" 2>&1
echo --- group policy that blanks the logon background --- >> "%OUT%"
reg query "HKLM\SOFTWARE\Policies\Microsoft\Windows\System" /v DisableLogonBackgroundImage >> "%OUT%" 2>&1
echo --- restart-with-autologon (ARSO): 1 = disabled --- >> "%OUT%"
reg query "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System" /v DisableAutomaticRestartSignOn >> "%OUT%" 2>&1
echo --- winlogon autologon --- >> "%OUT%"
reg query "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon" /v AutoAdminLogon >> "%OUT%" 2>&1
echo --- lock screen config for the current user --- >> "%OUT%"
reg query "HKCU\Software\Microsoft\Windows\CurrentVersion\Lock Screen" >> "%OUT%" 2>&1
echo --- spotlight on lock screen (RotatingLockScreen) --- >> "%OUT%"
reg query "HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager" /v RotatingLockScreenEnabled >> "%OUT%" 2>&1
reg query "HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager" /v RotatingLockScreenOverlayEnabled >> "%OUT%" 2>&1
echo --- is the overlay still running right now --- >> "%OUT%"
tasklist /fi "imagename eq overlay.exe" /fo csv /nh >> "%OUT%" 2>&1
tasklist /fi "imagename eq LogonUI.exe" /fo csv /nh >> "%OUT%" 2>&1
tasklist /fi "imagename eq LockApp.exe" /fo csv /nh >> "%OUT%" 2>&1
echo === DONE === >> "%OUT%"
exit /b 0
