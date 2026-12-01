# Start / stop / probe the test-platform backend the way a human would:
# launch.ps1 in the foreground of its own pwsh, output redirected to a log.
param(
    [Parameter(Mandatory = $true)][ValidateSet('start', 'stop', 'probe')][string]$Action,
    [int]$Port = 8765,
    [string]$Log = ''
)

$launch = 'C:\GameProject\CarlaUE5\carla\Unreal\CarlaUnreal\Source\TestPlatform\Platform\backend\launch.ps1'

function Get-Listener([int]$p) {
    Get-NetTCPConnection -LocalPort $p -State Listen -ErrorAction SilentlyContinue
}

switch ($Action) {
    'start' {
        if (Get-Listener $Port) { "already listening on $Port"; break }
        $wrapper = Join-Path $PSScriptRoot 'backend-wrapper.ps1'
        Set-Content -LiteralPath $wrapper -Encoding utf8 -Value @"
param([int]`$Port, [string]`$Log)
& '$launch' -Port `$Port *> `$Log
"@
        $arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $wrapper, '-Port', "$Port", '-Log', $Log)
        $p = Start-Process -FilePath 'pwsh' -ArgumentList $arguments -WindowStyle Hidden -PassThru
        "started pwsh pid=$($p.Id) log=$Log"
    }
    'stop' {
        # proc.terminate() only kills the pwsh: the python child keeps the port.
        # Kill by port owner first, then the pwsh wrappers that spawned it.
        $wrappers = Get-CimInstance Win32_Process -Filter "Name='pwsh.exe'" |
            Where-Object { $_.CommandLine -like '*backend-wrapper.ps1*' }
        $listeners = Get-Listener $Port
        if ($listeners) {
            $listeners | ForEach-Object {
                "killing listener pid=$($_.OwningProcess) on $Port"
                Stop-Process -Id $_.OwningProcess -Force -ErrorAction SilentlyContinue
            }
        } else { "nothing listening on $Port" }
        $wrappers | ForEach-Object {
            "killing wrapper pwsh pid=$($_.ProcessId)"
            Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue
        }
        Start-Sleep -Milliseconds 800
        foreach ($i in 1..20) {
            if (-not (Get-Listener $Port)) { break }
            Start-Sleep -Milliseconds 250
        }
        if (Get-Listener $Port) { "STILL LISTENING on $Port" } else { "port $Port released" }
    }
    'probe' {
        foreach ($path in 'health', 'maps', 'vehicles', 'weather') {
            $sw = [System.Diagnostics.Stopwatch]::StartNew()
            try {
                $r = Invoke-WebRequest "http://127.0.0.1:$Port/$path" -TimeoutSec 10 -UseBasicParsing
                $body = $r.Content
                if ($body.Length -gt 160) { $body = $body.Substring(0, 160) + '…' }
                "/$path -> $($r.StatusCode) in $([int]$sw.ElapsedMilliseconds) ms: $body"
            } catch {
                "/$path -> FAILED in $([int]$sw.ElapsedMilliseconds) ms: $($_.Exception.Message)"
            }
        }
    }
}
