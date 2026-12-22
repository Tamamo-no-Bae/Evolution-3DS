# Evolution 3DS: copies your Evolution game files (patched to 1.2 + EvolutionContinue) to the SD card.
# Usage: Evolution3DS_SD_INSTALL.cmd [game folder] [SD card root]   (asks for whatever is missing)
# Only reads the game folder. On the SD card it writes 3ds\evolution\ (files that are already there
# with the same size are skipped; nothing is deleted; saves already on the card are never replaced).
param([string]$Game, [string]$SD)
$ErrorActionPreference = 'Stop'

$Need = @{   # the 3DS build was recompiled from exactly these files
    'EvolutionContinue.exe' = '1AD1892106666A1F1307AADCA963D8FEBA3DC00F'
    'MFC42.DLL'             = '897F080482744D76B5719688E961D051DB069F77'
    'MSVCIRT.DLL'           = '620E28006DA196BE239441DC91E00EF4F4E64D8F'
}
$SkipDirs = @('EvolutionFix12_backup')
$SkipExt  = @('.pdf', '.zip', '.evo', '.hlp', '.ps1', '.cmd')

function Get-Sha1([string]$Path) {
    $sha = [Security.Cryptography.SHA1]::Create()
    try { -join ($sha.ComputeHash([IO.File]::ReadAllBytes($Path)) | ForEach-Object { $_.ToString('X2') }) }
    finally { $sha.Dispose() }
}

if (-not $Game) { $Game = Read-Host 'Evolution game folder (e.g. C:\GOG Games\Evolution)' }
if (-not $SD)   { $SD   = Read-Host 'SD card root (e.g. E:\)' }
$Game = $Game.Trim('"', ' '); $SD = $SD.Trim('"', ' ')
if (-not (Test-Path -LiteralPath $Game -PathType Container)) { throw "Game folder not found: $Game" }
if (-not (Test-Path -LiteralPath $SD -PathType Container))   { throw "SD card not found: $SD" }
$Game = (Resolve-Path -LiteralPath $Game).Path
$SD   = (Resolve-Path -LiteralPath $SD).Path

# 1. the game must be 1.2 + EvolutionFix12 + EvolutionContinue12 (the versions in this package)
$bad = @()
foreach ($f in $Need.Keys) {
    $p = Join-Path $Game $f
    if (-not (Test-Path -LiteralPath $p)) { $bad += "$f is missing"; continue }
    $h = Get-Sha1 $p
    if ($h -ne $Need[$f]) { $bad += "$f has SHA1 $h (expected $($Need[$f]))" }
}
if ($bad.Count) {
    Write-Host ''
    Write-Host 'This game folder does not match the 3DS build:' -ForegroundColor Red
    $bad | ForEach-Object { Write-Host "  $_" }
    Write-Host ''
    Write-Host 'Install PC\EvolutionFix12.zip and then PC\EvolutionContinue12.zip (both in this package)'
    Write-Host 'into the game folder first - see README.txt.'
    exit 1
}

# 2. the 3DS program
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$src3 = Join-Path (Split-Path -Parent $here) '3ds\evolution'
$dst  = Join-Path $SD '3ds\evolution'
New-Item -ItemType Directory -Force -Path $dst | Out-Null
$copied = 0
function Copy-IfChanged([string]$From, [string]$To) {
    if (Test-Path -LiteralPath $To) {
        $a = (Get-Item -LiteralPath $From).Length; $b = (Get-Item -LiteralPath $To).Length
        if ($a -eq $b -and ($a -gt 32MB -or (Get-Sha1 $From) -eq (Get-Sha1 $To))) { return }
    }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $To) | Out-Null
    Copy-Item -LiteralPath $From -Destination $To -Force
    $script:copied++
}
$prog = Join-Path $src3 'evolution.3dsx'
if (Test-Path -LiteralPath (Join-Path $SD '3ds\evolution.3dsx')) {
    Write-Host '3ds\evolution.3dsx (Universal-Updater) is on the card: not adding a second copy of the program.'
}
elseif (Test-Path -LiteralPath $prog) { Copy-IfChanged $prog (Join-Path $dst 'evolution.3dsx') }
else { Write-Host "note: $prog not found - copy evolution.3dsx to the SD card yourself" -ForegroundColor Yellow }

# fonts.bin: the game's dialogs use MS Sans Serif and Arial; converted here from this Windows
Add-Type -TypeDefinition ([IO.File]::ReadAllText((Join-Path $here 'MakeFonts.cs')))
$tmpFonts = [IO.Path]::GetTempFileName()
try {
    [void][EvoFonts]::Make($tmpFonts)
    Copy-IfChanged $tmpFonts (Join-Path $dst 'fonts.bin')
} finally { Remove-Item -LiteralPath $tmpFonts -Force }

# 3. game files -> 3ds\evolution\game (movies: only the 15 fps ones the 3DS build plays)
Write-Host "Copying game files to $dst\game (the first time takes a few minutes)..."
$gameDst = Join-Path $dst 'game'
Get-ChildItem -LiteralPath $Game -Recurse -File | ForEach-Object {
    $rel = $_.FullName.Substring($Game.Length).TrimStart('\')
    $top = $rel.Split('\')[0]
    if ($SkipDirs -contains $top) { return }
    if ($SkipExt -contains $_.Extension.ToLower()) { return }
    if ($top -ieq 'MOVIES') {
        if ($_.Name -notmatch '_15\.smk$') { return }   # the 3DS build plays the 15 fps movies
        if ($_.DirectoryName -ine (Join-Path $Game $top)) {
            # a movie moved into a subfolder (e.g. an intro put aside on the PC): used only when
            # MOVIES itself has none of that name, and put into MOVIES where the game looks
            if (Test-Path -LiteralPath (Join-Path (Join-Path $Game $top) $_.Name)) { return }
            $rel = Join-Path $top $_.Name
        }
    }
    Copy-IfChanged $_.FullName (Join-Path $gameDst $rel)
}

# 4. saves (.evo) next to the program, only those not on the card yet
$saves = 0
Get-ChildItem -LiteralPath $Game -Filter *.evo -File | ForEach-Object {
    $to = Join-Path $dst $_.Name
    if (-not (Test-Path -LiteralPath $to)) { Copy-Item -LiteralPath $_.FullName -Destination $to; $saves++ }
}

Write-Host ''
Write-Host "Done: $copied files copied, $saves saves added, in $dst" -ForegroundColor Green
if (-not (Test-Path -LiteralPath (Join-Path $SD '3ds\dspfirm.cdc'))) {
    Write-Host 'note: 3ds\dspfirm.cdc is not on the card - the game runs without sound until you dump it (see README.txt).' -ForegroundColor Yellow
}
if (Test-Path -LiteralPath (Join-Path $dst 'autotest.txt')) {
    Write-Host 'note: 3ds\evolution\autotest.txt drives scripted test runs - delete it for normal play.' -ForegroundColor Yellow
}
