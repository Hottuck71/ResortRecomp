# Makes a ResortRecomp release from a working toolkit folder: what goes up on GitHub.
#
#   <toolkit>\work\release\ResortRecomp\                 the release, as a folder
#   <toolkit>\work\release\ResortRecomp-<v>.zip          the same, zipped
#
# Only the toolkit's own parts are copied, from a fixed list: the launcher, the translator, the compiler, the runtime
# source, the relay, the licences, and the help. Nothing from a player's copy of the game (game\, build\, the built
# game, analysis\), and nothing personal (save\, launcher.ini, logs, work\) can get in, because none of it is on the
# list. Every file is then searched for this PC's user name and user folders, and the release stops if one turns up.
#
#   powershell -ExecutionPolicy Bypass -File scripts\make_release.ps1 -Toolkit "D:\Wii Sports Resort PC" [-Version 0.1.0]
param(
    [Parameter(Mandatory)] [string]$Toolkit,
    [string]$Version = '',
    [string[]]$Forbid = @() # more text that mustn't appear anywhere (a home address, say)
)
$ErrorActionPreference = 'Stop'
if (-not $Version) { $Version = (Get-Content (Join-Path $Toolkit 'builder\version.txt') -Raw).Trim() }
$out = Join-Path $Toolkit 'work\release'
$stage = Join-Path $out 'ResortRecomp'
$native = Join-Path $PSScriptRoot '..\native' | Resolve-Path
if (Test-Path $out) { Remove-Item -LiteralPath $out -Recurse -Force }
New-Item -ItemType Directory -Force $stage | Out-Null

# 1. The release's files, from the list.
$files = @('Launcher.exe', 'PairRemote.exe', 'PairJoyCon.exe', 'README.txt') + (Get-ChildItem $Toolkit -Filter *.dll | ForEach-Object Name)
foreach ($f in $files) { Copy-Item (Join-Path $Toolkit $f) $stage }
foreach ($d in 'builder', 'relay', 'licenses', 'nand-template') { Copy-Item (Join-Path $Toolkit $d) $stage -Recurse }
Set-Content (Join-Path $stage 'release.txt') "ResortRecomp $Version. This file keeps the launcher's save, build, and reports inside this folder. Don't delete it." -Encoding ascii
foreach ($stray in 'builder\src\*.bak', 'builder\src\*.orig') { Remove-Item (Join-Path $stage $stray) -ErrorAction SilentlyContinue }

# 2. Nothing personal: this PC's user name as a path part, any user folder, and anything asked for.
$name = [regex]::Escape($env:USERNAME)
# (Windows' generic Default and Public user folders aren't anyone's: GNU make names c:/users/default.)
$patterns = @("(?i)[\\/]$name([\\/]|\b)", '(?i)[A-Z]:[\\/]Users[\\/](?!default\b|public\b)') +
    ($Forbid | ForEach-Object { [regex]::Escape($_) })
$found = @()
foreach ($file in Get-ChildItem $stage -Recurse -File) {
    $text = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($file.FullName))
    $wide = [Text.Encoding]::Unicode.GetString([IO.File]::ReadAllBytes($file.FullName))
    foreach ($p in $patterns) {
        if ($text -match $p -or $wide -match $p) { $found += "$($file.FullName.Substring($stage.Length + 1)): $p" }
    }
}
if ($found) { $found | ForEach-Object { Write-Host "personal: $_" }; throw 'Something personal is in the release; nothing was packaged' }
'Checked: nothing personal in ' + (Get-ChildItem $stage -Recurse -File).Count + ' files.'

# 3. The zip, with Windows' own tar (it writes a zip when the name ends in .zip).
$zip = Join-Path $out "ResortRecomp-$Version.zip"
& "$env:SystemRoot\System32\tar.exe" -a -c -f $zip -C $out ResortRecomp
if ($LASTEXITCODE) { throw 'zip' }

'{0}  {1:N0} MB  SHA-256 {2}' -f (Split-Path $zip -Leaf), ((Get-Item $zip).Length / 1MB), (Get-FileHash $zip).Hash
