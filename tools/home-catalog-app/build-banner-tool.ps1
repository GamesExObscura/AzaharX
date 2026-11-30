#requires -Version 7.2
$ErrorActionPreference='Stop'
$root=$PSScriptRoot
$source="$root/tools/bannertool-source/bannertool-1.2.0/source"
$output="$root/tools/native"
[void][IO.Directory]::CreateDirectory($output)
$vars=& $env:ComSpec /d /s /c '"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul && set'
if($LASTEXITCODE){throw 'MSVC environment failed'}
foreach($line in $vars){if($line -match '^([^=]+)=(.*)$'){[Environment]::SetEnvironmentVariable($Matches[1],$Matches[2])}}
$files=@(Get-ChildItem -LiteralPath $source -Recurse -File | Where-Object Extension -in '.cpp','.c' | ForEach-Object FullName)
Push-Location $output
try {
    & cl.exe /nologo /O2 /EHsc /std:c++17 /D_CRT_SECURE_NO_WARNINGS /Dalloca=_alloca /FImalloc.h /DVERSION_MAJOR=1 /DVERSION_MINOR=2 /DVERSION_MICRO=0 "/I$source" $files /Fe:bannertool.exe *> "$output/build.log"
    if($LASTEXITCODE){Get-Content "$output/build.log" -Tail 30;throw 'Native bannertool compilation failed'}
} finally {Pop-Location}
Get-FileHash -LiteralPath "$output/bannertool.exe"
