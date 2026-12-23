# Skyrim FPV installer for Windows (Steam version of Skyrim Special Edition / Anniversary Edition).
#
# Install, or update to the newest build. In PowerShell:
#   irm https://raw.githubusercontent.com/GreatestPanda/Skyrim-FPV/main/tools/install-windows.ps1 | iex
# Remove it again:
#   & ([scriptblock]::Create((irm https://raw.githubusercontent.com/GreatestPanda/Skyrim-FPV/main/tools/install-windows.ps1))) -Uninstall
#
# What it does:
#   1. Finds Skyrim Special Edition in your Steam libraries
#   2. Downloads the latest build and copies it into Data\. Settings you changed are kept, and so is your
#      radio calibration
#   3. Enables SkyrimFPV.esp in Plugins.txt
#   4. Checks SKSE and Address Library, and adds a "Skyrim (SKSE)" desktop shortcut
#
# Using Mod Organizer 2 or Vortex? Don't run this: install SkyrimFPV.zip from the Releases page through your
# mod manager instead (see the README).
param([switch]$Uninstall)

# In a scope of its own, so nothing of this stays behind in the window it runs in
& {

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # Windows PowerShell downloads many times slower while it draws a bar
$BuiltFor = '1.7.104'
$ReleaseUrl = if ($env:SF_URL) { $env:SF_URL } else { 'https://github.com/GreatestPanda/Skyrim-FPV/releases/latest/download/SkyrimFPV.zip' }
$Utf8 = New-Object System.Text.UTF8Encoding $false
$Bytes = [System.Text.Encoding]::GetEncoding(28591)   # one character per byte, so nothing gets translated
# Settings older versions had that don't do anything any more
$Retired = @('armswitch', 'fireswitch', 'detonateswitch', 'invertcameraquat') +
    @('roll', 'pitch', 'yaw', 'throttle' | ForEach-Object { "${_}axis"; "${_}invert" })

function Say($m)  { Write-Host "==> $m" -ForegroundColor Cyan }
function Ok($m)   { Write-Host "  OK $m" -ForegroundColor Green }
function Warn($m) { Write-Host "  !  $m" -ForegroundColor Yellow }

function Find-Game {
    if ($env:SF_GAME) { return $env:SF_GAME }
    $steam = (Get-ItemProperty -Path 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
    if (-not $steam) { $steam = 'C:\Program Files (x86)\Steam' }
    $libs = @($steam -replace '/', '\')
    $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
    if (Test-Path -LiteralPath $vdf) {
        foreach ($line in [System.IO.File]::ReadAllLines($vdf)) {
            if ($line -match '^\s*"path"\s+"(.+)"') { $libs += ($Matches[1] -replace '\\\\', '\') }
        }
    }
    foreach ($lib in $libs) {
        $game = Join-Path $lib 'steamapps\common\Skyrim Special Edition'
        if (Test-Path -LiteralPath (Join-Path $game 'SkyrimSE.exe')) { return $game }
    }
}

function Get-GameVersion($exe) {
    $v = (Get-Item -LiteralPath $exe).VersionInfo
    "$($v.FileMajorPart).$($v.FileMinorPart).$($v.FileBuildPart)"
}

# Complete before it takes the old file's place
function Write-File($path, [byte[]]$content) {
    New-Item -ItemType Directory -Force -Path (Split-Path $path) | Out-Null
    [System.IO.File]::WriteAllBytes("$path.new", $content)
    Move-Item -LiteralPath "$path.new" -Destination $path -Force
}

# "section|key" -> name and value, without the comments after a value
function Read-Settings($text) {
    $found = [ordered]@{}
    $section = ''
    foreach ($line in ($text -split '\r?\n')) {
        if ($line -match '^\s*\[(.+?)\]') {
            $section = $Matches[1].ToLowerInvariant()
        } elseif ($line -match '^\s*([^;=\[\]]+?)\s*=\s*(.*?)\s*$') {
            $name = $Matches[1]
            $value = ($Matches[2] -split ';')[0].Trim()
            $found["$section|$($name.ToLowerInvariant())"] = @{ Section = $section; Name = $name; Value = $value }
        }
    }
    $found
}

# The new file, with every value the player had changed from what was shipped with it
function Merge-Settings($newText, $mineText, $beforeText) {
    $new = Read-Settings $newText
    $mine = Read-Settings $mineText
    $before = Read-Settings $beforeText
    $kept = [ordered]@{}
    foreach ($id in $mine.Keys) {
        $shipped = if ($before.Contains($id)) { $before[$id].Value } elseif ($new.Contains($id)) { $new[$id].Value } else { $null }
        if ($Retired -notcontains $mine[$id].Name.ToLowerInvariant() -and $mine[$id].Value -cne $shipped) { $kept[$id] = $mine[$id] }
    }
    $lines = New-Object System.Collections.Generic.List[string]
    $extras = @($kept.Keys | Where-Object { -not $new.Contains($_) })   # they work, but aren't in the file as it ships
    $section = ''
    foreach ($line in (($newText -replace '\r?\n$', '') -split '\r?\n')) {
        if ($line -match '^\s*\[(.+?)\]') {
            foreach ($id in $extras) { if ($kept[$id].Section -eq $section) { $lines.Add("$($kept[$id].Name) = $($kept[$id].Value)") } }
            $section = $Matches[1].ToLowerInvariant()
        } elseif ($line -match '^\s*([^;=\[\]]+?)\s*=') {
            $id = "$section|$($Matches[1].ToLowerInvariant())"
            if ($kept.Contains($id)) { $line = "$($Matches[1]) = $($kept[$id].Value)" }
        }
        $lines.Add($line)
    }
    foreach ($id in $extras) { if ($kept[$id].Section -eq $section) { $lines.Add("$($kept[$id].Name) = $($kept[$id].Value)") } }
    @{ Text = (($lines -join "`r`n") + "`r`n"); Kept = @($kept.Values | ForEach-Object { "$($_.Name) = $($_.Value)" }) }
}

function Edit-PluginsTxt([switch]$Remove) {
    $path = Join-Path (Join-Path $env:LOCALAPPDATA 'Skyrim Special Edition') 'Plugins.txt'
    $lines = @()
    if (Test-Path -LiteralPath $path) { $lines = @([System.IO.File]::ReadAllLines($path, $Bytes)) }
    elseif ($Remove) { return }
    $result = New-Object System.Collections.Generic.List[string]
    $there = $false
    foreach ($line in $lines) {
        if ($line -match '^\s*\*?\s*SkyrimFPV\.esp\s*$') {
            if (-not $Remove -and -not $there) { $result.Add('*SkyrimFPV.esp') }
            $there = $true
        } else {
            $result.Add($line)
        }
    }
    if (-not $Remove -and -not $there) { $result.Add('*SkyrimFPV.esp') }
    $text = ''
    foreach ($line in $result) { $text += $line + "`r`n" }
    Write-File $path $Bytes.GetBytes($text)
}

function Install-Mod($data) {
    Say 'Downloading the latest Skyrim FPV build'
    $tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('SkyrimFPV_' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $tmp | Out-Null
    try {
        $zip = Join-Path $tmp 'SkyrimFPV.zip'
        [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor 3072   # TLS 1.2
        Invoke-WebRequest -Uri $ReleaseUrl -OutFile $zip -UseBasicParsing
        $x = Join-Path $tmp 'x'
        Expand-Archive -LiteralPath $zip -DestinationPath $x
        $x = (Get-Item -LiteralPath $x).FullName
        foreach ($needed in 'SkyrimFPV.esp', 'SKSE/Plugins/SkyrimFPV.dll', 'SKSE/Plugins/SkyrimFPV.ini') {
            if (-not (Test-Path -LiteralPath (Join-Path $x $needed))) { throw 'The download is damaged. Nothing was changed: run this again.' }
        }
        $kept = @()
        foreach ($file in (Get-ChildItem -LiteralPath $x -Recurse -File)) {
            $name = $file.FullName.Substring($x.Length + 1)
            $target = Join-Path $data $name
            $content = [System.IO.File]::ReadAllBytes($file.FullName)
            if ($file.Name -eq 'SkyrimFPV.ini') {
                $shipped = $Utf8.GetString($content)
                if (Test-Path -LiteralPath $target) {
                    $before = if (Test-Path -LiteralPath "$target.default") { [System.IO.File]::ReadAllText("$target.default", $Utf8) } else { $shipped }
                    $merged = Merge-Settings $shipped ([System.IO.File]::ReadAllText($target, $Utf8)) $before
                    $kept = $merged.Kept
                    $content = $Utf8.GetBytes($merged.Text)
                }
                Write-File "$target.default" $Utf8.GetBytes($shipped)
            }
            Write-File $target $content
        }
        Ok 'Installed into Data\'
        if ($kept) { Ok "Kept your settings: $($kept -join ', ')" }
    } finally {
        Remove-Item -Recurse -Force -LiteralPath $tmp -ErrorAction SilentlyContinue
    }
    Say 'Enabling SkyrimFPV.esp'
    Edit-PluginsTxt
    Ok 'Plugins.txt updated'
}

function Uninstall-Mod($data) {
    Say 'Removing Skyrim FPV'
    foreach ($folder in $data, (Join-Path $data 'SKSE/Plugins')) {
        if (Test-Path -LiteralPath $folder) {
            Get-ChildItem -LiteralPath $folder -File | Where-Object { $_.Name -match '^SkyrimFPV(_Calibration)?\.' } | Remove-Item -Force
        }
    }
    Edit-PluginsTxt -Remove
    Ok 'Skyrim FPV is gone. SKSE and Address Library are still there for your other mods.'
}

# True if everything is there
function Test-Requirements($game, $data, $ver) {
    $complete = $true
    Say 'Checking SKSE'
    $loader = Join-Path $game 'skse64_loader.exe'
    $dll = 'skse64_' + ($ver -replace '\.', '_') + '.dll'
    if ((Test-Path -LiteralPath $loader) -and (Test-Path -LiteralPath (Join-Path $game $dll))) {
        Ok "SKSE found for $ver"
        $desktop = [Environment]::GetFolderPath('Desktop')
        $link = if ($desktop) { Join-Path $desktop 'Skyrim (SKSE).lnk' }
        if ($link -and -not (Test-Path -LiteralPath $link)) {
            try {
                $shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut($link)
                $shortcut.TargetPath = $loader
                $shortcut.WorkingDirectory = $game
                $shortcut.IconLocation = Join-Path $game 'SkyrimSE.exe'
                $shortcut.Save()
                Ok 'Desktop shortcut "Skyrim (SKSE)" created. Start the game from it.'
            } catch {
                Warn "Couldn't make a desktop shortcut. Start the game with $loader"
            }
        }
    } else {
        $complete = $false
        if (Test-Path -LiteralPath $loader) { Warn "SKSE is installed, but not for your game version $ver." } else { Warn 'SKSE is not installed.' }
        Warn '  1. Open https://skse.silverlock.org and use the STEAM Anniversary Edition link (not GOG)'
        Warn "  2. From the archive, copy skse64_loader.exe, $dll and the Data folder into:"
        Warn "     $game"
    }
    Say 'Checking Address Library for SKSE Plugins'
    $lib = 'versionlib-' + ($ver -replace '\.', '-') + '-0.bin'
    if (Test-Path -LiteralPath (Join-Path $data "SKSE/Plugins/$lib")) {
        Ok "Address Library found for $ver"
    } else {
        $complete = $false
        Warn 'Address Library is not installed for your game version.'
        Warn '  1. Open https://www.nexusmods.com/skyrimspecialedition/mods/32444 (free account needed), Files tab'
        Warn "  2. Manual download of the 'All in One' file that covers $ver"
        Warn "  3. From the archive, copy $lib into $data\SKSE\Plugins\"
    }
    $complete
}

function Main {
    Say 'Looking for Skyrim Special Edition'
    $game = Find-Game
    if (-not $game) {
        Write-Host 'Not found in your Steam libraries. If you know where it is, tell me and run this again:' -ForegroundColor Red
        Write-Host '    $env:SF_GAME = "D:\Games\Skyrim Special Edition"' -ForegroundColor Red
        return
    }
    $data = Join-Path $game 'Data'
    $ver = Get-GameVersion (Join-Path $game 'SkyrimSE.exe')
    Ok "Game: $game (version $ver)"
    if (Get-Process -Name 'SkyrimSE' -ErrorAction SilentlyContinue) {
        Write-Host 'Skyrim is running. Quit the game, then run this again.' -ForegroundColor Red
        return
    }
    if ($Uninstall) { Uninstall-Mod $data; return }
    Install-Mod $data
    if ($ver -ne $BuiltFor) { Warn "This build is made for Skyrim $BuiltFor and yours is $ver. It may not start." }
    $complete = Test-Requirements $game $data $ver
    if (Test-Path (Join-Path $data 'SKSE/Plugins/Spectral*Fairy*.dll')) {
        Warn 'Spectral Fairy is installed too. Use one or the other: they both take over the camera.'
    }
    Write-Host ''
    if ($complete) {
        Say 'All set. Start Skyrim with the "Skyrim (SKSE)" shortcut (or skse64_loader.exe).'
        Write-Host "    Log: $([Environment]::GetFolderPath('MyDocuments'))\My Games\Skyrim Special Edition\SKSE\SkyrimFPV.log"
    } else {
        Say 'Skyrim FPV is installed. Finish the steps marked ! above, then run this again.'
    }
}

Main

}
