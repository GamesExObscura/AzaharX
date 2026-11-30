#requires -Version 7.2
param(
    [string]$BuildDirectory = (Join-Path $PSScriptRoot 'build-azaharx'),
    [string]$Qt6Directory,
    [switch]$RunTests
)
$ErrorActionPreference = 'Stop'
$options = @('-S', $PSScriptRoot, '-B', $BuildDirectory,
    '-G', 'Visual Studio 17 2022', '-A', 'x64',
    '-DENABLE_DOUBLE_SHOT=ON', '-DENABLE_TESTS=ON',
    '-DENABLE_CTEST=OFF', '-DENABLE_LTO=OFF')
if ($Qt6Directory) {
    $options += @('-DUSE_SYSTEM_QT=ON', "-DQt6_DIR=$Qt6Directory")
}
& cmake @options
if ($LASTEXITCODE) { throw 'AzaharX configuration failed' }
& cmake --build $BuildDirectory --config Release --target citra_meta tests
if ($LASTEXITCODE) { throw 'AzaharX build failed' }
if ($RunTests) {
    & (Join-Path $BuildDirectory 'bin/Release/tests.exe')
    if ($LASTEXITCODE) { throw 'AzaharX tests failed' }
}
Write-Output (Join-Path $BuildDirectory 'bin/Release/azaharx.exe')
