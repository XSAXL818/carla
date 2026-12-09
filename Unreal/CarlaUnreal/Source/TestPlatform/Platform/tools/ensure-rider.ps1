# ensure-rider.ps1 - make sure the Rider IDE MCP endpoint is up and bound to
# the CarlaUnreal project, then report the verdict in one machine-readable line.
#
# Why this exists: the Rider MCP server (127.0.0.1:64705/stream) is the build
# channel for this project, but it only answers for the solution Rider currently
# has open. A port probe alone is not enough: the endpoint can be listening while
# Rider sits on a different project, and the build would then target the wrong
# tree. So this launcher
#
#   1. reads the endpoint and the project header from the local MCP config, so
#      the config stays the single source of truth and nothing is hard-coded
#      twice,
#   2. probes the port and reports which process owns it,
#   3. starts Rider on CarlaUnreal only when nothing is listening,
#   4. polls until the MCP handshake succeeds *and* get_run_configurations
#      lists a configuration named CarlaUnreal - that is the proof the IDE is
#      on this project.
#
# It is idempotent: with Rider already up it prints RIDER_READY and touches no
# process at all.
#
# Output contract (stdout, one line each):
#   RIDER_READY endpoint=... config=... elapsed=...s owner=...
#   RIDER_UNAVAILABLE reason=...
#
# Exit codes: 0 ready, 2 config problem, 3 Rider binary problem,
#             4 handshake/timeout problem, 5 Rider up but not on this project.
#
# Windows PowerShell 5.1 compatible on purpose: this file is run with
# powershell.exe, not pwsh.
[CmdletBinding()]
param(
    # Directory that holds CarlaUnreal.uproject. A .uproject file path is
    # accepted too; the directory is then taken from it.
    [string]$ProjectPath = '',
    # How long to wait for Rider to come up and serve the handshake.
    [int]$TimeoutSec = 180,
    # Rider binary used when the endpoint is not listening yet. When this
    # path does not exist the known install locations are probed instead - the
    # folder name on this machine carries a space ('JetBrains Rider').
    [string]$RiderExe = 'C:\SoftWare\JetBrains\Rider\bin\rider64.exe',
    # Local MCP config the endpoint and the project header are read from.
    [string]$McpConfigPath = 'C:\Users\LoongTory\.minimax\mcp.json',
    # The run configuration that proves Rider is on this project.
    [string]$ExpectedConfiguration = 'CarlaUnreal',
    # Diagnose only: never start Rider. Use while another tool owns the IDE.
    [switch]$NoLaunch
)

$ErrorActionPreference = 'Continue'

# The project path is *derived* from where this script lives instead of being
# written as a machine-literal path, so a copy of the tree on another drive
# resolves to itself. tools/ -> Platform/ -> TestPlatform/ -> Source/ ->
# CarlaUnreal/ is four levels up from this file.
if ([string]::IsNullOrWhiteSpace($ProjectPath)) {
    $ProjectPath = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..')).Path
}

function Write-Note {
    param([string]$Message)
    Write-Host $Message
}

function Stop-With {
    param([string]$Reason, [int]$Code)
    Write-Output ('RIDER_UNAVAILABLE reason=' + $Reason)
    exit $Code
}

# --- step A: endpoint + project header come from the MCP config -------------
if (-not (Test-Path -LiteralPath $McpConfigPath)) {
    Stop-With ('mcp_config_missing path=' + $McpConfigPath) 2
}
try {
    $mcpConfig = Get-Content -LiteralPath $McpConfigPath -Raw | ConvertFrom-Json
} catch {
    Stop-With ('mcp_config_unreadable error=' + $_.Exception.Message) 2
}
$server = $null
if ($mcpConfig -and $mcpConfig.mcpServers) {
    $server = $mcpConfig.mcpServers.rider
}
if (-not $server -or -not $server.url) {
    Stop-With 'mcp_config_has_no_rider_entry' 2
}
$endpoint = [string]$server.url
$projectHeader = ''
if ($server.headers -and $server.headers.IJ_MCP_SERVER_PROJECT_PATH) {
    $projectHeader = [string]$server.headers.IJ_MCP_SERVER_PROJECT_PATH
}
$endpointUri = New-Object System.Uri($endpoint)
$endpointHost = $endpointUri.Host
$endpointPort = $endpointUri.Port
$endpointPath = $endpointUri.AbsolutePath
if (-not $endpointPath) { $endpointPath = '/' }

