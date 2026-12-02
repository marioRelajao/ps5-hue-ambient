<#
.SYNOPSIS
  Pairs ps5-hue-ambient with a Hue bridge and writes config.ini (Windows, no Node needed).

.DESCRIPTION
  Same job as tools/pair.mjs, using only what ships with Windows 10/11
  (Windows PowerShell 5.1 or PowerShell 7):
    1. Finds the bridge (-Bridge, or the Hue discovery service).
    2. Records the SHA-256 fingerprint of its certificate. The payload refuses a
       bridge whose certificate differs, so nothing else can pose as it.
    3. Asks you to press the link button, then creates an application key and
       the entertainment client key (the DTLS pre-shared key).
    4. Lists the entertainment areas, lets you pick one, and saves its id and
       every channel's position.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\pair.ps1 -Bridge 192.168.1.50

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\pair.ps1      # discover the bridge
#>
param(
    [string]$Bridge,                 # ip or ip:port
    [string]$Out = "config.ini",
    [string]$Area,                   # area name or id, to skip the question
    [string]$AppKey,                 # reuse an existing pairing ...
    [string]$ClientKey,              # ... together with its client key
    [switch]$Yes                     # take the first area without asking
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
$Inv = [Globalization.CultureInfo]::InvariantCulture

if (-not ("HueHttp2" -as [type])) {
    Add-Type -IgnoreWarnings -TypeDefinition @"
using System;
using System.IO;
using System.Net;
using System.Net.Security;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;

public static class HueHttp2
{
    static string Hash(byte[] der)
    {
        using (SHA256 sha = SHA256.Create())
            return BitConverter.ToString(sha.ComputeHash(der)).Replace("-", ":");
    }

    // SHA-256 of the bridge's certificate (DER), as AA:BB:...
    public static string Fingerprint(string host, int port)
    {
        using (TcpClient tcp = new TcpClient())
        {
            IAsyncResult ar = tcp.BeginConnect(host, port, null, null);
            if (!ar.AsyncWaitHandle.WaitOne(8000))
                throw new Exception("no answer from " + host + ":" + port);
            tcp.EndConnect(ar);
            using (SslStream ssl = new SslStream(tcp.GetStream(), false, (s, c, ch, e) => true))
            {
                ssl.AuthenticateAsClient(host, null, System.Security.Authentication.SslProtocols.Tls12, false);
                return Hash(ssl.RemoteCertificate.GetRawCertData());
            }
        }
    }

    // HTTPS request that only talks to a bridge whose certificate matches pin.
    public static string Request(string method, string url, string appKey, string body,
                                 string pin, out int status)
    {
        HttpWebRequest req = (HttpWebRequest)WebRequest.Create(url);
        req.Method = method;
        req.Timeout = 8000;
        req.ReadWriteTimeout = 8000;
        req.KeepAlive = false;
        req.Accept = "application/json";
        req.ServerCertificateValidationCallback =
            (s, c, ch, e) => c != null && Hash(c.GetRawCertData()) == pin;
        // PowerShell passes $null as "" to string arguments: treat both as "none".
        if (!string.IsNullOrEmpty(appKey)) req.Headers["hue-application-key"] = appKey;
        if (!string.IsNullOrEmpty(body))
        {
            byte[] b = Encoding.UTF8.GetBytes(body);
            req.ContentType = "application/json";
            req.ContentLength = b.Length;
            using (Stream s = req.GetRequestStream()) s.Write(b, 0, b.Length);
        }
        HttpWebResponse resp;
        try { resp = (HttpWebResponse)req.GetResponse(); }
        catch (WebException ex)
        {
            resp = ex.Response as HttpWebResponse;
            if (resp == null) throw;
        }
        using (resp)
        using (StreamReader r = new StreamReader(resp.GetResponseStream(), Encoding.UTF8))
        {
            status = (int)resp.StatusCode;
            return r.ReadToEnd();
        }
    }
}
"@
}

function Invoke-Bridge([string]$Method, [string]$Path, $Body, [string]$Key) {
    $status = 0
    $json = $null
    if ($null -ne $Body) { $json = $Body | ConvertTo-Json -Compress }
    $url = "https://$($script:Host_):$($script:Port)$Path"
    $text = [HueHttp2]::Request($Method, $url, $Key, $json, $script:Pin, [ref]$status)
    try { return ,($text | ConvertFrom-Json) }
    catch { throw "HTTP $status with a non-JSON answer on $Path" }
}

function Get-AreaName($a) {
    if ($a.metadata -and $a.metadata.name) { return $a.metadata.name }
    if ($a.name) { return $a.name }
    return $a.id
}

function Format-Num($v) { return ([double]$v).ToString("0.000", $Inv) }

try {
    # ---- 1. find the bridge ----
    if ($Bridge) {
        $parts = $Bridge.Trim().Split(":")
        $script:Host_ = $parts[0]
        $script:Port = if ($parts.Count -gt 1 -and $parts[1]) { [int]$parts[1] } else { 443 }
    } else {
        Write-Host "Looking for bridges through discovery.meethue.com ..."
        try { $raw = Invoke-RestMethod -Uri "https://discovery.meethue.com/" -TimeoutSec 10 }
        catch { throw "discovery failed ($($_.Exception.Message)); pass -Bridge <ip> (Hue app > Settings > Bridges)" }
        # Windows PowerShell 5.1 returns a JSON array as one nested Object[]:
        # flatten it, keep entries with an address, and drop duplicates.
        $found = @(@($raw) | ForEach-Object { $_ } | Where-Object { $_ -and $_.internalipaddress } |
                   Sort-Object -Property internalipaddress -Unique)
        if ($found.Count -eq 0) { throw "no bridge found; pass -Bridge <ip> (Hue app > Settings > Bridges)" }
        $pick = $found[0]
        if ($found.Count -gt 1) {
            for ($i = 0; $i -lt $found.Count; $i++) { Write-Host "  [$($i + 1)] $($found[$i].internalipaddress) ($($found[$i].id))" }
            $n = [int](Read-Host "Which bridge? [1-$($found.Count)]")
            $pick = $found[[Math]::Max(1, [Math]::Min($found.Count, $n)) - 1]
        }
        $script:Host_ = [string](@($pick.internalipaddress)[0])
        $p = @($pick.port)[0]
        $script:Port = if ($p) { [int]$p } else { 443 }
    }
    Write-Host "Bridge: $($script:Host_)$(if ($script:Port -ne 443) { ":$($script:Port)" })"

    # ---- 2. certificate pin ----
    $script:Pin = [HueHttp2]::Fingerprint($script:Host_, $script:Port)
    Write-Host "Certificate SHA-256: $($script:Pin)"

    # ---- 3. pairing ----
    if (-not $AppKey -or -not $ClientKey) {
        Write-Host ""
        Write-Host "Press the round link button on top of the Hue bridge now (you have 60 seconds)."
        $deadline = (Get-Date).AddSeconds(60)
        $waiting = $false
        while ($true) {
            if ((Get-Date) -gt $deadline) { throw "the link button was not pressed in time" }
            $res = Invoke-Bridge "POST" "/api" @{ devicetype = "ps5-hue-ambient#ps5"; generateclientkey = $true } $null
            $item = @($res)[0]
            if ($item.success -and $item.success.username -and $item.success.clientkey) {
                $AppKey = $item.success.username
                $ClientKey = $item.success.clientkey
                if ($waiting) { Write-Host "" }
                Write-Host "Paired."
                break
            }
            if (-not $item.error -or $item.error.type -ne 101) {
                throw "pairing refused: $(if ($item.error) { $item.error.description } else { $res | ConvertTo-Json -Compress })"
            }
            if (-not $waiting) { Write-Host -NoNewline "Waiting for the button"; $waiting = $true }
            Write-Host -NoNewline "."
            Start-Sleep -Seconds 2
        }
    } else {
        Write-Host "Using the application key and client key given on the command line."
    }
    if ($ClientKey -notmatch '^[0-9a-fA-F]{32}$') { throw "the client key must be 32 hex digits (the bridge's 'clientkey')" }

    # ---- 4. entertainment area ----
    $res = Invoke-Bridge "GET" "/clip/v2/resource/entertainment_configuration" $null $AppKey
    if ($res.errors -and @($res.errors).Count -gt 0) { throw (@($res.errors) | ForEach-Object { $_.description }) -join "; " }
    $areas = @($res.data)
    if ($areas.Count -eq 0) {
        throw "this bridge has no entertainment area. Create one in the Hue app (Settings > Entertainment areas > TV), then run this again."
    }
    if ($Area) {
        $chosen = $areas | Where-Object { $_.id -eq $Area -or (Get-AreaName $_) -eq $Area } | Select-Object -First 1
        if (-not $chosen) { throw "no entertainment area named or with id '$Area'" }
    } elseif ($areas.Count -eq 1 -or $Yes) {
        $chosen = $areas[0]
    } else {
        Write-Host ""
        Write-Host "Entertainment areas:"
        for ($i = 0; $i -lt $areas.Count; $i++) {
            Write-Host "  [$($i + 1)] $(Get-AreaName $areas[$i]) ($($areas[$i].configuration_type), $(@($areas[$i].channels).Count) channels)"
        }
        $n = [int](Read-Host "Which one? [1-$($areas.Count)]")
        $chosen = $areas[[Math]::Max(1, [Math]::Min($areas.Count, $n)) - 1]
    }
    $channels = @($chosen.channels)
    if ($channels.Count -eq 0) { throw "area '$(Get-AreaName $chosen)' has no channels" }
    if ($channels.Count -gt 20) { throw "an entertainment area streams at most 20 channels" }

    # ---- config.ini ----
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add("# ps5-hue-ambient configuration, written by tools/pair.ps1")
    $lines.Add("# on $((Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ', $Inv)) for area `"$(Get-AreaName $chosen)`".")
    $lines.Add("# Copy to /data/hue-ambient/config.ini on the PS5.")
    $lines.Add("")
    $lines.Add("# --- bridge (keep private: the keys control your lights) ---")
    $lines.Add("bridge_ip = $($script:Host_)")
    if ($script:Port -ne 443) { $lines.Add("rest_port = $($script:Port)") }
    $lines.Add("app_key = $AppKey")
    $lines.Add("client_key = $ClientKey")
    $lines.Add("area_id = $($chosen.id)")
    $lines.Add("bridge_cert_sha256 = $($script:Pin)")
    $lines.Add("")
    $lines.Add("# --- channels: x (left -1 .. right 1), y (back -1 .. front 1), z (floor -1 .. ceiling 1) ---")
    $lines.Add("# Each light follows the part of the picture at its x and z. To choose a")
    $lines.Add("# screen box yourself: zone.<id> = left top right bottom   (0..1, e.g. 0 0 0.3 1)")
    foreach ($c in $channels) {
        $p = $c.position
        $x = if ($p) { $p.x } else { 0 }; $y = if ($p) { $p.y } else { 0 }; $z = if ($p) { $p.z } else { 0 }
        $lines.Add("channel.$($c.channel_id) = $(Format-Num $x) $(Format-Num $y) $(Format-Num $z)    # $(@($c.members).Count) light(s)")
    }
    $lines.Add("")
    $lines.Add("# --- look (defaults shown) ---")
    $lines.Add("# brightness = 1.0       # 0..1")
    $lines.Add("# min_brightness = 0.0   # keep a glow in dark scenes, 0..1")
    $lines.Add("# saturation = 1.2       # 1 = as on screen")
    $lines.Add("# gamma = 1.0")
    $lines.Add("# smoothing_ms = 120     # higher = calmer, lower = snappier")
    $lines.Add("# zone_size = 0.35       # size of each light's screen box")
    $lines.Add("# vertical_axis = z      # z: height picks the screen row; y: front/back does")
    $lines.Add("# letterbox = 1          # ignore black bars")
    $lines.Add("")
    $lines.Add("# --- capture and timing (defaults shown) ---")
    $lines.Add("# sample_hz = 12         # pictures decoded per second")
    $lines.Add("# stream_hz = 50         # packets per second to the bridge")
    $lines.Add("# capture_bitrate = 10000000")
    $lines.Add("# decode_threads = 1")
    $lines.Add("# hfr_off = 1            # turn 120 Hz Output off while running (needed for capture)")
    $lines.Add("# idle_timeout_s = 15    # no new pictures this long: release the lights")
    $lines.Add("# area_check_s = 30      # how often to check the area is still ours")
    $lines.Add("")

    # UTF-8 without BOM, LF line endings.
    $outPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
    [IO.File]::WriteAllText($outPath, ($lines -join "`n"), (New-Object Text.UTF8Encoding $false))

    Write-Host ""
    Write-Host "Wrote $outPath for area `"$(Get-AreaName $chosen)`" ($($channels.Count) channel(s))."
    Write-Host "Copy it to the console (use curl.exe, not curl, in PowerShell):"
    Write-Host "  curl.exe --ftp-create-dirs -T `"$outPath`" ftp://<ps5-ip>:2121/data/hue-ambient/config.ini"
} catch {
    Write-Host ""
    Write-Host "Error: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
