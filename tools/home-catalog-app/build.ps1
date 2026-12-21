#requires -Version 5.1
$ErrorActionPreference='Stop'
$root=$PSScriptRoot
$out=Join-Path $root 'build'
[void][IO.Directory]::CreateDirectory($out)
Add-Type -AssemblyName System.Drawing
$icon=New-Object Drawing.Bitmap(48,48)
$graphics=[Drawing.Graphics]::FromImage($icon)
try {
    $graphics.Clear([Drawing.Color]::FromArgb(25,149,190))
    $brush=New-Object Drawing.SolidBrush([Drawing.Color]::White)
    try {
        foreach($x in 7,26){foreach($y in 7,26){$graphics.FillRectangle($brush,$x,$y,15,15)}}
    } finally {$brush.Dispose()}
    $icon.Save("$out/icon.png",[Drawing.Imaging.ImageFormat]::Png)
} finally {$graphics.Dispose();$icon.Dispose()}
$banner=New-Object Drawing.Bitmap(256,128)
$graphics=[Drawing.Graphics]::FromImage($banner)
try {
    $graphics.Clear([Drawing.Color]::FromArgb(241,246,248))
    $brush=New-Object Drawing.SolidBrush([Drawing.Color]::FromArgb(0,153,201))
    $font=New-Object Drawing.Font('Segoe UI',18,[Drawing.FontStyle]::Bold)
    try {$graphics.DrawString('HOME CATALOGS',$font,$brush,12,46)} finally {$font.Dispose();$brush.Dispose()}
    $banner.Save("$out/banner.png",[Drawing.Imaging.ImageFormat]::Png)
} finally {$graphics.Dispose();$banner.Dispose()}
$stream=[IO.File]::Create("$out/silence.wav")
$writer=New-Object IO.BinaryWriter($stream)
try {
    $writer.Write([Text.Encoding]::ASCII.GetBytes('RIFF'));$writer.Write([int]44136)
    $writer.Write([Text.Encoding]::ASCII.GetBytes('WAVEfmt '));$writer.Write([int]16)
    $writer.Write([int16]1);$writer.Write([int16]1);$writer.Write([int]22050);$writer.Write([int]44100)
    $writer.Write([int16]2);$writer.Write([int16]16);$writer.Write([Text.Encoding]::ASCII.GetBytes('data'))
    $writer.Write([int]44100);$writer.Write((New-Object byte[] 44100))
} finally {$writer.Dispose()}
if (!(Test-Path -LiteralPath "$root/tools/native/bannertool.exe")) {
    & "$root/build-banner-tool.ps1"
}
& "$root/tools/native/bannertool.exe" makebanner -i "$out/banner.png" -a "$out/silence.wav" -o "$out/banner.bin"
if($LASTEXITCODE){throw 'Native catalog banner build failed'}
$arm='C:/devkitPro/devkitARM/bin/arm-none-eabi-gcc.exe'
& $arm -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -mword-relocations -fshort-enums `
    -O2 -Wall -Wextra -Werror -D__3DS__ -IC:/devkitPro/libctru/include `
    '-specs=3dsx.specs' "$root/main.c" -LC:/devkitPro/libctru/lib -lcitro2d -lcitro3d -lctru -lm -o "$out/catalog.elf"
if($LASTEXITCODE){throw 'Native HOME Catalogs compile failed'}
& 'C:/devkitPro/tools/bin/smdhtool.exe' --create 'HOME Catalogs' 'Choose your HOME game catalog' 'AzaharX' "$out/icon.png" "$out/catalog.smdh"
if($LASTEXITCODE){throw 'Native catalog icon build failed'}
& "$root/tools/makerom/makerom.exe" -f ncch -target t -rsf "$root/catalog.rsf" -elf "$out/catalog.elf" `
    -icon "$out/catalog.smdh" -banner "$out/banner.bin" -o "$out/home-catalogs.cxi"
if($LASTEXITCODE){throw 'Native catalog NCCH packaging failed'}
Get-FileHash -LiteralPath "$out/home-catalogs.cxi"