# --- the project Rider has to be on -----------------------------------------
$projectDir = $null
if (Test-Path -LiteralPath $ProjectPath -PathType Container) {
    $projectDir = (Resolve-Path -LiteralPath $ProjectPath).Path
} elseif (Test-Path -LiteralPath $ProjectPath -PathType Leaf) {
    $projectDir = Split-Path -Parent (Resolve-Path -LiteralPath $ProjectPath).Path
}
if (-not $projectDir) {
    Stop-With ('project_path_missing path=' + $ProjectPath) 2
}
$uproject = Get-ChildItem -LiteralPath $projectDir -Filter '*.uproject' -File -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $uproject) {
    Stop-With ('uproject_missing dir=' + $projectDir) 2
}
# The header travels with every MCP call and binds the session to a project
# directory. The config wins over the -ProjectPath default, but a mismatch is
# reported: the handshake would then be answered for the other project.
if (-not $projectHeader) {
    $projectHeader = $projectDir
} else {
    $headerDir = $projectHeader
    if (Test-Path -LiteralPath $headerDir -PathType Leaf) {
        $headerDir = Split-Path -Parent $headerDir
    }
    if (Test-Path -LiteralPath $headerDir -PathType Container) {
        $headerDir = (Resolve-Path -LiteralPath $headerDir).Path
        if ($headerDir -ne $projectDir) {
            Write-Note ('NOTE: config header project differs from -ProjectPath: ' + $headerDir + ' vs ' + $projectDir)
        }
    }
}

# --- step B: is the endpoint listening, and who owns it? --------------------
function Get-PortOwner {
    param([int]$Port)
    $conn = Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $conn) { return $null }
    $ownerPid = [int]$conn.OwningProcess
    $ownerName = 'unknown'
    $proc = Get-CimInstance Win32_Process -Filter ('ProcessId=' + $ownerPid) -ErrorAction SilentlyContinue
    if ($proc) { $ownerName = [string]$proc.Name }
    return @{ Pid = $ownerPid; Name = $ownerName }
}

