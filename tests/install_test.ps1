# Runs the real Windows installer against a made-up PC. Nothing outside a temporary folder is touched.
$ErrorActionPreference = 'Stop'
$R = Split-Path $PSScriptRoot
$T = Join-Path ([IO.Path]::GetTempPath()) ('fpvtest_' + [guid]::NewGuid().ToString('N'))
$script:fails = 0

function Check($what, $cond) { if ($cond) { "ok:   $what" } else { "FAIL: $what"; $script:fails++ } }

# A made-up exe has no version in it, and there's no telling if a test machine has a desktop
$installer = [IO.File]::ReadAllText("$R/tools/install-windows.ps1") -replace '(?s)function Get-GameVersion\(\$exe\) \{.*?\n\}', 'function Get-GameVersion($exe) { $env:SF_VER }'
$installer = $installer -replace "GetFolderPath\('Desktop'\)", "GetFolderPath('Templates').Substring(0, 0)"
function Run([switch]$Uninstall) { $script:out = & ([scriptblock]::Create($installer)) -Uninstall:$Uninstall 6>&1 | Out-String -Width 500 }

function New-Release($name, $edit) {
    $z = "$T/www/$name"
    New-Item -ItemType Directory -Force "$z/SKSE/Plugins" | Out-Null
    Set-Content "$z/SkyrimFPV.esp" esp
    Set-Content "$z/SKSE/Plugins/SkyrimFPV.dll" "dll $name"
    [IO.File]::WriteAllText("$z/SKSE/Plugins/SkyrimFPV.ini", (& $edit ([IO.File]::ReadAllText("$R/dist/SKSE/Plugins/SkyrimFPV.ini"))))
    Compress-Archive -Path "$z/*" -DestinationPath "$T/www/$name.zip"
}

function Fresh {   # a PC with Skyrim 1.7.104
    Remove-Item -Recurse -Force "$T/pc" -ErrorAction SilentlyContinue
    $script:G = "$T/pc/Skyrim Special Edition"; $script:D = "$G/Data"; $script:P = "$D/SKSE/Plugins"
    $script:A = "$T/pc/local/Skyrim Special Edition/Plugins.txt"
    New-Item -ItemType Directory -Force $D, (Split-Path $A) | Out-Null
    Set-Content "$G/SkyrimSE.exe" x
    $env:SF_GAME = $G; $env:LOCALAPPDATA = "$T/pc/local"; $env:SF_VER = '1.7.104'; $env:SF_URL = "$Url/one.zip"
}

function Skse {   # with SKSE and Address Library
    Set-Content "$G/skse64_loader.exe" l
    Set-Content "$G/skse64_1_7_104.dll" d
    New-Item -ItemType Directory -Force $P | Out-Null
    Set-Content "$P/versionlib-1-7-104-0.bin" b
}

