# B reverse-two, isolated: the backend process stays alive and keeps its listening
# socket, it just stops answering (/health hangs). That is the "backend is there but
# slow / CARLA is stuck" case, and it must never be reported as "the process is gone".
#
# The panel is started against a healthy backend first, so the chip is 健康 · 正常
# before the freeze: whatever it says afterwards is a verdict about the stuck backend,
# not a leftover from an earlier outage.
[CmdletBinding()]
param(
    [string]$ShotDir = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\acceptance\stop-outage-evidence\b3-stuck',
    [int]$Port = 8765,
    [int]$FreezeSeconds = 40
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
New-Item -ItemType Directory -Force -Path $ShotDir | Out-Null

Add-Type -Namespace Win32 -Name Native -MemberDefinition @'
[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
[DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
'@

$listener = Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (-not $listener) { throw "nothing is listening on $Port" }
$proc = Get-Process -Id $listener.OwningProcess
Write-Host ("backend pid {0} ({1}) is the listener on {2}" -f $proc.Id, $proc.ProcessName, $Port)

function Shot([string]$Name) {
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'capture_panel.ps1') `
        -Out (Join-Path $ShotDir $Name) | Out-Null
    $now = (Get-Date).ToString('HH:mm:ss.fff')
    Write-Host ("  shot {0} at {1}" -f $Name, $now)
}

$t0 = Get-Date
Shot '01-before.png'

# Keep the socket alive but stop serving: the process is still there, the port is
# still bound, every request now hangs.
$null = [Win32.Native]::NtSuspendProcess($proc.Handle)
Write-Host ("suspended backend at {0}" -f (Get-Date).ToString('HH:mm:ss.fff'))

$plan = @(
    @{ at = 5;  name = '02-t05s.png' },
    @{ at = 12; name = '03-t12s.png' },
    @{ at = 18; name = '04-t18s.png' },
    @{ at = 26; name = '05-t26s.png' },
    @{ at = 34; name = '06-t34s.png' }
)
foreach ($step in $plan) {
    $target = $t0.AddSeconds($step.at)
    while ((Get-Date) -lt $target) { Start-Sleep -Milliseconds 100 }
    $listening = Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue
    $alive = Get-Process -Id $proc.Id -ErrorAction SilentlyContinue
    Write-Host ("t={0,4:N1}s port listening={1} process alive={2}" -f `
        ((Get-Date) - $t0).TotalSeconds, [bool]$listening, [bool]$alive)
    Shot $step.name
}

while (((Get-Date) - $t0).TotalSeconds -lt $FreezeSeconds) { Start-Sleep -Milliseconds 100 }
$null = [Win32.Native]::NtResumeProcess($proc.Handle)
Write-Host ("resumed backend at {0} ({1:N1}s frozen)" -f (Get-Date).ToString('HH:mm:ss.fff'), $FreezeSeconds)
Start-Sleep -Seconds 8
Shot '99-after-resume.png'
