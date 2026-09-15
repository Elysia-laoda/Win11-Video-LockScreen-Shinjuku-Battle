# Normalises two overlay logs and reports whether the message bodies match.
#
# Reads as Unicode: the logger writes wide characters, and the file has no BOM,
# so a UTF-8 read leaves a NUL after every character and every split on '|'
# silently fails. That is not a hypothetical -- it produced a comparison where
# one side held 2061 entries and the other held none, which is obviously
# meaningless but was not obviously an encoding problem.
#
# Usage: powershell -File compare-logs.ps1 -A <log> -B <log>
param(
    [Parameter(Mandatory = $true)][string]$A,
    [Parameter(Mandatory = $true)][string]$B
)

function Get-Body([string]$path) {
    $text = [IO.File]::ReadAllText($path, [Text.Encoding]::Unicode)
    $bodies = New-Object 'System.Collections.Generic.List[string]'
    foreach ($line in ($text -split "`r?`n")) {
        $line = $line.Trim()
        if ($line.Length -eq 0) { continue }
        $parts = $line -split '\|', 2
        if ($parts.Count -lt 2) { continue }
        $body = $parts[1].Trim()
        # Values that legitimately vary between runs.
        $body = $body -replace 'pid=\d+', 'pid=X'
        $body = $body -replace 'hwnd=0x[0-9A-Fa-f]+', 'hwnd=X'
        $body = $body -replace 'scan0=0x[0-9A-Fa-f]+', 'scan0=X'
        $body = $body -replace 'src=0x[0-9A-Fa-f]+', 'src=X'
        $body = $body -replace 'lastInput=\d+ baseline=\d+', 'lastInput=X baseline=X'
        $bodies.Add($body)
    }
    return $bodies
}

$a = Get-Body $A
$b = Get-Body $B

Write-Output ("A ({0}): {1} message(s)" -f (Split-Path $A -Leaf), $a.Count)
Write-Output ("B ({0}): {1} message(s)" -f (Split-Path $B -Leaf), $b.Count)

$diff = Compare-Object $a $b
if (-not $diff) {
    Write-Output "MATCH: the two runs produced identical message sequences"
    exit 0
}

Write-Output ("DIFFER: {0} line(s)" -f $diff.Count)
$diff | Select-Object -First 25 | ForEach-Object {
    $side = if ($_.SideIndicator -eq '<=') { 'A only' } else { 'B only' }
    Write-Output ("  [{0}] {1}" -f $side, $_.InputObject)
}
