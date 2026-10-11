# LogonVideo configuration and status.
#
# One entry point for everything that reports or changes the scene's state:
# status, enable, disable, hold, videos, order, exit-when-done, still,
# still-clear, logs. Run it through config.cmd.
#
# Written in Windows PowerShell 5.1 dialect on purpose: this file is part of a
# package that has to work on a machine where PowerShell 7 may not exist.
[CmdletBinding()]
param(
    [Parameter(Position = 0)][string]$Verb = 'status',
    [Parameter(Position = 1)][string]$Value,
    [Parameter(Position = 2)][string]$Value2
)

$ErrorActionPreference = 'Stop'

$Root      = 'HKLM:\SOFTWARE\LogonVideo'
$DataDir   = Join-Path $env:ProgramData 'LogonVideo'
$ProgramDir = 'C:\Program Files\LogonVideo'
$Overlay   = Join-Path $ProgramDir 'overlay.exe'
$Provider  = Join-Path $ProgramDir 'LogonVideoProvider.dll'
$Clsid     = '{D4E7A1B2-3C5F-4A8E-9B6D-71C2F0E5A934}'
$CspKey    = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\PersonalizationCSP'

# Write-Output rather than Write-Host: the log collector runs this script again
# and needs its output to be part of the pipeline, not just the console.
function Write-Line($text) { Write-Output $text }

# Culture-proof Unix seconds: -UFormat %s returns a decimal string, and casting
# that with [int] throws wherever the decimal separator is not a dot.
function Get-UnixNow {
    $epoch = [datetime]'1970-01-01 00:00:00Z'
    return [int](([datetime]::UtcNow - $epoch).TotalSeconds)
}

function Get-Value([string]$name) {
    $v = (Get-ItemProperty -Path $Root -Name $name -ErrorAction SilentlyContinue).$name
    return $v
}

