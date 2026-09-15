# Injects synthetic input after a delay.
#
# This exists to test one specific claim: that the overlay notices input it
# never receives as a window message. mouse_event/keybd_event push events
# through the same input path as real hardware, so GetLastInputInfo should see
# them -- which is the property the whole hand-back mechanism rests on.
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class Inj {
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, int dx, int dy, uint data, UIntPtr extra);
  public static void Press() {
    keybd_event(0x41, 0, 0, UIntPtr.Zero);   // 'A' down
    keybd_event(0x41, 0, 2, UIntPtr.Zero);   // 'A' up
    mouse_event(0x0001, 7, 7, 0, UIntPtr.Zero);  // relative move
  }
}
"@

$out = 'C:\lv-inject.txt'
Add-Content -Path $out -Value ('start ' + (Get-Date -Format 'HH:mm:ss.fff'))

Start-Sleep -Seconds 8

[Inj]::Press()
Add-Content -Path $out -Value ('injected ' + (Get-Date -Format 'HH:mm:ss.fff'))
