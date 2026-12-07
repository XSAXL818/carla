# A delaying proxy in front of the backend.
#   -GateDelaySeconds  : /maps and /health are held back, so the panel opens
#                        its config page (and asks for its default preview)
#                        later than the module issues its first poll.
#   -DelaySeconds      : /sessions/current is held back, so the poll that was
#                        taken BEFORE the preview request arrives AFTER it --
#                        the exact interleaving of the gate race.
param([int]$ListenPort = 8766, [int]$TargetPort = 8765, [double]$DelaySeconds = 12.0, [double]$GateDelaySeconds = 8.0)

$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $ListenPort)
$listener.Start()
"delay proxy on $ListenPort -> $TargetPort (/sessions/current +$DelaySeconds s, gate +$GateDelaySeconds s)"

$client = New-Object System.Net.Http.HttpClient
$client.Timeout = [TimeSpan]::FromSeconds(300)

function Read-Exact([System.IO.Stream]$s, [int]$n) {
    $out = New-Object byte[] $n
    $got = 0
    while ($got -lt $n) {
        $r = $s.Read($out, $got, $n - $got)
        if ($r -le 0) { break }
        $got += $r
    }
    return $out[0..([Math]::Max($got - 1, 0))]
}

while ($true) {
    $conn = $listener.AcceptTcpClient()
    try {
        $stream = $conn.GetStream()
        $ms = New-Object System.IO.MemoryStream
        $buf = New-Object byte[] 8192
        $headEnd = -1
        while ($headEnd -lt 0) {
            $n = $stream.Read($buf, 0, $buf.Length)
            if ($n -le 0) { break }
            $ms.Write($buf, 0, $n)
            $text = [System.Text.Encoding]::ASCII.GetString($ms.ToArray())
            $headEnd = $text.IndexOf("`r`n`r`n")
        }
        if ($headEnd -lt 0) { $conn.Close(); continue }
        $raw = [System.Text.Encoding]::ASCII.GetString($ms.ToArray())
        $lines = $raw.Substring(0, $headEnd) -split "`r`n"
        $parts = $lines[0].Split(" ")
        $method = $parts[0]; $path = $parts[1]
        $headers = @{}
        for ($i = 1; $i -lt $lines.Length; $i++) {
            if ($lines[$i] -match "^([^:]+):\s*(.*)$") { $headers[$Matches[1].ToLower()] = $Matches[2] }
        }
        $clen = 0
        if ($headers.ContainsKey("content-length")) { $clen = [int]$headers["content-length"] }
        $body = ""
        if ($clen -gt 0) {
            $body = $raw.Substring($headEnd + 4)
            while ($body.Length -lt $clen) {
                $more = [System.Text.Encoding]::ASCII.GetString((Read-Exact $stream 8192))
                if (-not $more) { break }
                $body += $more
            }
            $body = $body.Substring(0, [Math]::Min($body.Length, $clen))
        }
        $req = New-Object System.Net.Http.HttpRequestMessage
        $req.Method = New-Object System.Net.Http.HttpMethod($method)
        $req.RequestUri = "http://127.0.0.1:$TargetPort$path"
        foreach ($k in $headers.Keys) {
            if ($k -notin @("host","content-length","connection","accept-encoding","transfer-encoding","expect","te","trailer","upgrade")) {
                [void]$req.Headers.TryAddWithoutValidation($k, $headers[$k])
            }
        }
        if ($clen -gt 0) {
            $req.Content = New-Object System.Net.Http.StringContent($body, [System.Text.Encoding]::UTF8)
            $req.Content.Headers.ContentType = $null
        }
        $resp = $client.SendAsync($req).GetAwaiter().GetResult()
        $data = $resp.Content.ReadAsByteArrayAsync().GetAwaiter().GetResult()
        $clean = $path.Split("?")[0]
        if ($clean.EndsWith("/sessions/current")) {
            Start-Sleep -Milliseconds ([int]($DelaySeconds * 1000))
        } elseif ($clean.EndsWith("/maps") -or $clean.EndsWith("/health")) {
            Start-Sleep -Milliseconds ([int]($GateDelaySeconds * 1000))
        }
        $head = "HTTP/1.1 $([int]$resp.StatusCode) $($resp.ReasonPhrase)`r`nContent-Length: $($data.Length)`r`nConnection: close`r`n`r`n"
        $hb = [System.Text.Encoding]::ASCII.GetBytes($head)
        $stream.Write($hb, 0, $hb.Length)
        $stream.Write($data, 0, $data.Length)
        $stream.Flush()
    } catch {
        "proxy error: $($_.Exception.Message)"
    } finally {
        try { $conn.Close() } catch { }
    }
}