# --- MCP over streamable HTTP ----------------------------------------------
# HttpWebRequest is used instead of Invoke-WebRequest because the streamable
# transport needs an explicit Accept list ('application/json, text/event-stream'),
# and Accept is a restricted header for the .NET Framework request object that
# Invoke-WebRequest 5.1 drives.
function Invoke-McpCall {
    param(
        [string]$Url,
        $Body,
        [hashtable]$Headers,
        [string]$SessionId = ''
    )
    $payload = ($Body | ConvertTo-Json -Depth 16 -Compress)
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($payload)
    $request = [System.Net.HttpWebRequest]::Create($Url)
    $request.Method = 'POST'
    $request.ContentType = 'application/json'
    $request.Accept = 'application/json, text/event-stream'
    $request.Timeout = 20000
    $request.ReadWriteTimeout = 20000
    foreach ($key in $Headers.Keys) {
        if ($key -eq 'Accept') { continue }
        $request.Headers.Add($key, [string]$Headers[$key])
    }
    if ($SessionId) {
        $request.Headers.Add('mcp-session-id', $SessionId)
    }
    $request.ContentLength = $bytes.Length
    try {
        $stream = $request.GetRequestStream()
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Close()
    } catch {
        return @{ Ok = $false; Text = $_.Exception.Message; SessionId = $SessionId }
    }
    $response = $null
    try {
        $response = $request.GetResponse()
    } catch {
        return @{ Ok = $false; Text = $_.Exception.Message; SessionId = $SessionId }
    }
    $newSession = $SessionId
    try {
        $raw = $response.Headers['mcp-session-id']
        if ($raw) {
            if ($raw -is [array]) { $raw = $raw[0] }
            $newSession = [string]$raw
        }
    } catch { }
    $text = ''
    try {
        # Read raw bytes, not characters: a StreamReader over a byte buffer
        # mangles the JSON body (each byte is widened to a char and back),
        # and the result no longer parses. A body with a Content-Length is
        # read to that exact length; a streamed body (no Content-Length, the
        # SSE variant of this transport) is read until the deadline.
        $bodyStream = $response.GetResponseStream()
        $memory = New-Object System.IO.MemoryStream
        $buffer = New-Object byte[] 8192
        $expected = [int]$response.ContentLength
        $total = 0
        $deadline = (Get-Date).AddSeconds(20)
        while ($true) {
            if ($expected -gt 0 -and $total -ge $expected) { break }
            if ((Get-Date) -ge $deadline) { break }
            $read = $bodyStream.Read($buffer, 0, $buffer.Length)
            if ($read -le 0) { break }
            $memory.Write($buffer, 0, $read)
            $total += $read
        }
        $text = [System.Text.Encoding]::UTF8.GetString($memory.ToArray())
        $memory.Close()
        $bodyStream.Close()
    } catch {
        return @{ Ok = $false; Text = $_.Exception.Message; SessionId = $newSession }
    }
    $response.Close()
    if (-not $text.Trim()) {
        return @{ Ok = $true; Text = ''; SessionId = $newSession }
    }
    # A streamable-HTTP server may answer as SSE: the JSON-RPC frame is the
    # last data: line in that case.
    if ($text -match 'data:') {
        $frames = @($text -split '\r?\n' | Where-Object { $_ -like 'data:*' })
        if ($frames.Count -gt 0) {
            $text = ([string]$frames[$frames.Count - 1]) -replace '^data:\s*', ''
        }
    }
    try {
        $parsed = $text | ConvertFrom-Json
    } catch {
        return @{ Ok = $false; Text = ('unparsable_response: ' + $text); SessionId = $newSession }
    }
    if ($parsed.error) {
        return @{ Ok = $false; Text = ('rpc_error: ' + [string]$parsed.error.message); SessionId = $newSession }
    }
    return @{ Ok = $true; Text = $text; SessionId = $newSession }
}

function Get-RunConfigurationNames {
    param([string]$Text)
    $names = @()
    if (-not $Text) { return $names }
    try {
        $parsed = $Text | ConvertFrom-Json
    } catch {
        return $names
    }
    $configs = $null
    if ($parsed.result -and $parsed.result.structuredContent) {
        $configs = $parsed.result.structuredContent.configurations
    }
    if (-not $configs -and $parsed.result -and $parsed.result.content) {
        $block = @($parsed.result.content) | Select-Object -First 1
        if ($block -and $block.text) {
            try {
                $inner = $block.text | ConvertFrom-Json
                if ($inner.configurations) { $configs = $inner.configurations }
            } catch { }
        }
    }
    foreach ($config in @($configs)) {
        if ($config -and $config.name) { $names += [string]$config.name }
    }
    return $names
}

$mcpHeaders = @{ 'Accept' = 'application/json, text/event-stream' }
if ($projectHeader) { $mcpHeaders['IJ_MCP_SERVER_PROJECT_PATH'] = $projectHeader }

# --- step C: start Rider only when nothing is listening ---------------------
# The Rider install path is not a constant on this machine (the folder name
# carries a space), so the given -RiderExe is used when it exists and the
# known install locations are probed otherwise. The path that was actually
# used is reported, so a wrong guess shows up in the log instead of silently
# producing a Rider that is not there.
function Resolve-RiderExecutable {
    param([string]$Preferred)
    $candidates = @()
    if ($Preferred) { $candidates += $Preferred }
    $candidates += @(
        'C:\SoftWare\JetBrains Rider\bin\rider64.exe',
        'C:\SoftWare\JetBrains\Rider\bin\rider64.exe',
        'C:\Program Files\JetBrains\Rider\bin\rider64.exe',
        'C:\Program Files\JetBrains\Rider Community Edition\bin\rider64.exe'
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
    }
    # Toolbox-style installs keep the build under apps/<product>/<build>/bin.
    $toolbox = 'C:\Users\LoongTory\AppData\Local\JetBrains\Toolbox\apps'
    if (Test-Path -LiteralPath $toolbox -PathType Container) {
        $found = Get-ChildItem -LiteralPath $toolbox -Recurse -Filter 'rider64.exe' -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($found) { return $found.FullName }
    }
    return $null
}

