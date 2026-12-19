<#
  Builds Llama Share (Release), places the ready-to-run app in dist\ and packs it as LlamaShare.zip.
  Example:  .\build.ps1 -QtDir C:\Qt\6.10.3\msvc2022_64 -Test
#>
param(
    [string]$QtDir = 'C:\Qt\6.10.3\msvc2022_64',
    [string]$BuildDir = "$PSScriptRoot\build",
    [switch]$Test,
    [switch]$NoDeploy
)
$ErrorActionPreference = 'Stop'
function Invoke-Step([string]$What, [scriptblock]$Command) {
    & $Command
    if ($LASTEXITCODE -ne 0) { throw "$What failed (exit code $LASTEXITCODE)" }
}
# Version 17 = VS 2022: matches the Qt kit msvc2022_64.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -products * -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
if (-not $vs) { throw 'Visual Studio 2022 (Build Tools) with C++ tools not found.' }
$env:PATH = "$(Split-Path $vswhere);$env:PATH" # vcvars64.bat calls vswhere.exe
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -LiteralPath "env:$($Matches[1])" -Value $Matches[2] }
}
# Qt DLLs for the tests; cl.exe explicitly, so that no other g++ in PATH wins.
$env:PATH = "$QtDir\bin;$env:PATH"
Invoke-Step 'CMake' { cmake -S $PSScriptRoot -B $BuildDir -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl "-DCMAKE_PREFIX_PATH=$QtDir" }
Invoke-Step 'Build' { cmake --build $BuildDir }
if ($Test) { Invoke-Step 'Tests' { ctest --test-dir $BuildDir --output-on-failure } }
if (-not $NoDeploy) {
    $dist = Join-Path $PSScriptRoot 'dist'
    if (Test-Path $dist) { Remove-Item -Recurse -Force $dist }
    New-Item -ItemType Directory -Force $dist | Out-Null
    foreach ($exe in 'LlamaShare.exe', 'llamashare-signaling.exe', 'llamashare-cli.exe') {
        Copy-Item "$BuildDir\bin\$exe" $dist -Force
        Invoke-Step 'windeployqt' { & "$QtDir\bin\windeployqt.exe" --release --no-translations --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler --verbose 0 "$dist\$exe" }
    }
    Copy-Item "$PSScriptRoot\guest\*" $dist # start script for the guest
    Copy-Item "$PSScriptRoot\LICENSE", "$PSScriptRoot\THIRD-PARTY-NOTICES.md" $dist
    # One ZIP for host and guest, with everything in a LlamaShare folder.
    $package = Join-Path $BuildDir 'package'
    $zip = Join-Path $PSScriptRoot 'LlamaShare.zip'
    if (Test-Path $package) { Remove-Item -Recurse -Force $package }
    New-Item -ItemType Directory -Force $package | Out-Null
    Copy-Item -Recurse $dist "$package\LlamaShare"
    Compress-Archive "$package\LlamaShare" $zip -Force
    Write-Host "Done: $dist and $zip"
}
