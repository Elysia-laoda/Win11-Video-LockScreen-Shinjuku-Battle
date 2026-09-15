# Shows what the largest differing runs between two binaries actually contain.
#
# Knowing the count of differing bytes is not enough to judge a rebuild: the
# answer to "is this a real code difference or build metadata" is in the bytes
# themselves. Printing both sides as ASCII makes paths and symbol names obvious
# at a glance and code bytes obviously opaque.
#
# Usage: powershell -File diff-detail.ps1 -New <path> -Old <path> [-MaxRuns 8]
#
# The parameter is called MaxRuns rather than Runs because PowerShell variable
# names are case-insensitive: a parameter $Runs and a local $runs are the same
# variable, and the parameter's [int] constraint then rejects the list assigned
# to it.
param(
    [Parameter(Mandatory = $true)][string]$New,
    [Parameter(Mandatory = $true)][string]$Old,
    [int]$MaxRuns = 8
)

$newBytes = [IO.File]::ReadAllBytes($New)
$oldBytes = [IO.File]::ReadAllBytes($Old)

$offsets = New-Object System.Collections.Generic.List[int]
for ($i = 0; $i -lt $oldBytes.Length; $i++) {
    if ($newBytes[$i] -ne $oldBytes[$i]) { $offsets.Add($i) }
}
if ($offsets.Count -eq 0) { Write-Output "identical"; exit 0 }

$runs = New-Object System.Collections.Generic.List[object]
$start = $offsets[0]; $prev = $offsets[0]
for ($k = 1; $k -lt $offsets.Count; $k++) {
    if ($offsets[$k] -ne $prev + 1) {
        $runs.Add([pscustomobject]@{ Start = $start; End = $prev })
        $start = $offsets[$k]
    }
    $prev = $offsets[$k]
}
$runs.Add([pscustomobject]@{ Start = $start; End = $prev })

function Show-Ascii([byte[]]$bytes, [int]$from, [int]$count) {
    $end = [Math]::Min($from + $count, $bytes.Length) - 1
    $sb = New-Object System.Text.StringBuilder
    for ($i = $from; $i -le $end; $i++) {
        $c = $bytes[$i]
        if ($c -ge 32 -and $c -lt 127) { [void]$sb.Append([char]$c) } else { [void]$sb.Append('.') }
    }
    return $sb.ToString()
}

$chosen = $runs | Sort-Object { -($_.End - $_.Start) } | Select-Object -First $MaxRuns
foreach ($r in $chosen) {
    $len = $r.End - $r.Start + 1
    Write-Output ("run 0x{0:X} - 0x{1:X}  ({2} bytes)" -f $r.Start, $r.End, $len)
    Write-Output ("  new: " + (Show-Ascii $newBytes $r.Start ([Math]::Min($len, 200))))
    Write-Output ("  old: " + (Show-Ascii $oldBytes $r.Start ([Math]::Min($len, 200))))
    Write-Output ""
}
