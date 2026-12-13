# Skyrim FPV installer for Windows (Steam version of Skyrim Special Edition / Anniversary Edition).
#
# Run in PowerShell:
#   irm https://raw.githubusercontent.com/GreatestPanda/Skyrim-FPV/main/tools/install-windows.ps1 | iex
#
# What it does:
#   1. Finds Skyrim Special Edition in your Steam libraries and reads its version
#   2. Downloads the latest Skyrim FPV build and copies it into Data\
#   3. Enables SkyrimFPV.esp in Plugins.txt
#   4. Checks for SKSE and Address Library, and adds a "Skyrim (SKSE)" desktop shortcut
# Run it again any time to update. Your radio calibration is kept.
#
# Using Mod Organizer 2 or Vortex? Don't run this: install SkyrimFPV.zip from the
# Releases page through your mod manager instead (see README).

$ErrorActionPreference = 'Stop'
$ReleaseUrl = if ($env:SF_URL) { $env:SF_URL } else { 'https://github.com/GreatestPanda/Skyrim-FPV/releases/latest/download/SkyrimFPV.zip' }

function Say($m)  { Write-Host "==> $m" -ForegroundColor Cyan }
function Ok($m)   { Write-Host "  OK $m" -ForegroundColor Green }
function Warn($m) { Write-Host "  !  $m" -ForegroundColor Yellow }

# --- 1. find the game -------------------------------------------------------
Say 'Looking for Skyrim Special Edition'
$steam = (Get-ItemProperty -Path 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
if (-not $steam) { $steam = 'C:\Program Files (x86)\Steam' }
$steam = $steam -replace '/', '\'
$libs = @($steam)
$vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
if (Test-Path $vdf) {
    foreach ($m in (Select-String -Path $vdf -Pattern '"path"\s+"([^"]+)"')) {
        $libs += ($m.Matches[0].Groups[1].Value -replace '\\\\', '\')
    }
}
$game = $null
foreach ($l in $libs) {
    $p = Join-Path $l 'steamapps\common\Skyrim Special Edition'
    if (Test-Path (Join-Path $p 'SkyrimSE.exe')) { $game = $p; break }
}
if (-not $game) { Write-Host 'Skyrim Special Edition not found in your Steam libraries.' -ForegroundColor Red; return }
$data = Join-Path $game 'Data'
$exe = Get-Item (Join-Path $game 'SkyrimSE.exe')
$parts = $exe.VersionInfo.FileVersion -split '[.,\s]+' | Where-Object { $_ -ne '' }
$ver = ($parts[0..2] -join '.')            # e.g. 1.7.104
Ok "Game: $game (version $ver)"

# --- 2. download + copy the mod ---------------------------------------------
Say 'Downloading the latest Skyrim FPV build'
$tmp = Join-Path $env:TEMP ('SkyrimFPV_' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmp | Out-Null
try {
    $zip = Join-Path $tmp 'SkyrimFPV.zip'
    Invoke-WebRequest -Uri $ReleaseUrl -OutFile $zip -UseBasicParsing
    Expand-Archive -Path $zip -DestinationPath (Join-Path $tmp 'x')
    $ini = Join-Path $data 'SKSE\Plugins\SkyrimFPV.ini'
    if (Test-Path $ini) {
        Copy-Item $ini "$ini.bak" -Force
        Warn 'SkyrimFPV.ini replaced with the new defaults (your old one is SkyrimFPV.ini.bak)'
    }
    New-Item -ItemType Directory -Force -Path $data | Out-Null
    Copy-Item -Path (Join-Path $tmp 'x\*') -Destination $data -Recurse -Force
    Ok 'Installed into Data\'
} finally {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}

# --- 3. enable the plugin ---------------------------------------------------
Say 'Enabling SkyrimFPV.esp'
$plugins = Join-Path $env:LOCALAPPDATA 'Skyrim Special Edition\Plugins.txt'
New-Item -ItemType Directory -Force -Path (Split-Path $plugins) | Out-Null
if (-not (Test-Path $plugins)) { New-Item -ItemType File -Path $plugins | Out-Null }
$lines = @(Get-Content $plugins)
if ($lines | Where-Object { $_ -match '^\*?SkyrimFPV\.esp$' }) {
    ($lines -replace '^SkyrimFPV\.esp$', '*SkyrimFPV.esp') | Set-Content $plugins
} else {
    Add-Content $plugins '*SkyrimFPV.esp'
}
Ok 'Plugins.txt updated'

# --- 4. SKSE + Address Library ------------------------------------------------
$missing = $false
Say 'Checking SKSE'
$skseDll = 'skse64_' + ($ver -replace '\.', '_') + '.dll'
if ((Test-Path (Join-Path $game 'skse64_loader.exe')) -and (Test-Path (Join-Path $game $skseDll))) {
    Ok "SKSE found ($skseDll)"
    $lnk = Join-Path ([Environment]::GetFolderPath('Desktop')) 'Skyrim (SKSE).lnk'
    if (-not (Test-Path $lnk)) {
        $sh = New-Object -ComObject WScript.Shell
        $s = $sh.CreateShortcut($lnk)
        $s.TargetPath = Join-Path $game 'skse64_loader.exe'
        $s.WorkingDirectory = $game
        $s.IconLocation = $exe.FullName
        $s.Save()
        Ok 'Desktop shortcut "Skyrim (SKSE)" created. Start the game from it.'
    }
} else {
    $missing = $true
    Warn "SKSE for game version $ver is not installed."
    Warn '  1. Open https://skse.silverlock.org and use the STEAM Anniversary Edition link (not GOG)'
    Warn "  2. From the archive, copy skse64_loader.exe, $skseDll and the Data folder into:"
    Warn "     $game"
}

Say 'Checking Address Library for SKSE Plugins'
$lib = 'versionlib-' + ($ver -replace '\.', '-') + '-0.bin'
if (Test-Path (Join-Path $data "SKSE\Plugins\$lib")) {
    Ok "Address Library found for $ver"
} else {
    $missing = $true
    Warn 'Address Library is not installed.'
    Warn '  1. Open https://www.nexusmods.com/skyrimspecialedition/mods/32444 (free account), Files tab'
    Warn "  2. Manual download of the 'All in One' file covering $ver"
    Warn "  3. Copy $lib into $data\SKSE\Plugins\"
}

Write-Host ''
if (-not $missing) {
    Say 'All set. Start Skyrim with the "Skyrim (SKSE)" shortcut (or skse64_loader.exe).'
    Write-Host "    Log: $([Environment]::GetFolderPath('MyDocuments'))\My Games\Skyrim Special Edition\SKSE\SkyrimFPV.log"
} else {
    Say 'Skyrim FPV is installed. Finish the steps marked ! above, then run this again.'
}
