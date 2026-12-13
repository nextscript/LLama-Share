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
    $name = $null; $ready = $false
    $deadline = (Get-Date).AddSeconds(60)
    while (-not $ready -and (Get-Date) -lt $deadline) {
        Start-Sleep 1
        if ($tunnel.HasExited) { break }
        $text = [string](Get-Content $log -Raw -ErrorAction SilentlyContinue)
        if ($text -match 'https://([a-z0-9]+(?:-[a-z0-9]+)+\.trycloudflare\.com)') { $name = $Matches[1] }
        # Ask 1.1.1.1 first: the regular DNS would remember a premature query as "does not exist".
        if ($name -and $text -match 'Registered tunnel connection') {
            $ready = [bool](Resolve-DnsName $name -Server 1.1.1.1 -Type A -DnsOnly -ErrorAction SilentlyContinue)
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
