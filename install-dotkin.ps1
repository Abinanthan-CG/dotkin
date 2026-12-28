#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Core

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root 'build'
$installDir = 'C:\Program Files\Dotkin'
$certSubject = 'CN=DotkinLocalDev'
$signtool = @(
    (Get-Command 'signtool.exe' -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source),
    'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe'
) | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
if (-not $signtool) {
    $signtool = Get-ChildItem -Path 'C:\Program Files (x86)\Windows Kits\10\bin\*\x64\signtool.exe' -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $signtool) {
    throw 'signtool.exe not found. Install the Windows 10/11 SDK.'
}

$binRoot = if (Test-Path (Join-Path $buildDir 'dotkin-uiaccess.exe')) { $buildDir } else { $root }
$srcMain = Join-Path $binRoot 'dotkin-uiaccess.exe'
$srcGuard = Join-Path $binRoot 'dotkin-guard.exe'
$srcLaunch = Join-Path $binRoot 'dotkin-launch-guard.exe'
foreach ($f in @($srcMain, $srcGuard, $srcLaunch)) {
    if (-not (Test-Path $f)) {
        throw "Missing build artifact: $f (run build.ps1 first)"
    }
}

Get-Process -Name 'dotkin*' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 300
# This also stopped the guard that puts the normal cursor back, so do that here
$restoreScript = Join-Path $root 'restore-cursor.ps1'
if (Test-Path $restoreScript) { & $restoreScript }

New-Item -ItemType Directory -Force -Path $installDir | Out-Null
$dstMain = Join-Path $installDir 'dotkin.exe'
Copy-Item -Force $srcMain $dstMain
Copy-Item -Force $srcGuard (Join-Path $installDir 'dotkin-guard.exe')
Copy-Item -Force $srcLaunch (Join-Path $installDir 'dotkin-launch-guard.exe')
if (Test-Path $restoreScript) {
    Copy-Item -Force $restoreScript (Join-Path $installDir 'restore-cursor.ps1')
}

# Remove old spike binary if present
Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $installDir 'dotkin-spike.exe')

# Prune prior local certs
Get-ChildItem Cert:\LocalMachine\Root | Where-Object { $_.Subject -eq $certSubject } | ForEach-Object {
    Remove-Item -LiteralPath $_.PSPath -Force
}
Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $certSubject } | ForEach-Object {
    try {
        $oldKey = [System.Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($_)
        if ($oldKey -and ($oldKey -is [System.Security.Cryptography.RSACng])) { $oldKey.Key.Delete() }
    } catch {}
    Remove-Item -LiteralPath $_.PSPath -Force
}

$cert = New-SelfSignedCertificate `
    -Subject $certSubject `
    -Type CodeSigningCert `
    -Provider 'Microsoft Software Key Storage Provider' `
    -KeyAlgorithm RSA `
    -KeyLength 2048 `
    -KeyExportPolicy NonExportable `
    -CertStoreLocation 'Cert:\CurrentUser\My' `
    -NotAfter (Get-Date).AddYears(2)

$thumb = $cert.Thumbprint
$tempCer = Join-Path $env:TEMP ("dotkin-pub-" + $thumb + ".cer")

try {
    Export-Certificate -Cert $cert -FilePath $tempCer -Type CERT | Out-Null
    Import-Certificate -FilePath $tempCer -CertStoreLocation 'Cert:\LocalMachine\Root' | Out-Null
    & $signtool sign /fd SHA256 /s My /sha1 $thumb $dstMain
    if ($LASTEXITCODE -ne 0) { throw "signtool sign failed with exit code $LASTEXITCODE" }
}
finally {
    Remove-Item -Force -ErrorAction SilentlyContinue $tempCer
    try {
        $rsa = [System.Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($cert)
        if ($rsa -is [System.Security.Cryptography.RSACng]) { $rsa.Key.Delete() }
    } catch {}
    & certutil.exe -user -delstore My $thumb | Out-Null
    Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Thumbprint -eq $thumb } | ForEach-Object {
        Remove-Item -LiteralPath $_.PSPath -Force
    }
}

$sig = Get-AuthenticodeSignature -FilePath $dstMain
$rootCerts = @(Get-ChildItem Cert:\LocalMachine\Root | Where-Object { $_.Subject -eq $certSubject })
$rootHasKey = ($rootCerts.Count -eq 1) -and $rootCerts[0].HasPrivateKey
$myCount = @(Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $certSubject }).Count
Write-Host "Installed: $dstMain" -ForegroundColor Green
Write-Host "Signature: $($sig.Status) | RootCount=$($rootCerts.Count) (HasPrivateKey=$rootHasKey) | MyCount=$myCount"
if ($sig.Status -ne 'Valid' -or $rootCerts.Count -ne 1 -or $rootHasKey -or $myCount -ne 0) {
    throw "Post-install verification failed!"
}
