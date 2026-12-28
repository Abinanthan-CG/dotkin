# Manual safety net: restores the active Windows cursor scheme in Per-Monitor-V2 DPI context.
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class CursorReset {
    [DllImport("user32.dll")] public static extern IntPtr SetProcessDpiAwarenessContext(IntPtr v);
    [DllImport("user32.dll")] public static extern bool SystemParametersInfoW(uint a, uint u, IntPtr p, uint f);
}
'@
[void][CursorReset]::SetProcessDpiAwarenessContext([IntPtr](-4))
$ok = [CursorReset]::SystemParametersInfoW(0x0057, 0, [IntPtr]::Zero, 0)
Write-Host "SPI_SETCURSORS restored (ok=$ok)"
