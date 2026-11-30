#requires -Version 7.2
param(
    [Parameter(Mandatory)][string]$SDL2IncludeDirectory,
    [Parameter(Mandatory)][string]$SDL2Runtime,
    [string]$OutputDirectory = "$PSScriptRoot/build-receiver"
)
$ErrorActionPreference = 'Stop'
$source = "$PSScriptRoot/private-source"
foreach ($path in @("$SDL2IncludeDirectory/SDL.h", $SDL2Runtime)) {
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing SDL2 dependency: $path" }
}
if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    throw 'Run from a Visual Studio 2022 x64 developer PowerShell with cl.exe, rc.exe and lib.exe available.'
}
[void][IO.Directory]::CreateDirectory($OutputDirectory)
Push-Location $OutputDirectory
try {
    & lib.exe /nologo "/def:$source/SDL2.def" /machine:x64 /out:SDL2.lib
    if ($LASTEXITCODE) { throw 'SDL2 import library generation failed' }
    Copy-Item "$source/DoubleShot.ico" ./DoubleShot.ico -Force
    Copy-Item "$source/DoubleShot.rc" ./DoubleShot.rc -Force
    & rc.exe /nologo /foDoubleShot.res DoubleShot.rc
    if ($LASTEXITCODE) { throw 'Double Shot resource build failed' }
    $features = @('/DCEMUX_ALLY_CLEAN_MIC','/DCEMUX_ALLY_AMIIBO','/DCEMUX_ALLY_SDL2',
        '/DCEMUX_ALLY_DS4','/DCEMUX_ALLY_HOST_PROFILE','/DCEMUX_ALLY_OVERLAY',
        '/DCEMUX_ALLY_DOUBLE_SHOT','/DCEMUX_ALLY_DOUBLE_SHOT_TUNED','/DCEMUX_ALLY_CAMERA',
        '/DDOUBLE_SHOT_AZAHAR')
    & cl.exe /nologo /O2 /MT /EHsc /std:c++20 /W4 /DUNICODE /D_UNICODE "/I$source" "/I$SDL2IncludeDirectory" @features `
        "$source/AllyReceiver.cpp" "$source/AllyLan.cpp" DoubleShot.res '/Fe:Double Shot.exe' `
        user32.lib gdi32.lib msimg32.lib comctl32.lib shell32.lib ole32.lib uuid.lib ws2_32.lib bcrypt.lib crypt32.lib winmm.lib xinput.lib `
        mfplat.lib mf.lib mfuuid.lib wmcodecdspuuid.lib windowsapp.lib hid.lib setupapi.lib cabinet.lib SDL2.lib `
        /link /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup
    if ($LASTEXITCODE) { throw 'Double Shot build failed' }
    Copy-Item -LiteralPath $SDL2Runtime -Destination ./SDL2.dll -Force
} finally { Pop-Location }
