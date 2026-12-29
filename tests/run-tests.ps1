$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$buildDir = Join-Path $root 'build'
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

$hasCl = $null -ne (Get-Command 'cl.exe' -ErrorAction SilentlyContinue)
$vcvars = $null
if (-not $hasCl) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($vsPath) {
            $candidate = Join-Path ($vsPath | Select-Object -First 1) 'VC\Auxiliary\Build\vcvars64.bat'
            if (Test-Path $candidate) { $vcvars = $candidate }
        }
    }
}
if (-not $hasCl -and -not $vcvars) {
    throw 'MSVC cl.exe / vcvars64.bat not found.'
}

$initLine = if (-not $hasCl) { "call `"$vcvars`" >nul`r`nif errorlevel 1 exit /b 1" } else { 'rem using active MSVC environment' }
$srcDir = Join-Path $root 'src'
$testCpp = Join-Path $root 'tests\regression_tests.cpp'
$testExe = Join-Path $buildDir 'regression_tests.exe'
$batPath = Join-Path $buildDir '_compile_tests.cmd'

$batContent = @"
@echo off
setlocal
$initLine
cl /nologo /utf-8 /std:c++20 /O2 /W4 /WX /EHsc /I"$srcDir" "$testCpp" /Fo"$buildDir\regression_tests.obj" /Fe"$testExe" /link user32.lib hid.lib advapi32.lib
if errorlevel 1 exit /b 1
"@

Set-Content -Path $batPath -Value $batContent -Encoding ASCII
& cmd.exe /c $batPath
if ($LASTEXITCODE -ne 0) { throw "Test compilation failed with exit code $LASTEXITCODE" }
Remove-Item -Force -ErrorAction SilentlyContinue $batPath

& $testExe
if ($LASTEXITCODE -ne 0) { throw "C++ regression tests failed with exit code $LASTEXITCODE" }

& node (Join-Path $root 'tests\island_regression.mjs')
if ($LASTEXITCODE -ne 0) { throw "Island JS regression tests failed with exit code $LASTEXITCODE" }