$owner = Get-PortOwner -Port $endpointPort
$launched = $false
$riderResolved = $null
if ($owner) {
    Write-Note ('rider endpoint already listening: ' + $endpointHost + ':' + $endpointPort + ' owner=' + $owner.Name + ' pid=' + $owner.Pid)
} elseif ($NoLaunch) {
    Write-Note ('-NoLaunch: endpoint ' + $endpointHost + ':' + $endpointPort + ' is not listening')
} else {
    $riderResolved = Resolve-RiderExecutable -Preferred $RiderExe
    if (-not $riderResolved) {
        Stop-With ('rider_exe_missing path=' + $RiderExe) 3
    }
    Write-Note ('starting Rider on ' + $uproject.FullName + ' (exe=' + $riderResolved + ')')
    Start-Process -FilePath $riderResolved -ArgumentList $uproject.FullName | Out-Null
    $launched = $true
}

# --- step D: wait for the handshake and for the CarlaUnreal configuration -----
$startedAt = Get-Date
$deadline = $startedAt.AddSeconds($TimeoutSec)
$ready = $false
$lastReason = 'timeout'
while ((Get-Date) -lt $deadline) {
    $owner = Get-PortOwner -Port $endpointPort
    if (-not $owner) {
        $lastReason = 'port_not_listening port=' + $endpointPort
        Start-Sleep -Seconds 2
        continue
    }
    $init = Invoke-McpCall -Url $endpoint -Headers $mcpHeaders -Body @{
        jsonrpc = '2.0'
        id = 1
        method = 'initialize'
        params = @{
            protocolVersion = '2025-06-18'
            capabilities = @{}
            clientInfo = @{ name = 'ensure-rider'; version = '1.0' }
        }
    }
    if (-not $init.Ok) {
        $lastReason = 'handshake_failed initialize: ' + $init.Text
        Start-Sleep -Seconds 2
        continue
    }
    $session = $init.SessionId
    $notified = Invoke-McpCall -Url $endpoint -Headers $mcpHeaders -SessionId $session -Body @{
        jsonrpc = '2.0'
        method = 'notifications/initialized'
    }
    if (-not $notified.Ok) {
        $lastReason = 'handshake_failed notifications/initialized: ' + $notified.Text
        Start-Sleep -Seconds 2
        continue
    }
    $call = Invoke-McpCall -Url $endpoint -Headers $mcpHeaders -SessionId $session -Body @{
        jsonrpc = '2.0'
        id = 2
        method = 'tools/call'
        params = @{ name = 'get_run_configurations'; arguments = @{} }
    }
    if (-not $call.Ok) {
        $lastReason = 'handshake_failed tools/call: ' + $call.Text
        Start-Sleep -Seconds 2
        continue
    }
    $names = Get-RunConfigurationNames -Text $call.Text
    $lastNames = ($names -join ',')
    if ($names -contains $ExpectedConfiguration) {
        $ready = $true
        break
    }
    $lastReason = 'no_carlaunreal_configuration configurations=' + $lastNames
    Start-Sleep -Seconds 2
}

$elapsed = [Math]::Round(((Get-Date) - $startedAt).TotalSeconds, 1)
if ($ready) {
    $ownerText = 'unknown'
    if ($owner) { $ownerText = $owner.Name + '(pid=' + $owner.Pid + ')' }
    Write-Output ('RIDER_READY endpoint=' + $endpoint + ' config=' + $ExpectedConfiguration + ' elapsed=' + $elapsed + 's owner=' + $ownerText + ' launched=' + $launched)
    exit 0
}
if ($lastReason -like 'no_carlaunreal_configuration*') {
    Stop-With $lastReason 5
}
Stop-With $lastReason 4