function Test-Admin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    return (New-Object Security.Principal.WindowsPrincipal($id)).IsInRole(
        [Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Require-Admin([string]$what) {
    if (-not (Test-Admin)) {
        throw "$what needs an elevated prompt (right-click -> Run as administrator)."
    }
    if (-not (Test-Path $Root)) { New-Item -Path $Root -Force | Out-Null }
}

function Show-Status {
    Write-Line "=== LogonVideo status $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ==="

    Write-Line "--- registration ---"
    $registered = Test-Path "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\$Clsid"
    Write-Line ("credential provider registered : " + $(if ($registered) { 'yes' } else { 'NO' }))
    Write-Line ("overlay.exe                    : " + $(if (Test-Path $Overlay) { 'present' } else { 'MISSING' }))
    Write-Line ("provider dll                   : " + $(if (Test-Path $Provider) { 'present' } else { 'MISSING' }))

    Write-Line "--- switches ---"
    $disabled = Get-Value 'Disabled'
    if ($null -eq $disabled -or $disabled -eq 0) {
        Write-Line "Disabled   : not set        -> the scene is armed"
    } else {
        Write-Line "Disabled   : $disabled           -> the scene is OFF; run: config.cmd enable"
    }

    $hold = Get-Value 'HoldUntil'
    if ($null -eq $hold -or $hold -eq 0) {
        Write-Line "HoldUntil  : not set"
    } else {
        $now = Get-UnixNow
        $left = [int]($hold - $now)
        if ($left -gt 0) {
            $when = (Get-Date '1970-01-01').AddSeconds([double]$hold).ToLocalTime()
            Write-Line ("HoldUntil  : {0}  -> parked for another {1} min (until {2})" -f $hold, [int]($left / 60), $when)
        } else {
            Write-Line ("HoldUntil  : {0}  -> expired; the scene resumes at the next lock" -f $hold)
        }
    }

    Write-Line "--- playlist ---"
    $paths = Get-Value 'VideoPaths'
    $order = Get-Value 'PlayOrder'
    $exitWhenDone = Get-Value 'ExitWhenDone'
    if ($null -eq $order) { $order = 'random (default)' }
    if ($null -eq $exitWhenDone) { $exitWhenDone = 'auto (1 when the list has more than one entry)' }

    if ($paths) {
        $i = 0
        foreach ($p in $paths) {
            $i++
            if (Test-Path $p) {
                $f = Get-Item $p
                Write-Line ("{0}. {1}  ({2:N1} MB)" -f $i, $p, ($f.Length / 1MB))
            } else {
                Write-Line ("{0}. {1}  MISSING" -f $i, $p)
            }
        }
    } elseif (Get-Value 'VideoPath') {
        $p = Get-Value 'VideoPath'
        Write-Line ("VideoPath  : {0}  {1}" -f $p, $(if (Test-Path $p) { '' } else { 'MISSING' }))
    } else {
        $p = Join-Path $DataDir 'video.mp4'
        Write-Line ("default    : {0}  {1}" -f $p, $(if (Test-Path $p) { '' } else { 'MISSING' }))
    }
    Write-Line "PlayOrder    : $order"
    Write-Line "ExitWhenDone : $exitWhenDone"

    Write-Line "--- running now ---"
    $proc = @(Get-Process overlay -ErrorAction SilentlyContinue)
    Write-Line ("overlay processes : " + $proc.Count)
    Write-Line ("LogonUI processes : " + @(Get-Process LogonUI -ErrorAction SilentlyContinue).Count)

    Write-Line "--- last log lines ---"
    foreach ($channel in 'provider', 'overlay') {
        $log = Join-Path $DataDir "logs\$channel.log"
        Write-Line "[$channel]"
        if (Test-Path $log) {
            Get-Content -Path $log -Tail 4 | ForEach-Object { Write-Line ("  " + $_) }
        } else {
            Write-Line "  (no log yet)"
        }
    }
}

function Show-Logs([string]$outFile) {
    if (-not $outFile) {
        $outFile = Join-Path $env:USERPROFILE ("LogonVideo-report-{0}.txt" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
    }
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add("LogonVideo report $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')")
    $lines.Add("")
    $lines.Add("--- OS ---")
    $os = Get-CimInstance Win32_OperatingSystem
    $lines.Add(("{0} build {1}" -f $os.Caption, $os.BuildNumber))
    $cs = Get-CimInstance Win32_ComputerSystem
    $lines.Add(("{0} / {1}" -f $cs.Manufacturer, $cs.Model))
    $lines.Add("")
    $lines.Add("--- screens ---")
    Add-Type -AssemblyName System.Windows.Forms -ErrorAction SilentlyContinue
    foreach ($s in [System.Windows.Forms.Screen]::AllScreens) {
        $lines.Add(("{0} {1}x{2} primary={3}" -f $s.DeviceName, $s.Bounds.Width, $s.Bounds.Height, $s.Primary))
    }
    $lines.Add("")
    $lines.Add("--- video files ---")
    foreach ($f in @(Get-ChildItem -Path $DataDir -Filter *.mp4 -ErrorAction SilentlyContinue)) {
        $lines.Add(("{0}  {1:N1} MB" -f $f.FullName, ($f.Length / 1MB)))
    }
    $lines.Add("")
    foreach ($channel in 'provider', 'overlay') {
        $lines.Add("--- $channel.log (last 200 lines) ---")
        $log = Join-Path $DataDir "logs\$channel.log"
        if (Test-Path $log) {
            Get-Content -Path $log -Tail 200 | ForEach-Object { $lines.Add($_) }
        } else {
            $lines.Add("(no log yet)")
        }
        $lines.Add("")
    }
    $lines.Add("--- status ---")
    $lines.Add((& $PSCommandPath status 2>&1 | Out-String))

    Set-Content -Path $outFile -Value $lines -Encoding UTF8
    Write-Line "wrote $outFile"
}

function Set-Videos([string]$path) {
    Require-Admin 'configuring the playlist'
    if (-not $path) { $path = Join-Path $DataDir 'videos' }

    if (Test-Path -Path $path -PathType Container) {
        $files = @(Get-ChildItem -Path $path -File -ErrorAction Stop |
            Where-Object { $_.Extension -in '.mp4', '.m4v', '.mov' } |
            Sort-Object Name | ForEach-Object { $_.FullName })
    } elseif (Test-Path -Path $path -PathType Leaf) {
        $files = @((Get-Item $path).FullName)
    } else {
        throw "no such file or folder: $path"
    }
    if ($files.Count -eq 0) { throw "no .mp4 files under $path" }

    New-ItemProperty -Path $Root -Name 'VideoPaths' -PropertyType MultiString -Value $files -Force | Out-Null
    Remove-ItemProperty -Path $Root -Name 'VideoPath' -ErrorAction SilentlyContinue
    Write-Line ("VideoPaths set to {0} entries:" -f $files.Count)
    $files | ForEach-Object { Write-Line ("  " + $_) }
    Write-Line ("order: " + $(if (Get-Value 'PlayOrder') { Get-Value 'PlayOrder' } else { 'random (default)' }))
    Write-Line ("exitWhenDone: " + $(if ($null -ne (Get-Value 'ExitWhenDone')) { Get-Value 'ExitWhenDone' } else { 'auto' }))
}

function Set-Dword([string]$name, [int]$value) {
    Require-Admin "setting $name"
    New-ItemProperty -Path $Root -Name $name -PropertyType DWord -Value $value -Force | Out-Null
    Write-Line "$name = $value"
}

function Set-String([string]$name, [string]$value) {
    Require-Admin "setting $name"
    New-ItemProperty -Path $Root -Name $name -PropertyType String -Value $value -Force | Out-Null
    Write-Line "$name = $value"
}

function Set-Still([string]$seekMs) {
    Require-Admin 'writing a still frame and pointing the lock screen at it'
    if (-not (Test-Path $Overlay)) { throw "overlay.exe not found at $Overlay" }

    $video = Get-Value 'VideoPath'
    if (-not $video) {
        $candidate = Join-Path $DataDir 'video.mp4'
        if (Test-Path $candidate) { $video = $candidate }
    }
    if (-not $video) {
        $first = @(Get-Value 'VideoPaths') | Select-Object -First 1
        if ($first) { $video = $first }
    }
    if (-not $video -or -not (Test-Path $video)) { throw "no video found to take a frame from" }

    $bmp = Join-Path $DataDir 'lockscreen-still.bmp'
    $jpg = Join-Path $DataDir 'lockscreen-still.jpg'

    # The canvas has to be the screen the scene will cover, and this script may
    # be running where there is no screen: over WinRM it lands in session 0,
    # whose idea of a monitor is a 1024x768 placeholder, and the first still
    # this ever produced was that placeholder's size. So the size is asked of
    # the display adapters (which report the real mode even from session 0) and
    # handed to the overlay, which otherwise composes for the monitor it sees.
    $bestW = 0; $bestH = 0
    foreach ($vc in @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue)) {
        if ($vc.CurrentHorizontalResolution -and $vc.CurrentVerticalResolution) {
            if (($vc.CurrentHorizontalResolution * $vc.CurrentVerticalResolution) -gt ($bestW * $bestH)) {
                $bestW = [int]$vc.CurrentHorizontalResolution
                $bestH = [int]$vc.CurrentVerticalResolution
            }
        }
    }

    $stillArgs = @('--file', $video, '--extract-still', $bmp)
    if ($seekMs) {
        $stillArgs += @('--seek-ms', $seekMs)
    } else {
        # No position given: let the overlay sample several and keep the one
        # that looks like a picture rather than a fade-in.
        $stillArgs += @('--still-scan')
    }
    if ($bestW -gt 0) { $stillArgs += @('--still-size', ("{0}x{1}" -f $bestW, $bestH)) }
    Write-Line ("still canvas: " + $(if ($bestW -gt 0) { "$bestW x $bestH" } else { "the overlay's own monitor" }))

    # Start-Process -Wait, not "&": the overlay is a windows-subsystem binary,
    # so the call operator returns immediately and leaves $LASTEXITCODE alone.
    # -ArgumentList takes a command line, not an argument vector: an element
    # with a space in it has to be quoted here or it arrives as two arguments.
    $argLine = ($stillArgs | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' '
    $proc = Start-Process -FilePath $Overlay -ArgumentList $argLine -Wait -PassThru -WindowStyle Hidden
    if ($proc.ExitCode -ne 0 -or -not (Test-Path $bmp)) {
        throw "extract-still failed (exit $($proc.ExitCode))"
    }

    Add-Type -AssemblyName System.Drawing
    $img = [System.Drawing.Image]::FromFile($bmp)
    try {
        $codec = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() |
            Where-Object { $_.MimeType -eq 'image/jpeg' }
        $params = New-Object System.Drawing.Imaging.EncoderParameters(1)
        $params.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter(
            [System.Drawing.Imaging.Encoder]::Quality, 92L)
        $img.Save($jpg, $codec, $params)
    } finally {
        $img.Dispose()
    }
    Write-Line ("still written: $jpg  ({0:N0} bytes)" -f (Get-Item $jpg).Length)

    # Remember what was there before, so still-clear can put it back.
    $prevPath = (Get-ItemProperty -Path $CspKey -Name LockScreenImagePath -ErrorAction SilentlyContinue).LockScreenImagePath
    $prevStatus = (Get-ItemProperty -Path $CspKey -Name LockScreenImageStatus -ErrorAction SilentlyContinue).LockScreenImageStatus
    New-ItemProperty -Path $Root -Name 'PreviousLockScreenImagePath' -PropertyType String -Value ([string]$prevPath) -Force | Out-Null
    New-ItemProperty -Path $Root -Name 'PreviousLockScreenImageStatus' -PropertyType DWord -Value ([int]$prevStatus) -Force | Out-Null

    if (-not (Test-Path $CspKey)) { New-Item -Path $CspKey -Force | Out-Null }
    New-ItemProperty -Path $CspKey -Name LockScreenImageStatus -PropertyType DWord -Value 1 -Force | Out-Null
    New-ItemProperty -Path $CspKey -Name LockScreenImagePath -PropertyType String -Value $jpg -Force | Out-Null
    New-ItemProperty -Path $CspKey -Name LockScreenImageUrl  -PropertyType String -Value $jpg -Force | Out-Null
    Write-Line "lock screen image now points at the still (PersonalizationCSP)"
    Write-Line "revert with: config.cmd still-clear"
}

function Clear-Still {
    Require-Admin 'clearing the lock screen image override'
    $prevPath = Get-Value 'PreviousLockScreenImagePath'
    $prevStatus = Get-Value 'PreviousLockScreenImageStatus'
    if (Test-Path $CspKey) {
        Remove-ItemProperty -Path $CspKey -Name LockScreenImagePath -ErrorAction SilentlyContinue
        Remove-ItemProperty -Path $CspKey -Name LockScreenImageUrl -ErrorAction SilentlyContinue
        if ($null -ne $prevStatus) {
            New-ItemProperty -Path $CspKey -Name LockScreenImageStatus -PropertyType DWord -Value $prevStatus -Force | Out-Null
        } else {
            Remove-ItemProperty -Path $CspKey -Name LockScreenImageStatus -ErrorAction SilentlyContinue
        }
        if ($prevPath) {
            New-ItemProperty -Path $CspKey -Name LockScreenImagePath -PropertyType String -Value $prevPath -Force | Out-Null
            New-ItemProperty -Path $CspKey -Name LockScreenImageUrl -PropertyType String -Value $prevPath -Force | Out-Null
            New-ItemProperty -Path $CspKey -Name LockScreenImageStatus -PropertyType DWord -Value 1 -Force | Out-Null
            Write-Line "restored the previous lock screen image: $prevPath"
        } else {
            Write-Line "lock screen image override removed"
        }
    } else {
        Write-Line "no PersonalizationCSP key; nothing to clear"
    }
    Remove-ItemProperty -Path $Root -Name 'PreviousLockScreenImagePath' -ErrorAction SilentlyContinue
    Remove-ItemProperty -Path $Root -Name 'PreviousLockScreenImageStatus' -ErrorAction SilentlyContinue
}

switch ($Verb.ToLower()) {
    'status'      { Show-Status }
    'enable'      {
        Require-Admin 're-arming the scene'
        Remove-ItemProperty -Path $Root -Name 'Disabled' -ErrorAction SilentlyContinue
        Remove-ItemProperty -Path $Root -Name 'HoldUntil' -ErrorAction SilentlyContinue
        Write-Line "the scene is armed: Disabled and HoldUntil are clear"
        Write-Line "it appears at the next lock (Win+L) or the next boot"
    }
    'disable'     {
        Require-Admin 'turning the scene off'
        New-ItemProperty -Path $Root -Name 'Disabled' -PropertyType DWord -Value 1 -Force | Out-Null
        $killed = @(Get-Process overlay -ErrorAction SilentlyContinue)
        if ($killed.Count -gt 0) {
            $killed | Stop-Process -Force -ErrorAction SilentlyContinue
            Write-Line ("stopped {0} running overlay process(es)" -f $killed.Count)
        }
        Write-Line "Disabled = 1 : the scene will not start until 'config.cmd enable'"
    }
    'hold'        {
        Require-Admin 'parking the scene'
        $minutes = 15
        if ($Value) { $minutes = [int]$Value }
        if ($minutes -lt 1) { $minutes = 1 }
        if ($minutes -gt 1440) { $minutes = 1440 }
        $until = (Get-UnixNow) + ($minutes * 60)
        New-ItemProperty -Path $Root -Name 'HoldUntil' -PropertyType QWord -Value $until -Force | Out-Null
        Write-Line "parked for $minutes minutes (HoldUntil = $until); it resumes by itself"
    }
    'videos'      { Set-Videos $Value }
    'order'       {
        if ($Value -notin 'random', 'listed') { throw "usage: config.cmd order random|listed" }
        Set-String 'PlayOrder' $Value
    }
    'exit-when-done' {
        if ($Value -notin '0', '1') { throw "usage: config.cmd exit-when-done 0|1" }
        Set-Dword 'ExitWhenDone' ([int]$Value)
    }
    'still'       { Set-Still $Value }
    'still-clear' { Clear-Still }
    'logs'        { Show-Logs $Value }
    default {
        Write-Line "usage: config.cmd <verb> [value]"
        Write-Line "  status                    report registration, switches, playlist, running state"
        Write-Line "  enable                    clear Disabled and HoldUntil (admin)"
        Write-Line "  disable                   set Disabled=1 and stop the scene (admin)"
        Write-Line "  hold [minutes]            park the scene for a while, default 15 (admin)"
        Write-Line "  videos <folder|file>      play every .mp4 in the folder (admin)"
        Write-Line "  order random|listed       playback order (admin)"
        Write-Line "  exit-when-done 0|1        hand the screen back after the last entry (admin)"
        Write-Line "  still [seek-ms]           bake a still from the video and set it as the lock screen image (admin)"
        Write-Line "  still-clear               undo the lock screen image change (admin)"
        Write-Line "  logs [file]               collect logs and machine facts into one file"
        exit 2
    }
}
