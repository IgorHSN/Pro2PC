# Builds everything and runs the tests. Usage: .\build.ps1 [-Clean] [-Release]
param([switch]$Clean, [switch]$Release)
$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Install Visual Studio (or Build Tools) with the C++ component.' }
$cmakeDir = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
$build = Join-Path $PSScriptRoot 'build'
if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }
& "$cmakeDir\cmake.exe" -S $PSScriptRoot -B $build -A x64
if ($LASTEXITCODE) { throw 'Configuration failed.' }
& "$cmakeDir\cmake.exe" --build $build --config Release --parallel
if ($LASTEXITCODE) { throw 'Build failed.' }
& "$cmakeDir\ctest.exe" --test-dir $build -C Release --output-on-failure
if ($LASTEXITCODE) { throw 'A test failed.' }
$dist = Join-Path $PSScriptRoot 'dist'
New-Item -ItemType Directory -Force $dist | Out-Null
Copy-Item "$build\Release\Pro2PC.exe", "$build\Release\pro2pc-cli.exe" $dist
Write-Host "Ready: $dist\Pro2PC.exe"
if ($Release) { # installer and portable version
    $iscc = "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" |
        Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $iscc) { throw 'Install Inno Setup 6: winget install JRSoftware.InnoSetup' }
    # Official driver installer, included in both packages. Only this exact file is accepted.
    $driver = Join-Path $build 'ViGEmBus_1.22.0_x64_x86_arm64.exe'
    if (-not (Test-Path $driver)) {
        Write-Host 'Downloading ViGEmBus 1.22.0...'
        [Net.ServicePointManager]::SecurityProtocol = 'Tls12'
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -UseBasicParsing -OutFile $driver `
            'https://github.com/nefarius/ViGEmBus/releases/download/v1.22.0/ViGEmBus_1.22.0_x64_x86_arm64.exe'
    }
    if ((Get-FileHash $driver).Hash -ne '89220A7865076B342892F98865F3499FB7C4CFD673159E89D352C360FD014C6A') {
        throw "Unexpected ViGEmBus file: $driver"
    }
    & $iscc /Qp "$PSScriptRoot\installer\Pro2PC.iss"
    if ($LASTEXITCODE) { throw 'Could not build the installer.' }
    $version = (Get-Item "$dist\Pro2PC.exe").VersionInfo.FileVersion
    $name = "Pro2PC-$version-portable"
    $stage = Join-Path $build $name
    if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
    New-Item -ItemType Directory $stage | Out-Null
    Copy-Item "$dist\Pro2PC.exe", "$dist\pro2pc-cli.exe" $stage
    Copy-Item "$PSScriptRoot\README.md", "$PSScriptRoot\LICENSE.md", $driver $stage
    Copy-Item -Recurse "$PSScriptRoot\third_party" $stage
    # PowerShell 5.1's Compress-Archive writes paths with "\", which some extractors do not understand.
    & "$env:SystemRoot\System32\tar.exe" -a -c -f "$dist\$name.zip" -C $build $name
    if ($LASTEXITCODE) { throw 'Could not build the portable version.' }
    Write-Host "Ready: $dist\Pro2PC-$version-setup.exe"
    Write-Host "Ready: $dist\$name.zip"
}
