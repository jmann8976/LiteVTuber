<#
.SYNOPSIS
    Builds and packages a clean LiteVTuber release ZIP ready for GitHub Releases.

.EXAMPLE
    .\release.ps1 -Version 1.2.0 -Repo "yourname/LiteVTuber"
.EXAMPLE
    .\release.ps1 -Version 1.2.0 -Repo "yourname/LiteVTuber" -Publish
#>
param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string]$Version,

    [string]$Repo = "jmann8976/LiteVTuber",
    [switch]$Publish,
    [switch]$IncludeAllAvatars
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$parentDir = Split-Path -Parent $root

# Read update_repo from local assets\app.cfg if -Repo wasn't passed
if (-not $Repo) {
    $localCfg = Join-Path $root 'assets\app.cfg'
    if (Test-Path $localCfg) {
        foreach ($line in Get-Content $localCfg) {
            if ($line -match '^\s*update_repo\s*=\s*(.+?)\s*$') {
                $Repo = $Matches[1].Trim()
            }
        }
    }
}

$parts = $Version.Split('.')
$rcComma = "$($parts[0]),$($parts[1]),$($parts[2]),0"
$rcDot   = "$Version.0"

Write-Host "[1/5] Updating version to v$Version..." -ForegroundColor Cyan
$mainCpp = Join-Path $root 'src\main.cpp'
$mainTxt = [System.IO.File]::ReadAllText($mainCpp)
$mainTxt = [regex]::Replace($mainTxt, 'APP_VERSION\s*=\s*"[^"]+"', "APP_VERSION = `"$Version`"")
[System.IO.File]::WriteAllText($mainCpp, $mainTxt, (New-Object System.Text.UTF8Encoding($false)))

$appRc = Join-Path $root 'src\app.rc'
$rcTxt = [System.IO.File]::ReadAllText($appRc)
$rcTxt = [regex]::Replace($rcTxt, 'FILEVERSION\s+\d+,\d+,\d+,\d+', "FILEVERSION $rcComma")
$rcTxt = [regex]::Replace($rcTxt, 'PRODUCTVERSION\s+\d+,\d+,\d+,\d+', "PRODUCTVERSION $rcComma")
$rcTxt = [regex]::Replace($rcTxt, 'VALUE\s+"FileVersion",\s+"[^"]+"', "VALUE `"FileVersion`",      `"$rcDot`"")
$rcTxt = [regex]::Replace($rcTxt, 'VALUE\s+"ProductVersion",\s+"[^"]+"', "VALUE `"ProductVersion`",   `"$rcDot`"")
[System.IO.File]::WriteAllText($appRc, $rcTxt, (New-Object System.Text.UTF8Encoding($false)))

Write-Host "[2/5] Building LiteVTuber.exe..." -ForegroundColor Cyan
Get-Process -Name 'LiteVTuber' -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$root*" } | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 350
Push-Location $root
try {
    cmd /c build.bat
    if ($LASTEXITCODE -ne 0) { throw "build.bat failed with exit code $LASTEXITCODE" }
} finally {
    Pop-Location
}

Write-Host "[3/5] Staging clean release folder..." -ForegroundColor Cyan
$stageBase = Join-Path $env:TEMP ("LiteVTuber_release_" + [guid]::NewGuid().ToString('N').Substring(0, 8))
$stageDir  = Join-Path $stageBase 'LiteVTuber'
$dataDir   = Join-Path $stageDir 'data'
$webDst    = Join-Path $dataDir 'web'
$binDst    = Join-Path $dataDir 'bin'
$assetsDst = Join-Path $dataDir 'assets'

New-Item -ItemType Directory -Force -Path $webDst, $binDst, $assetsDst, (Join-Path $assetsDst 'avatars') | Out-Null

Copy-Item (Join-Path $root 'LiteVTuber.exe') (Join-Path $stageDir 'LiteVTuber.exe') -Force

# Web UI files
Copy-Item (Join-Path $root 'web\config.html')  (Join-Path $webDst 'config.html') -Force
Copy-Item (Join-Path $root 'web\tracker.html') (Join-Path $webDst 'tracker.html') -Force

# Optional Quick Start guide
$qsCandidates = @(
    (Join-Path $root 'Quick Start.html'),
    (Join-Path $root 'web\Quick Start.html')
)
$qsFound = $qsCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if ($qsFound) {
    Copy-Item $qsFound (Join-Path $stageDir 'Quick Start.html') -Force
} else {
    $qsHtml = @"
<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>LiteVTuber v$Version — Quick Start</title>
<style>body{font-family:system-ui,Segoe UI,sans-serif;background:#0e1018;color:#eef1ff;max-width:740px;margin:36px auto;padding:0 20px;line-height:1.6}h1,h2{color:#4ee1ff}code{background:#1f2335;padding:2px 6px;border-radius:6px}a{color:#ff4fa3}</style>
</head><body>
<h1>LiteVTuber v$Version</h1>
<p>Lightweight native Windows VTuber desktop app (~60–110 MB RAM standalone / ~100–145 MB with OBS Game Capture @ 60 FPS).</p>
<h2>Quick Start</h2>
<ol>
<li>Double-click <b>LiteVTuber.exe</b>. Left-drag anywhere on the avatar canvas to move the window; right-click for the full menu.</li>
<li>Press <code>C</code> (or Right-Click → <b>Open Live Config</b>) to switch/import/align avatars, customize Animated Back FX &amp; seats, or check for updates (<code>Ctrl+S</code> saves).</li>
<li>Click <b>Face Tracker</b> (<code>http://localhost:8765</code>) for PC webcam tracking (keeps running even when you switch browser tabs!) or click <b>Connect Android USB</b> to track from an Android phone.</li>
<li>For OBS transparent capture, switch Background to <b>Transparent (OBS)</b>, hide HUD (<code>H</code>), and add a <b>Game Capture</b> source with <i>Allow Transparency</i> checked.</li>
</ol>
<h2>Hotkeys</h2>
<ul>
<li><code>Right-Click</code> — Full menu &amp; Switch Avatar</li>
<li><code>C</code> — Open Live Config &amp; Avatar Library</li>
<li><code>Ctrl+Alt+1..5</code> — Global Mood presets (works in-game)</li>
<li><code>Ctrl+Alt+T</code> — Global Toggle Animated Back FX</li>
<li><code>B</code> — Cycle Background (Dark / Transparent / Chroma Green)</li>
<li><code>H</code> — Toggle HUD</li>
</ul>
<p style="margin-top:24px;font-size:0.9rem;color:#9aa1be;">Enjoying LiteVTuber? <a href="https://ko-fi.com/creaturesdigital" target="_blank" rel="noopener">Support Creatures Digital on Ko-fi &hearts;</a></p>
</body></html>
"@
    [System.IO.File]::WriteAllText((Join-Path $stageDir 'Quick Start.html'), $qsHtml, (New-Object System.Text.UTF8Encoding($false)))
}

# Android USB binaries
foreach ($b in @('adb.exe', 'AdbWinApi.dll', 'AdbWinUsbApi.dll')) {
    $bp = Join-Path $root $b
    if (Test-Path $bp) { Copy-Item $bp (Join-Path $binDst $b) -Force }
}

# Shared assets (branding, seats, tentacles)
foreach ($f in @('logo.png', 'litevtuber.ico')) {
    $fp = Join-Path $root "assets\$f"
    if (Test-Path $fp) { Copy-Item $fp (Join-Path $assetsDst $f) -Force }
}
foreach ($lib in @('seats', 'fx', 'tentacles')) {
    $lp = Join-Path $root "assets\$lib"
    if (Test-Path $lp) { Copy-Item $lp (Join-Path $assetsDst $lib) -Recurse -Force }
}

# Avatars
$avRoot = Join-Path $root 'assets\avatars'
if ($IncludeAllAvatars) {
    Copy-Item (Join-Path $avRoot '*') (Join-Path $assetsDst 'avatars') -Recurse -Force
} else {
    $starter = Join-Path $avRoot 'creatures-digital-parts'
    if (Test-Path $starter) {
        Copy-Item $starter (Join-Path $assetsDst 'avatars\creatures-digital-parts') -Recurse -Force
    }
}

# Clean default app.cfg for release
$cfgContent = "# LiteVTuber Global App Configuration`nactive_avatar=creatures-digital-parts`nupdate_repo=$Repo`nkeep_alive_minimize=1`n"
[System.IO.File]::WriteAllText((Join-Path $assetsDst 'app.cfg'), $cfgContent, (New-Object System.Text.UTF8Encoding($false)))

Write-Host "[4/5] Verifying standalone packaged build (--verify)..." -ForegroundColor Cyan
$proc = Start-Process -FilePath (Join-Path $stageDir 'LiteVTuber.exe') -ArgumentList '--verify' -WorkingDirectory $stageDir -PassThru -Wait
if ($proc.ExitCode -ne 0) { throw "Standalone --verify failed with exit code $($proc.ExitCode)" }
Get-ChildItem $stageDir -Filter 'verify_*' | Remove-Item -Force -ErrorAction SilentlyContinue

Write-Host "[5/5] Creating release archive..." -ForegroundColor Cyan
$zipPath = Join-Path $parentDir "LiteVTuber-v$Version.zip"
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
Compress-Archive -Path $stageDir -DestinationPath $zipPath -CompressionLevel Optimal
Remove-Item $stageBase -Recurse -Force

$mb = [math]::Round((Get-Item $zipPath).Length / 1MB, 2)
Write-Host ""
Write-Host "Release package ready: $zipPath ($mb MB)" -ForegroundColor Green

if ($Publish) {
    if (-not (Get-Command gh -ErrorAction SilentlyContinue)) {
        Write-Warning "GitHub CLI (gh) is not installed. Upload $zipPath manually to GitHub Releases with tag v$Version."
    } else {
        $repoArgs = @()
        if ($Repo) { $repoArgs = @('--repo', $Repo) }
        Write-Host "Publishing GitHub Release v$Version..." -ForegroundColor Cyan
        & gh release create "v$Version" $zipPath --title "LiteVTuber v$Version" --generate-notes @repoArgs
    }
} else {
    Write-Host "Next step to push update to all users:" -ForegroundColor Yellow
    if ($Repo) {
        Write-Host "  1. Open https://github.com/$Repo/releases/new"
    } else {
        Write-Host "  1. Open your GitHub repo -> Releases -> Draft a new release"
    }
    Write-Host "  2. Set Tag to: v$Version"
    Write-Host "  3. Attach:     $zipPath"
    Write-Host "  4. Click Publish release — users will be notified inside LiteVTuber!"
}
