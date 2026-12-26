# Compila tudo e roda os testes. Uso: .\build.ps1 [-Clean] [-Release]
param([switch]$Clean, [switch]$Release)
$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Instale o Visual Studio (ou Build Tools) com o componente de C++.' }
$cmakeDir = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
$build = Join-Path $PSScriptRoot 'build'
if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }
& "$cmakeDir\cmake.exe" -S $PSScriptRoot -B $build -A x64
if ($LASTEXITCODE) { throw 'Falha ao configurar.' }
& "$cmakeDir\cmake.exe" --build $build --config Release --parallel
if ($LASTEXITCODE) { throw 'Falha ao compilar.' }
& "$cmakeDir\ctest.exe" --test-dir $build -C Release --output-on-failure
if ($LASTEXITCODE) { throw 'Um teste falhou.' }
$dist = Join-Path $PSScriptRoot 'dist'
New-Item -ItemType Directory -Force $dist | Out-Null
Copy-Item "$build\Release\Pro2PC.exe", "$build\Release\pro2pc-cli.exe" $dist
Write-Host "Pronto: $dist\Pro2PC.exe"
if ($Release) { # instalador e versão portátil
    $iscc = "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" |
        Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $iscc) { throw 'Instale o Inno Setup 6: winget install JRSoftware.InnoSetup' }
    & $iscc /Qp "$PSScriptRoot\installer\Pro2PC.iss"
    if ($LASTEXITCODE) { throw 'Falha ao gerar o instalador.' }
    $version = (Get-Item "$dist\Pro2PC.exe").VersionInfo.FileVersion
    $name = "Pro2PC-$version-portable"
    $stage = Join-Path $build $name
    if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
    New-Item -ItemType Directory $stage | Out-Null
    Copy-Item "$dist\Pro2PC.exe", "$dist\pro2pc-cli.exe" $stage
    Copy-Item "$PSScriptRoot\README.md" "$stage\LEIAME.md"
    # O Compress-Archive do PowerShell 5.1 grava caminhos com "\", que alguns extratores não entendem.
    & "$env:SystemRoot\System32\tar.exe" -a -c -f "$dist\$name.zip" -C $build $name
    if ($LASTEXITCODE) { throw 'Falha ao gerar a versão portátil.' }
    Write-Host "Pronto: $dist\Pro2PC-$version-instalador.exe"
    Write-Host "Pronto: $dist\$name.zip"
}
