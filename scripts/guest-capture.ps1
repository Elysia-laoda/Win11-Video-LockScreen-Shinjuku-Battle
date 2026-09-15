# Captures the primary screen and writes quantitative facts about it.
#
# This exists because the person reading the result cannot look at a picture.
# "Is the video on screen" therefore has to be answered with numbers: a black or
# empty desktop has near-zero colour spread and the same signature on every
# capture, whereas a playing scene has many saturated pixels and a signature
# that changes between captures.
#
# Pixels are read through LockBits into a byte array rather than with GetPixel.
# GetPixel is a GDI+ call per pixel, which at this resolution is slow enough
# that the caller timed out.
#
# The first statement writes to the output file before anything can fail, so a
# silent no-op is distinguishable from a crash partway through.
$out = 'C:\lv-capture.txt'
Add-Content -Path $out -Value ('--- capture ' + (Get-Date -Format 'HH:mm:ss.fff'))

try {
  Add-Type -AssemblyName System.Windows.Forms -ErrorAction Stop
  Add-Type -AssemblyName System.Drawing -ErrorAction Stop
  Add-Content -Path $out -Value ('ps=' + $PSVersionTable.PSVersion + ' assemblies=ok')

  $bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
  Add-Content -Path $out -Value ('bounds=' + $bounds.Width + 'x' + $bounds.Height)

  $bmp = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height,
                                             ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $gfx = [System.Drawing.Graphics]::FromImage($bmp)
  $gfx.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
  $gfx.Dispose()

  $rect = New-Object System.Drawing.Rectangle 0, 0, $bounds.Width, $bounds.Height
  $data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
                        [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $stride = $data.Stride
  $bytes = New-Object byte[] ($stride * $bounds.Height)
  [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $bytes, 0, $bytes.Length)
  $bmp.UnlockBits($data)

  $step = 6
  $count = 0; $sumR = 0; $sumG = 0; $sumB = 0; $colourful = 0
  $buckets = New-Object 'System.Collections.Generic.HashSet[string]'
  for ($y = 0; $y -lt $bounds.Height; $y += $step) {
    $row = $y * $stride
    for ($x = 0; $x -lt $bounds.Width; $x += $step) {
      $i = $row + ($x * 4)
      $b = $bytes[$i]; $g = $bytes[$i + 1]; $r = $bytes[$i + 2]
      $sumR += $r; $sumG += $g; $sumB += $b
      $mx = [Math]::Max($r, [Math]::Max($g, $b))
      $mn = [Math]::Min($r, [Math]::Min($g, $b))
      if (($mx - $mn) -gt 30) { $colourful++ }
      [void]$buckets.Add(('{0},{1},{2}' -f [int]($r / 16), [int]($g / 16), [int]($b / 16)))
      $count++
    }
  }

  Add-Content -Path $out -Value ('result samples={0} meanRGB={1},{2},{3} colourful={4}% distinctBuckets={5}' -f `
    $count, [int]($sumR / $count), [int]($sumG / $count), [int]($sumB / $count), `
    [int](100 * $colourful / $count), $buckets.Count)

  $bmp.Save('C:\lv-capture-last.png', [System.Drawing.Imaging.ImageFormat]::Png)
  $bmp.Dispose()
  Add-Content -Path $out -Value 'CAPTURE_OK'
} catch {
  Add-Content -Path $out -Value ('ERROR ' + $_.Exception.GetType().FullName + ': ' + $_.Exception.Message)
}
