param(
    [string]$Version = '2.0.1',
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root 'build'
$distDir = Join-Path $root 'dist'
$stageDir = Join-Path $distDir '_stage'

if (-not $SkipBuild) {
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'build.ps1')
    if ($LASTEXITCODE -ne 0) { throw "build.ps1 failed with exit code $LASTEXITCODE" }
}

New-Item -ItemType Directory -Force -Path $distDir | Out-Null
if (Test-Path $stageDir) { Remove-Item -Recurse -Force $stageDir }

$wvLicense = Join-Path $buildDir 'deps\webview2\LICENSE.txt'
if (-not (Test-Path $wvLicense)) {
    throw "WebView2 redistribution license missing: $wvLicense"
}

# 1. Portable x64 package (standard uiAccess=false, no admin or certificate needed)
$portableName = "Dotkin-v$Version-portable-x64"
$portableStage = Join-Path $stageDir $portableName
New-Item -ItemType Directory -Force -Path $portableStage | Out-Null
Copy-Item -Force (Join-Path $buildDir 'dotkin-standard.exe') (Join-Path $portableStage 'Dotkin.exe')
Copy-Item -Force (Join-Path $buildDir 'dotkin-guard.exe') (Join-Path $portableStage 'dotkin-guard.exe')
Copy-Item -Force (Join-Path $buildDir 'dotkin-launch-guard.exe') (Join-Path $portableStage 'dotkin-launch-guard.exe')
Copy-Item -Force (Join-Path $root 'restore-cursor.ps1') (Join-Path $portableStage 'restore-cursor.ps1')
Copy-Item -Force (Join-Path $root 'README.md') (Join-Path $portableStage 'README.md')
Copy-Item -Force (Join-Path $root 'LICENSE') (Join-Path $portableStage 'LICENSE')
Copy-Item -Force $wvLicense (Join-Path $portableStage 'WebView2-LICENSE.txt')

$portableZip = Join-Path $distDir "$portableName.zip"
Remove-Item -Force -ErrorAction SilentlyContinue $portableZip
Compress-Archive -Path (Join-Path $portableStage '*') -DestinationPath $portableZip -CompressionLevel Optimal

# 2. UIAccess x64 bundle (requires signing with a trusted cert or install-dotkin.ps1 for local dev)
$uiName = "Dotkin-v$Version-uiaccess-unsigned-x64"
$uiStage = Join-Path $stageDir $uiName
New-Item -ItemType Directory -Force -Path $uiStage | Out-Null
Copy-Item -Force (Join-Path $buildDir 'dotkin-uiaccess.exe') (Join-Path $uiStage 'dotkin-uiaccess.exe')
Copy-Item -Force (Join-Path $buildDir 'dotkin-guard.exe') (Join-Path $uiStage 'dotkin-guard.exe')
Copy-Item -Force (Join-Path $buildDir 'dotkin-launch-guard.exe') (Join-Path $uiStage 'dotkin-launch-guard.exe')
Copy-Item -Force (Join-Path $root 'install-dotkin.ps1') (Join-Path $uiStage 'install-dotkin.ps1')
Copy-Item -Force (Join-Path $root 'restore-cursor.ps1') (Join-Path $uiStage 'restore-cursor.ps1')
Copy-Item -Force (Join-Path $root 'README.md') (Join-Path $uiStage 'README.md')
Copy-Item -Force (Join-Path $root 'LICENSE') (Join-Path $uiStage 'LICENSE')
Copy-Item -Force $wvLicense (Join-Path $uiStage 'WebView2-LICENSE.txt')

$uiZip = Join-Path $distDir "$uiName.zip"
Remove-Item -Force -ErrorAction SilentlyContinue $uiZip
Compress-Archive -Path (Join-Path $uiStage '*') -DestinationPath $uiZip -CompressionLevel Optimal

Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $stageDir

# 3. Optional Inno Setup 6 installer if ISCC.exe is installed
$innoRegPath = @(
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*',
    'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*',
    'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*'
) | ForEach-Object { Get-ItemProperty $_ -ErrorAction SilentlyContinue } |
    Where-Object { $_.DisplayName -match 'Inno Setup' -and $_.InstallLocation } |
    Select-Object -First 1 -ExpandProperty InstallLocation

$iscc = @(
    (Get-Command 'iscc.exe' -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source),
    $(if ($innoRegPath) { Join-Path $innoRegPath 'ISCC.exe' }),
    'C:\Program Files (x86)\Inno Setup 6\ISCC.exe',
    'C:\Program Files\Inno Setup 6\ISCC.exe',
    (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
    (Join-Path $env:LOCALAPPDATA 'Programs\Antigravity IDE\resources\app\node_modules\innosetup\bin\ISCC.exe')
) | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1

if ($iscc) {
    Write-Host "Building Inno Setup installer with $iscc..." -ForegroundColor Cyan
    & $iscc "/DAppVersion=$Version" (Join-Path $root 'installer\dotkin.iss')
    if ($LASTEXITCODE -ne 0) { throw "ISCC failed with exit code $LASTEXITCODE" }
} else {
    Write-Host 'Note: Inno Setup 6 (ISCC.exe) not found; skipping .exe installer build.' -ForegroundColor Yellow
}

# 4. SHA-256 checksums for all artifacts in dist\
$checksumFile = Join-Path $distDir 'SHA256SUMS.txt'
Remove-Item -Force -ErrorAction SilentlyContinue $checksumFile
$artifacts = Get-ChildItem -Path $distDir -File | Where-Object { $_.Extension -in @('.zip', '.exe') } | Sort-Object Name
$lines = foreach ($a in $artifacts) {
    $h = (Get-FileHash -Path $a.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    "$h  $($a.Name)"
}
Set-Content -Path $checksumFile -Value $lines -Encoding ASCII

Write-Host "Release artifacts packaged in $distDir" -ForegroundColor Green
Get-ChildItem -Path $distDir -File | Select-Object Name, Length, LastWriteTime | Format-Table -AutoSize
