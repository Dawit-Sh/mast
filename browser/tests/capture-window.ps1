# Saves a picture of every visible top-level window of one process, without bringing it to the
# front (PrintWindow asks the window to draw itself, so it works for a window behind others).
#   powershell -File capture-window.ps1 -ProcessId 1234 -Prefix C:\path\name
# Writes name-1.png, name-2.png ... and prints each path.
#   -Trim             leaves out the borders Windows adds around a window
#   -Width -Height    gives the window this size first, in physical pixels, borders not counted
param(
    [Parameter(Mandatory = $true)][int]$ProcessId,
    [Parameter(Mandatory = $true)][string]$Prefix,
    [switch]$Trim,
    [int]$Width = 0,
    [int]$Height = 0
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class MastCapture {
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lparam);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc callback, IntPtr lparam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr hwnd, uint cmd);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int w, int h, uint flags);
    [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr hwnd, int attribute, out RECT rect, int size);
    public static List<IntPtr> WindowsOf(uint pid) {
        var found = new List<IntPtr>();
        EnumWindows((hwnd, l) => {
            uint owner;
            GetWindowThreadProcessId(hwnd, out owner);
            // Visible, and not owned by another window (menus and tooltips are).
            if (owner == pid && IsWindowVisible(hwnd) && GetWindow(hwnd, 4) == IntPtr.Zero) found.Add(hwnd);
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
'@
[MastCapture]::SetProcessDPIAware() | Out-Null
$n = 0
foreach ($hwnd in [MastCapture]::WindowsOf([uint32]$ProcessId)) {
    $rect = New-Object MastCapture+RECT
    [MastCapture]::GetWindowRect($hwnd, [ref]$rect) | Out-Null
    $w = $rect.Right - $rect.Left
    $h = $rect.Bottom - $rect.Top
    if ($w -lt 200 -or $h -lt 120) { continue }
    # What is seen of the window: without the see-through borders it is resized by.
    $seen = $rect
    if ($Trim -or $Width) { [MastCapture]::DwmGetWindowAttribute($hwnd, 9, [ref]$seen, 16) | Out-Null }
    if ($Width) {
        # 0x14: keep its place among the other windows, don't make it the active one.
        [MastCapture]::SetWindowPos($hwnd, [IntPtr]::Zero, $rect.Left, $rect.Top,
            $Width + $w - ($seen.Right - $seen.Left), $Height + $h - ($seen.Bottom - $seen.Top), 0x14) | Out-Null
        continue
    }
    $bitmap = New-Object System.Drawing.Bitmap $w, $h
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $hdc = $graphics.GetHdc()
    # 2 = PW_RENDERFULLCONTENT: what a GPU-drawn window (a browser) needs.
    $ok = [MastCapture]::PrintWindow($hwnd, $hdc, 2)
    $graphics.ReleaseHdc($hdc)
    $graphics.Dispose()
    if ($ok) {
        $n++
        $file = "$Prefix-$n.png"
        if ($Trim) {
            $part = New-Object System.Drawing.Rectangle ($seen.Left - $rect.Left), ($seen.Top - $rect.Top), ($seen.Right - $seen.Left), ($seen.Bottom - $seen.Top)
            $whole = $bitmap
            $bitmap = $whole.Clone($part, $whole.PixelFormat)
            $whole.Dispose()
        }
        $bitmap.Save($file, [System.Drawing.Imaging.ImageFormat]::Png)
        Write-Output $file
    }
    $bitmap.Dispose()
}
