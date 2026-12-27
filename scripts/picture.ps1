# A picture of the screen, for scripts/smoke.mjs on Windows.
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$at = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
$picture = New-Object System.Drawing.Bitmap $at.Width, $at.Height
[System.Drawing.Graphics]::FromImage($picture).CopyFromScreen($at.Location, [System.Drawing.Point]::Empty, $at.Size)
$picture.Save((Join-Path (Get-Location) $args[0]))
