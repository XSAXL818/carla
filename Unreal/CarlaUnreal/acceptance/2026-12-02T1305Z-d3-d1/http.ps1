# Acceptance helper: timed HTTP against the test-platform backend.
# Records the exact status, elapsed milliseconds and verbatim body of every call.
# This file is evidence tooling only; it changes no product code.

$script:Base = 'http://127.0.0.1:8765'

function Send-Timed {
    param(
        [Parameter(Mandatory)][ValidateSet('GET', 'POST', 'DELETE')][string]$Method,
        [Parameter(Mandatory)][string]$Path,
        [string]$Json,
        [int]$TimeoutSec = 180,
        [string]$Label = ''
    )
    $url = if ($Path -like 'http*') { $Path } else { "$script:Base$Path" }
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $status = -2; $body = ''
    try {
        $params = @{
            Uri                = $url
            Method             = $Method
            TimeoutSec         = $TimeoutSec
            SkipHttpErrorCheck = $true
        }
        if ($Json) { $params.Body = $Json; $params.ContentType = 'application/json' }
        $r = Invoke-WebRequest @params
        $status = [int]$r.StatusCode
        $body = [string]$r.Content
    } catch {
        $status = -1
        $body = 'EXCEPTION: ' + $_.Exception.Message
    }
    $sw.Stop()
    $record = [ordered]@{
        at_utc = (Get-Date).ToUniversalTime().ToString('yyyy-MM-dd HH:mm:ss.fff')
        label  = $Label
        method = $Method
        path   = $Path
        status = $status
        ms     = [int]$sw.Elapsed.TotalMilliseconds
        body   = $body
    }
    [pscustomobject]$record
}

function Show-Record {
    param($Record)
    $b = $Record.body
    if ($b.Length -gt 1200) { $b = $b.Substring(0, 1200) + ' ...[truncated]' }
    "{0} {1,-6} {2,-42} -> {3} in {4} ms`n    {5}" -f $Record.at_utc, $Record.method, $Record.path, $Record.status, $Record.ms, $b
}

function Save-Record {
    param($Record, [Parameter(Mandatory)][string]$File)
    $line = $Record | ConvertTo-Json -Compress -Depth 4
    Add-Content -LiteralPath $File -Value $line -Encoding utf8
}

function Get-BackendPid {
    (Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty OwningProcess)
}

function Get-CarlaListeners {
    Get-NetTCPConnection -LocalPort 2000, 2001, 2002 -State Listen -ErrorAction SilentlyContinue |
        Select-Object LocalPort, OwningProcess | Sort-Object LocalPort
}

function Get-HealthSummary {
    param($Record)
    if (-not $Record -or -not $Record.body) { return $null }
    try { $j = $Record.body | ConvertFrom-Json } catch { return $null }
    $c = $j.carla
    $shared = $null; $usable = $null
    if ($c -and $c.shared_client) {
        $shared = $c.shared_client
        $usable = $shared.usable
    }
    [pscustomobject]@{
        at_utc            = $Record.at_utc
        ms                = $Record.ms
        status            = $Record.status
        ok                = $j.ok
        connected         = $c.connected
        backend_pid_field = $j.backend_pid
        carla_error       = $c.error
        shared_usable     = $usable
        shared_world_ok   = $(if ($shared) { $shared.world_ok } else { $null })
        shared_handshake  = $(if ($shared) { $shared.handshake_ok } else { $null })
        contradiction     = $(if ($null -ne $usable -and $null -ne $c.connected) {
                [bool](($c.connected -eq $false) -and ($usable -eq $true))
            } else { $null })
    }
}
