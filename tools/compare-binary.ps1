# Whole-file byte comparison of two binaries, summarised as differing runs.
#
# Deliberately a plain linear compare rather than a section-aware one: the
# section-aware version printed mangled section names, which meant it was
# reading the section headers at the wrong offset and its per-section counts
# could not be trusted. A simple compare over the whole file has no such
# failure mode, and the shape of the differences (how many runs, how long) is
# enough to tell embedded-path noise from a real code difference.
#
# Usage: powershell -File compare-binary.ps1 -New <path> -Old <path>
param(
    [Parameter(Mandatory = $true)][string]$New,
    [Parameter(Mandatory = $true)][string]$Old
)

$newBytes = [IO.File]::ReadAllBytes($New)
$oldBytes = [IO.File]::ReadAllBytes($Old)
$name = Split-Path $Old -Leaf

if ($newBytes.Length -ne $oldBytes.Length) {
    Write-Output ("{0}: SIZE DIFFERS  new={1}  old={2}" -f $name, $newBytes.Length, $oldBytes.Length)
    exit 1
}

$offsets = New-Object System.Collections.Generic.List[int]
for ($i = 0; $i -lt $oldBytes.Length; $i++) {
    if ($newBytes[$i] -ne $oldBytes[$i]) { $offsets.Add($i) }
}

Write-Output ("{0}: {1} bytes, size identical" -f $name, $oldBytes.Length)
if ($offsets.Count -eq 0) {
    Write-Output "  byte-for-byte identical"
    exit 0
}

# Group the differing offsets into contiguous runs.
$runs = New-Object System.Collections.Generic.List[object]
$start = $offsets[0]
$prev = $offsets[0]
for ($k = 1; $k -lt $offsets.Count; $k++) {
    if ($offsets[$k] -ne $prev + 1) {
        $runs.Add([pscustomobject]@{ Start = $start; End = $prev })
        $start = $offsets[$k]
    }
    $prev = $offsets[$k]
}
$runs.Add([pscustomobject]@{ Start = $start; End = $prev })

Write-Output ("  differing bytes: {0} across {1} run(s)" -f $offsets.Count, $runs.Count)
$single = ($runs | Where-Object { $_.End -eq $_.Start }).Count
Write-Output ("  runs that are a single byte: {0}" -f $single)
$longest = $runs | Sort-Object { -($_.End - $_.Start) } | Select-Object -First 5
foreach ($r in $longest) {
    Write-Output ("    longest run: 0x{0:X} - 0x{1:X}  ({2} bytes)" -f $r.Start, $r.End, ($r.End - $r.Start + 1))
}
