<#
  Starts Pi on the guest with the model shared via Llama Share.
  Only adds the "llama-share" entry to Pi's models.json and backs up the file first.
#>
param([string]$Folder, [string[]]$PiArguments = @())
$ErrorActionPreference = 'Stop'

function Get-SharedModel([string]$Token) {
    $web = New-Object Net.WebClient
    $web.Proxy = $null
    $web.Encoding = [Text.Encoding]::UTF8
    $web.Headers['Authorization'] = "Bearer $Token"
    try { return ($web.DownloadString("$baseUrl/models") | ConvertFrom-Json).data[0] }
    catch { return $null }   # not connected, or token from an old session
    finally { $web.Dispose() }
}

function Set-Member($Object, [string]$Name, $Value) {
    $Object | Add-Member -NotePropertyName $Name -NotePropertyValue $Value -Force
}

try {
    if (-not (Get-Command pi -ErrorAction SilentlyContinue)) {
        throw 'Pi was not found. Please install Pi first.'
    }
    $port = (Get-ItemProperty 'HKCU:\Software\LlamaShare\LlamaShare\client' -ErrorAction SilentlyContinue).port
    if (-not $port) { $port = 8787 }
    $baseUrl = "http://127.0.0.1:$port/v1"

    # 1. Get a valid token
    $token = $env:LLAMA_SHARE_TOKEN
    $model = if ($token) { Get-SharedModel $token }
    if (-not $model) {
        $app = Join-Path $PSScriptRoot 'LlamaShare.exe'
        if (-not (Get-Process LlamaShare -ErrorAction SilentlyContinue) -and (Test-Path $app)) {
            Start-Process $app '--client'
        }
        Write-Host ''
        Write-Host '  1. Paste the invitation link into Llama Share and click "Connect".'
        Write-Host '  2. When "Connected" appears at the top: click "Copy token for PowerShell".'
        Write-Host ''
        Write-Host '  This window then continues automatically ...' -ForegroundColor Cyan
        $tried = $null
        while (-not $model) {
            Start-Sleep -Milliseconds 700
            # Fixed key from an earlier session: valid as soon as the connection is up.
            if ($env:LLAMA_SHARE_TOKEN) {
                $token = $env:LLAMA_SHARE_TOKEN
                $model = Get-SharedModel $token
                if ($model) { break }
            }
            $text = try { [string](Get-Clipboard -Raw) } catch { '' }
            if ($text -match "LLAMA_SHARE_TOKEN = '([A-Za-z0-9_-]+)'") {
                $token = $Matches[1]
                $model = Get-SharedModel $token
                if ($model -and $text -match 'SetEnvironmentVariable') {
                    [Environment]::SetEnvironmentVariable('LLAMA_SHARE_TOKEN', $token, 'User')
                    Write-Host '  Fixed key saved. From now on, connecting is enough.'
                }
                if (-not $model -and $tried -ne $token) {
                    $tried = $token
                    Write-Host '  This token does not match the current connection. Please copy it again in Llama Share.' -ForegroundColor Yellow
                }
            }
        }
    }
    $env:LLAMA_SHARE_TOKEN = $token
    Write-Host "  Connected to $($model.id)" -ForegroundColor Green

    # 2. Add or update the entry for Pi
    $agentDir = if ($env:PI_CODING_AGENT_DIR) { $env:PI_CODING_AGENT_DIR } else { Join-Path $HOME '.pi\agent' }
    $file = Join-Path $agentDir 'models.json'
    $context = [int]$model.meta.n_ctx
    if ($context -le 0) { $context = 8192 }
    $provider = [pscustomobject][ordered]@{
        baseUrl = $baseUrl
        api = 'openai-completions'
        apiKey = '$LLAMA_SHARE_TOKEN'
        authHeader = $true
        models = @([pscustomobject][ordered]@{
            id = $model.id
            name = "$($model.id) (Llama Share)"
            input = @('text')
            contextWindow = $context
            maxTokens = [Math]::Min(8192, $context)
        })
    }
    $config = [pscustomobject]@{}
    $exists = Test-Path $file
    if ($exists) {
        $content = [IO.File]::ReadAllText($file)
        if ($content.Trim()) {
            try { $config = $content | ConvertFrom-Json }
            catch { throw "$file is not plain JSON and is left unchanged. Please paste the entry from Llama Share by hand." }
        }
    }
    if (-not $config.providers) { Set-Member $config 'providers' ([pscustomobject]@{}) }
    $old = $config.providers.'llama-share' | ConvertTo-Json -Depth 50 -Compress
    if ($old -ne ($provider | ConvertTo-Json -Depth 50 -Compress)) {
        New-Item -ItemType Directory -Force $agentDir | Out-Null
        if ($exists) { Copy-Item $file "$file.bak-llamashare-$(Get-Date -Format yyyyMMdd-HHmmss)" }
        Set-Member $config.providers 'llama-share' $provider
        [IO.File]::WriteAllText($file, ($config | ConvertTo-Json -Depth 100), (New-Object Text.UTF8Encoding $false))
        Write-Host "  Pi configuration updated: $file"
    }

    # 3. Choose the project folder and start Pi
    if (-not $Folder) {
        Add-Type -AssemblyName System.Windows.Forms
        $dialog = New-Object Windows.Forms.FolderBrowserDialog
        $dialog.Description = 'Which project folder should Pi work in?'
        $owner = New-Object Windows.Forms.Form -Property @{ TopMost = $true }
        if ($dialog.ShowDialog($owner) -ne 'OK') { throw 'No folder selected.' }
        $Folder = $dialog.SelectedPath
    }
    Set-Location -LiteralPath $Folder
    & pi --provider llama-share --model $model.id @PiArguments
} catch {
    Write-Host "`n  Error: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
