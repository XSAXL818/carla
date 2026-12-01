# Capture the editor's game window (client only) in a tight burst, plus two crops
# (top chip strip, gate verdict area) so the wording can be read without opening
# the 1600x900 frame. Optionally kills a backend process tree first, so the
# timestamp of every shot is relative to the kill.
# Usage: powershell -NoProfile -File snap_burst.ps1 -Tag a1a -Shots 14 [-KillPid 1234] [-AbsLog <path>]
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Tag,
    [int]$Shots = 14,
    [int]$KillPid = 0,
    [int]$Port = 8765,
    [string]$AbsLog = '',
    [string]$ProcessName = 'UnrealEditor'
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
Add-Type -AssemblyName System.Drawing

if (-not ("BurstCap" -as [type])) {
Add-Type -ReferencedAssemblies System.Drawing @"
using System;
using System.Text;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Drawing;
using System.Drawing.Imaging;

public class BurstCap
{
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hwnd, out RECT r);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr hwnd, StringBuilder s, int n);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }

    public static string Capture(string processName, string outFull, string outTop, string outGate)
    {
        Process[] procs = Process.GetProcessesByName(processName);
        if (procs.Length == 0) throw new Exception("no process named '" + processName + "'");
        IntPtr h = IntPtr.Zero;
        foreach (Process p in procs) { p.Refresh(); if (p.MainWindowHandle != IntPtr.Zero) { h = p.MainWindowHandle; break; } }
        if (h == IntPtr.Zero) throw new Exception("process '" + processName + "' has no main window");
        RECT r;
        GetClientRect(h, out r);
        int w = r.Right - r.Left, hh = r.Bottom - r.Top;
        if (w <= 0 || hh <= 0) throw new Exception("empty client rect " + w + "x" + hh);
        using (var bmp = new Bitmap(w, hh))
        {
            using (var g = Graphics.FromImage(bmp))
            {
                IntPtr hdc = g.GetHdc();
                PrintWindow(h, hdc, 3);
                g.ReleaseHdc(hdc);
            }
            bmp.Save(outFull, ImageFormat.Png);
            Rectangle top = new Rectangle(Math.Max(0, 600), 0, Math.Min(w - 600, 700), Math.Min(hh, 54));
            using (var c = bmp.Clone(top, bmp.PixelFormat)) { c.Save(outTop, ImageFormat.Png); }
            Rectangle gate = new Rectangle(Math.Max(0, 460), Math.Min(hh - 1, 330), Math.Min(w - 460, 700), Math.Min(hh - 330, 260));
            using (var c = bmp.Clone(gate, bmp.PixelFormat)) { c.Save(outGate, ImageFormat.Png); }
        }
        return w + "x" + hh;
    }

    public static bool PortOpen(string host, int port, int ms)
    {
        try
        {
            using (var c = new System.Net.Sockets.TcpClient())
            {
                var ar = c.BeginConnect(host, port, null, null);
                bool ok = ar.AsyncWaitHandle.WaitOne(ms);
                if (!ok) return false;
                c.EndConnect(ar);
                return true;
            }
        }
        catch { return false; }
    }
}
"@
}

$sw = [Diagnostics.Stopwatch]::StartNew()
Write-Host ("t=0.000 listener on {0} present: {1}" -f $Port, [BurstCap]::PortOpen('127.0.0.1', $Port, 200))
if ($KillPid -gt 0) {
    Write-Host ("t={0:N3} taskkill /T /F /PID {1}" -f $sw.Elapsed.TotalSeconds, $KillPid)
    ($out = & taskkill /T /F /PID $KillPid 2>&1) | Out-Host
}

for ($i = 1; $i -le $Shots; $i++) {
    $t0 = $sw.Elapsed.TotalSeconds
    $base = Join-Path $here ("{0}-{1:d2}" -f $Tag, $i)
    $full = "$base.png"; $top = "$base-top.png"; $gate = "$base-gate.png"
    $size = [BurstCap]::Capture($ProcessName, $full, $top, $gate)
    $t1 = $sw.Elapsed.TotalSeconds
    $listen = [BurstCap]::PortOpen('127.0.0.1', $Port, 150)
    Write-Host ("shot {0:d2} t_start={1:N2} t_end={2:N2} {3} (port {4} listening={5})" -f $i, $t0, $t1, $size, $Port, $listen)
    Start-Sleep -Milliseconds 0
}

if ($AbsLog -and (Test-Path $AbsLog)) {
    Write-Host '--- panel log tail (liveness / gate / nothing listening) ---'
    $txt = Get-Content -Path $AbsLog -Raw
    ($txt -split "`r?`n") | Where-Object { $_ -match 'liveness|nothing is listening|is gone|backend gate|backend process|listening' } |
        Select-Object -Last 12 | ForEach-Object { Write-Host $_.Trim() }
}
