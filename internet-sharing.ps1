<#
  Starts Llama Share as a host with publicly reachable signaling via a Cloudflare Quick Tunnel.
  No Cloudflare account needed. The address is valid as long as this window is open.
#>
param(
    [int]$Port = 8791,
    [switch]$NoApp   # service and tunnel only, for tests
)
$ErrorActionPreference = 'Stop'
$dist = Join-Path $PSScriptRoot 'dist'
$tools = Join-Path $PSScriptRoot 'tools'
$cloudflared = Join-Path $tools 'cloudflared.exe'

if (-not (Test-Path $cloudflared)) {
    Write-Host 'Downloading cloudflared from Cloudflare ...'
    New-Item -ItemType Directory -Force $tools | Out-Null
    $temp = "$cloudflared.new.exe"
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -UseBasicParsing -OutFile $temp 'https://github.com/cloudflare/cloudflared/releases/latest/download/cloudflared-windows-amd64.exe'
    $signature = Get-AuthenticodeSignature $temp
    if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'O="?Cloudflare') {
        Remove-Item $temp
        throw "cloudflared does not have a valid Cloudflare signature ($($signature.Status))."
    }
    Move-Item $temp $cloudflared
}

$log = Join-Path $env:TEMP "llamashare-tunnel-$PID.log"
$signaling = $null; $tunnel = $null
try {
    $api = @(Resolve-DnsName 'api.trycloudflare.com' -Type A -DnsOnly -ErrorAction SilentlyContinue | ForEach-Object IPAddress)
    if ($api -contains '0.0.0.0') {
        throw 'A DNS filter on your network (e.g. Pi-hole or AdGuard) is blocking api.trycloudflare.com. Please allow trycloudflare.com including subdomains there and start again.'
    }
    # Same console window: closing it also ends the service and tunnel.
    $signaling = Start-Process "$dist\llamashare-signaling.exe" "--port $Port" -NoNewWindow -PassThru
    Start-Sleep 1
    if ($signaling.HasExited) { throw "The signaling service does not start. Is port $Port in use?" }
    $tunnel = Start-Process $cloudflared "tunnel --no-autoupdate --url http://127.0.0.1:$Port" -NoNewWindow -PassThru -RedirectStandardError $log

    Write-Host 'Waiting for the tunnel ...'
    $name = $null; $ready = $false; $good = 0
    $deadline = (Get-Date).AddSeconds(120)
    $server = Resolve-DnsName 'trycloudflare.com' -Type NS -DnsOnly -ErrorAction SilentlyContinue | Where-Object NameHost | Select-Object -First 1 -ExpandProperty NameHost
    if (-not $server) { $server = '1.1.1.1' }
    while (-not $ready -and (Get-Date) -lt $deadline) {
        Start-Sleep 1
        if ($tunnel.HasExited) { break }
        $text = [string](Get-Content $log -Raw -ErrorAction SilentlyContinue)
        if ($text -match 'https://([a-z0-9]+(?:-[a-z0-9]+)+\.trycloudflare\.com)') { $name = $Matches[1] }
        # Ask Cloudflare's own name server: others would remember a premature query as "does not exist".
        if ($name -and $text -match 'Registered tunnel connection') {
            $found = [bool](Resolve-DnsName $name -Server $server -Type A -DnsOnly -ErrorAction SilentlyContinue)
            # Through the tunnel without DNS: 502 comes from our own service, 530 means the tunnel is not known yet.
            $code = [int](& curl.exe -s -o NUL -w '%{http_code}' --max-time 4 --connect-to "${name}:443:trycloudflare.com:443" "https://$name/")
            # A new tunnel comes and goes for a while, so it has to work several times in a row.
            if ($found -and $code -gt 0 -and $code -lt 520) { $good++ } else { $good = 0 }
            $ready = $good -ge 5
        }
    }
    if (-not $ready) {
        Get-Content $log -Tail 8 -ErrorAction SilentlyContinue | Write-Host
        throw 'The Cloudflare tunnel could not be established.'
    }
    $url = "wss://$name"
    Write-Host "Signaling is publicly reachable: $url"
    if ($NoApp) {
        Wait-Process -Id $tunnel.Id
    } else {
        Write-Host 'Keep this window open. It ends together with Llama Share.'
        Start-Process "$dist\LlamaShare.exe" "--host --signaling $url" -Wait
    }
} catch {
    Write-Host "Error: $($_.Exception.Message)" -ForegroundColor Red
    if (-not $NoApp) { Read-Host 'Press Enter to close' }
    exit 1
} finally {
    foreach ($p in $tunnel, $signaling) { if ($p -and -not $p.HasExited) { $p.Kill(); [void]$p.WaitForExit(3000) } }
    Remove-Item $log -ErrorAction SilentlyContinue
}
