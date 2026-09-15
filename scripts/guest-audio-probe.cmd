@echo off
REM Reports the guest's audio situation.
REM
REM Written as a zero-argument .cmd because passing switches through vmrun has
REM proven unreliable; the wrapper is what actually runs.
set "OUT=C:\lv-audio.txt"

echo === audio probe %DATE% %TIME% === > "%OUT%"
echo --- sound class devices (PnP) --- >> "%OUT%"
"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command ^
  "Get-CimInstance Win32_SoundDevice | ForEach-Object { $_.Name + ' | status=' + $_.Status + ' | present=' + $_.Present }" >> "%OUT%" 2>&1
echo --- audio endpoints registered with MMDevice --- >> "%OUT%"
"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command ^
  "$k='HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render'; if(Test-Path $k){ (Get-ChildItem $k).Count } else { 'no MMDevices Render key' }" >> "%OUT%" 2>&1
echo --- audiosrv / AudioEndpointBuilder services --- >> "%OUT%"
"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command ^
  "Get-Service Audiosrv,AudioEndpointBuilder -ErrorAction SilentlyContinue | ForEach-Object { $_.Name + '=' + $_.Status }" >> "%OUT%" 2>&1
echo --- PCI devices seen by the guest --- >> "%OUT%"
"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command ^
  "Get-CimInstance Win32_PnPEntity | Where-Object { $_.Name -match 'Audio|Sound|High Definition' } | ForEach-Object { $_.Name + ' | ' + $_.Status }" >> "%OUT%" 2>&1
echo --- default render device (if any) --- >> "%OUT%"
"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command ^
  "Add-Type -AssemblyName System.Windows.Forms -ErrorAction SilentlyContinue; try { $m = New-Object -ComObject MMDeviceEnumerator; 'MMDevice COM created' } catch { 'no MMDevice COM: ' + $_.Exception.Message }" >> "%OUT%" 2>&1
echo --- problem devices in device manager --- >> "%OUT%"
"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command ^
  "$d = Get-CimInstance Win32_PnPEntity | Where-Object { $_.ConfigManagerErrorCode -ne 0 }; if($d){ $d | ForEach-Object { $_.Name + ' err=' + $_.ConfigManagerErrorCode } } else { 'none' }" >> "%OUT%" 2>&1
echo === DONE === >> "%OUT%"
exit /b 0
