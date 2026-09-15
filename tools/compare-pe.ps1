# Compares two PE files section by section.
#
# Written as a file rather than passed to powershell -Command, because doing
# that from the shell silently ate the variables ("$s.Raw" arrived as ".Raw")
# and the script then reported every section as identical without ever
# comparing anything. A confident, meaningless result is worse than an error.
#
# Usage: powershell -File compare-pe.ps1 -New <path> -Old <path>
param(
    [Parameter(Mandatory = $true)][string]$New,
    [Parameter(Mandatory = $true)][string]$Old
)

function Get-PeSections([string]$path) {
    $bytes = [IO.File]::ReadAllBytes($path)
    $peOffset = [BitConverter]::ToInt32($bytes, 0x3C)
    $sectionCount = [BitConverter]::ToUInt16($bytes, $peOffset + 6)

    $sections = @()
    for ($i = 0; $i -lt $sectionCount; $i++) {
        $headerAt = $peOffset + 24 + ($i * 40)
        $name = ([Text.Encoding]::ASCII.GetString($bytes, $headerAt, 8)).Trim([char]0)
        $rawSize = [BitConverter]::ToUInt32($bytes, $headerAt + 16)
        $rawPtr = [BitConverter]::ToUInt32($bytes, $headerAt + 20)
        $sections += [pscustomobject]@{ Name = $name; Raw = $rawPtr; Size = $rawSize }
    }
    return [pscustomobject]@{ Bytes = $bytes; Sections = $sections }
}

$newPe = Get-PeSections $New
$oldPe = Get-PeSections $Old

if ($newPe.Bytes.Length -ne $oldPe.Bytes.Length) {
    Write-Output ("{0}: sizes differ, {1} vs {2} bytes" -f (Split-Path $New -Leaf), $newPe.Bytes.Length, $oldPe.Bytes.Length)
    exit 1
}

$total = 0
Write-Output ("{0}: {1} bytes, identical size" -f (Split-Path $New -Leaf), $oldPe.Bytes.Length)
foreach ($section in $oldPe.Sections) {
    if ($section.Size -eq 0) { continue }
    $start = [int]$section.Raw
    $end = [Math]::Min([int]($section.Raw + $section.Size), [int]$oldPe.Bytes.Length)
    $differing = 0
    $firstAt = -1
    for ($i = $start; $i -lt $end; $i++) {
        if ($newPe.Bytes[$i] -ne $oldPe.Bytes[$i]) {
            $differing++
            if ($firstAt -lt 0) { $firstAt = $i }
        }
    }
    $total += $differing
    if ($differing -eq 0) {
        Write-Output ("  {0,-10} raw={1,-7} identical" -f $section.Name, $section.Size)
    }
    else {
        Write-Output ("  {0,-10} raw={1,-7} differs in {2} byte(s), first at 0x{3:X}" -f $section.Name, $section.Size, $differing, $firstAt)
    }
}
Write-Output ("  total differing bytes in sections: {0}" -f $total)