New-Item -ItemType Directory "$T/www" | Out-Null
New-Release 'one' { param($ini) $ini }
New-Release 'two' { param($ini) $ini -replace '(?m)^BlasterFireRate = [\d.]+', 'BlasterFireRate = 6' -replace '(?m)^CameraUptiltDeg = [\d.]+', 'CameraUptiltDeg = 30' }
[IO.File]::WriteAllBytes("$T/www/bad.zip", [IO.File]::ReadAllBytes("$T/www/one.zip")[0..700])
$python = if (Get-Command python3 -ErrorAction SilentlyContinue) { 'python3' } else { 'python' }
$server = Start-Process $python -ArgumentList '-m', 'http.server', '8765', '--bind', '127.0.0.1', '--directory', "`"$T/www`"" -PassThru
$Url = 'http://127.0.0.1:8765'
$savedLocal = $env:LOCALAPPDATA
Start-Sleep -Seconds 2
try {

Fresh; Skse; Run
Check 'fresh install works' ((Test-Path "$D/SkyrimFPV.esp") -and (Test-Path "$P/SkyrimFPV.dll") -and $out -match 'All set')
Check 'settings are what ships' ((Get-Content "$P/SkyrimFPV.ini" -Raw).Replace("`r", '') -ceq (Get-Content "$R/dist/SKSE/Plugins/SkyrimFPV.ini" -Raw).Replace("`r", ''))
Check 'plugin enabled in a new Plugins.txt' ([IO.File]::ReadAllText($A) -ceq "*SkyrimFPV.esp`r`n")
Check 'nothing half-written left' (-not (Get-ChildItem -Recurse "$T/pc" -Filter *.new))
Set-Content "$P/SkyrimFPV_Calibration.ini" 'Done=1'
$ini = (Get-Content "$P/SkyrimFPV.ini" -Raw) -replace '(?m)^RollRcRate = [\d.]+', 'RollRcRate=1.35 ; mine' -replace '(?m)^BlasterFireRate = [\d.]+', 'BlasterFireRate = 9'
[IO.File]::WriteAllText("$P/SkyrimFPV.ini", $ini + "Extra = 1`r`n")
$env:SF_URL = "$Url/two.zip"; Run
$now = Get-Content "$P/SkyrimFPV.ini" -Raw
Check 'update keeps changed settings' ($now -match '(?m)^RollRcRate = 1\.35\r?$' -and $now -match '(?m)^BlasterFireRate = 9\r?$')
Check 'and brings new defaults for the rest' ($now -match '(?m)^CameraUptiltDeg = 30\r?$')
Check "keeps a setting it doesn't list, once" (([regex]::Matches($now, '(?m)^Extra = 1')).Count -eq 1)
Check 'says so' ($out -match 'Kept your settings:.*RollRcRate = 1.35')
Check 'calibration untouched' ((Get-Content "$P/SkyrimFPV_Calibration.ini") -eq 'Done=1')
Run; $one = Get-Content "$P/SkyrimFPV.ini" -Raw; Run
Check 'running it again changes nothing' ($one -ceq (Get-Content "$P/SkyrimFPV.ini" -Raw) -and ([regex]::Matches([IO.File]::ReadAllText($A), 'SkyrimFPV')).Count -eq 1)

# From a version that didn't keep the shipped settings and had some that are gone now
Fresh; Skse
$old = [IO.File]::ReadAllText("$R/dist/SKSE/Plugins/SkyrimFPV.ini") -replace 'ShowSticks = 1', 'ShowSticks = 0' -replace '\[Rates\]', "RollAxis = 0`nArmSwitch = button:3`n[Rates]" -replace 'RollView = 1', 'InvertCameraQuat = 1'
[IO.File]::WriteAllText("$P/SkyrimFPV.ini", $old)
[IO.File]::WriteAllText($A, "Dawnguard.esm`r`n*Other.esp"); Run
$now = Get-Content "$P/SkyrimFPV.ini" -Raw
Check 'from an older version: changed settings kept, retired ones gone' ($now -match '(?m)^ShowSticks = 0' -and $now -notmatch '(?mi)^(ArmSwitch|InvertCameraQuat|RollAxis)' -and $out -match 'Kept your settings: ShowSticks = 0\s')
Check 'a list without a last line break stays intact' ([IO.File]::ReadAllText($A) -ceq "Dawnguard.esm`r`n*Other.esp`r`n*SkyrimFPV.esp`r`n")
[IO.File]::WriteAllText($A, "SkyrimFPV.esp`r`n*Other.esp`r`n"); Run
Check 'a disabled entry is enabled where it is' ([IO.File]::ReadAllText($A) -ceq "*SkyrimFPV.esp`r`n*Other.esp`r`n")
$before = (Get-FileHash "$P/SkyrimFPV.dll").Hash; $env:SF_URL = "$Url/bad.zip"
$threw = $false; try { Run } catch { $threw = $true }
Check 'a damaged download changes nothing' ($threw -and (Get-FileHash "$P/SkyrimFPV.dll").Hash -eq $before)
Check 'the window keeps its own settings' ($ProgressPreference -eq 'Continue')
$env:SF_URL = "$Url/one.zip"; Remove-Item "$G/skse64_1_7_104.dll"; Set-Content "$P/SpectralFairy.dll" x; Run
Check 'SKSE for another version and Spectral Fairy are noticed' ($out -match 'not for your game version 1.7.104' -and $out -match 'Use one or the other' -and $out -notmatch 'All set')
Run -Uninstall
Check 'uninstall takes everything of ours out' (-not (Get-ChildItem -Recurse $D -Filter 'SkyrimFPV*') -and [IO.File]::ReadAllText($A) -ceq "*Other.esp`r`n" -and (Test-Path "$P/versionlib-1-7-104-0.bin"))

} finally {
    $env:LOCALAPPDATA = $savedLocal
    Stop-Process -Id $server.Id -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 500
    Remove-Item -Recurse -Force $T -ErrorAction SilentlyContinue
}
if ($fails) { "`n$fails FAILED. The last run said:"; $out; exit 1 }
"`nALL PASSED"
