$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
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
    if (-not $vcvars) {
        $vcvarsCandidates = @(
            'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat',
            'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat',
            'C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat',
            'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat'
        )
        $vcvars = $vcvarsCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    }
    if (-not $vcvars) {
        $vcvars = Get-ChildItem -Path 'C:\Program Files\Microsoft Visual Studio', 'C:\Program Files (x86)\Microsoft Visual Studio' -Filter 'vcvars64.bat' -Recurse -ErrorAction SilentlyContinue |
            Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
    }
}
if (-not $hasCl -and -not $vcvars) {
    throw 'MSVC cl.exe / vcvars64.bat not found.'
}

$initLine = if (-not $hasCl) { "call `"$vcvars`"`r`nif errorlevel 1 exit /b 1" } else { 'rem using active MSVC environment' }
$srcDir = Join-Path $root 'src'
# The island: its page goes into the program, and Microsoft's WebView2 SDK shows it (NuGet package Microsoft.Web.WebView2).
$wv = Join-Path $buildDir 'deps\webview2'
if (-not (Test-Path (Join-Path $wv 'WebView2.h'))) { throw "WebView2 SDK missing: put WebView2.h, WebView2EnvironmentOptions.h and WebView2LoaderStatic.lib (x64) of the NuGet package Microsoft.Web.WebView2 into $wv" }
$pageDir = Join-Path $buildDir 'app-designs'
if (Get-Command 'python' -ErrorAction SilentlyContinue) {
    & python (Join-Path $srcDir 'home\make.py') auto
    if ($LASTEXITCODE -ne 0) { throw 'The island page did not build.' }
}
if (-not (Test-Path (Join-Path $pageDir 'dotkin-home.html'))) { throw 'The island page is missing: python src/home/make.py' }

$batPath = Join-Path $buildDir '_compile.cmd'
$batContent = @"
@echo off
setlocal
$initLine

rc /nologo /i "$srcDir" /i "$pageDir" /i "$srcDir\home" /fo "$buildDir\dotkin.res" "$srcDir\dotkin.rc"
if errorlevel 1 exit /b 1

rc /nologo /i "$srcDir" /fo "$buildDir\guard.res" "$srcDir\guard.rc"
if errorlevel 1 exit /b 1

cl /nologo /utf-8 /std:c++20 /O2 /W4 /WX /EHsc /Fo"$buildDir\\" /Fe"$buildDir\dotkin-guard.exe" "$srcDir\guard.cpp" "$buildDir\guard.res" /link /SUBSYSTEM:WINDOWS user32.lib shell32.lib
if errorlevel 1 exit /b 1

cl /nologo /utf-8 /std:c++20 /O2 /W4 /WX /EHsc /Fo"$buildDir\\" /Fe"$buildDir\dotkin-launch-guard.exe" "$srcDir\launch_guard.cpp" /link /SUBSYSTEM:WINDOWS user32.lib shell32.lib
if errorlevel 1 exit /b 1

cl /nologo /utf-8 /std:c++20 /O2 /W4 /WX /EHsc /I"$wv" /Fo"$buildDir\\" /Fe"$buildDir\dotkin-standard.exe" "$srcDir\cat_main.cpp" "$buildDir\dotkin.res" /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib dwmapi.lib shell32.lib advapi32.lib shcore.lib hid.lib ole32.lib version.lib "$wv\WebView2LoaderStatic.lib"
if errorlevel 1 exit /b 1

cl /nologo /utf-8 /std:c++20 /O2 /W4 /WX /EHsc /I"$wv" /Fo"$buildDir\\" /Fe"$buildDir\dotkin-uiaccess.exe" "$srcDir\cat_main.cpp" "$buildDir\dotkin.res" /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTINPUT:"$srcDir\uiaccess.manifest" /MANIFESTUAC:NO user32.lib gdi32.lib dwmapi.lib shell32.lib advapi32.lib shcore.lib hid.lib ole32.lib version.lib "$wv\WebView2LoaderStatic.lib"
if errorlevel 1 exit /b 1
"@

Set-Content -Path $batPath -Value $batContent -Encoding ASCII
& cmd.exe /c $batPath
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}
Remove-Item -Force -ErrorAction SilentlyContinue $batPath

$expected = @(
    'dotkin-guard.exe',
    'dotkin-launch-guard.exe',
    'dotkin-standard.exe',
    'dotkin-uiaccess.exe'
)
foreach ($exe in $expected) {
    $p = Join-Path $buildDir $exe
    if (-not (Test-Path $p)) {
        throw "Expected binary missing: $p"
    }
}

Write-Host "Built Dotkin binaries in $buildDir" -ForegroundColor Green
Get-ChildItem $buildDir -Filter '*.exe' | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
