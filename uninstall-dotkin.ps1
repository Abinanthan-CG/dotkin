#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'

$installDir = 'C:\Program Files\Dotkin'
$certSubject = 'CN=DotkinLocalDev'

# 1. Stop any running Dotkin processes cleanly and immediately restore the Windows cursor
Get-Process -Name 'dotkin*' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 300

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class CursorRestorer {
    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool SystemParametersInfo(uint uiAction, uint uiParam, IntPtr pvParam, uint fWinIni);
}
'@ -ErrorAction SilentlyContinue
[CursorRestorer]::SystemParametersInfo(0x0057, 0, [IntPtr]::Zero, 0) | Out-Null

# 2. If an Inno Setup uninstaller exists, run it silently first
$unins = Join-Path $installDir 'unins000.exe'
if (Test-Path $unins) {
    Start-Process -FilePath $unins -ArgumentList '/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART' -Wait
}

# 3. Remove install folder if still present (manual install-dotkin.ps1 dev install)
if (Test-Path $installDir) {
    Remove-Item -Recurse -Force $installDir
    Write-Host "Removed $installDir"
}

# 4. Remove local dev self-signed certs if present
Get-ChildItem Cert:\LocalMachine\Root | Where-Object { $_.Subject -eq $certSubject } | ForEach-Object {
    Remove-Item -LiteralPath $_.PSPath -Force
    Write-Host "Removed Trusted Root cert $($_.Thumbprint)"
}
Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $certSubject } | ForEach-Object {
    Remove-Item -LiteralPath $_.PSPath -Force
    Write-Host "Removed Personal cert $($_.Thumbprint)"
}

# 5. Remove startup registry value if set
Remove-ItemProperty -Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name 'Dotkin' -ErrorAction SilentlyContinue

Write-Host "Your settings stay in $env:LOCALAPPDATA\Dotkin (delete the folder if you do not want them)."
Write-Host 'Dotkin cleanly uninstalled and Windows cursor restored.' -ForegroundColor Green
