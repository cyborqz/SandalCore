# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
# GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.

<#
.SYNOPSIS
  Builds the game data Sandal Core needs from YOUR OWN Ashes of Creation install: content.db, the tables, the navigation mesh and the generated sources.

.DESCRIPTION
  Sandal Core ships no game data. This script reads your installed client (the design database CacheDB.dbc and the game's .pak/.utoc containers; they are
  only read) and writes, next to the code and in dist\content (both git-ignored):

    dist\content\content.db                    the game numbers                                  (contentc, from CacheDB.dbc)
    dist\content\artisan_curves.tsv,           profession curves, mount speeds and riders        (mapc, from the game's containers)
      mount_speeds.tsv, mount_riders.tsv
    dist\content\npc_motion.tsv, region_foliage.tsv, roads_raw.tsv, roads.tsv, roads_levels.tsv
    dist\content\fishing_water.tsv           the lakes and rivers of the Riverlands a line can be cast into: outlines and swim volumes with their fishing data   (tools\waterbodies, from the game's containers)
    dist\content\item_names.tsv                the words the items are named with (the Glint kinds, some quest items)   (tools\itemnames, from the game's containers)
    dist\content\node_foliage_types.tsv        the FoliageType assets the towns' layouts name: the component class and the foliage def of each, which decide the trees, plants and stones of a town   (mapc, from the game's containers)
    dist\content\npc_abilities.tsv,          what the creatures that attack with their own animation do: their Blueprints' ability tasks with the conditions they are
      npc_montages.tsv, npc_targeting.tsv      used under, the animation montages' lengths, hit notifies and root motion, and where each ability's hit lands
                                               (tools\npcabilities, from the game's containers and content.db)
    dist\content\npc_moves.tsv                 the walks of the creatures' fights: every movement task of a Blueprint's Combat states, where it walks to, how near it brings
                                               the creature and the conditions it is entered under (tools\npcabilities, from the game's containers)
    dist\content\npc_looks.tsv,              how the people (humanoid NPCs) look and are called: each Blueprint's own look (the game's containers), the appearance records
      npc_appearances.tsv, npc_names.tsv       with their outfits and the display names of the population data (tools\npcabilities, content.db)
    dist\content\npc_trees.tsv                 what each Blueprint's state tree has tasks for (wander, patrol): an NPC whose tree has neither stands at its post (tools\npcabilities)
    dist\content\npc_levels.tsv                the level each pawn Blueprint names for itself: a mob whose spawn records name no level takes it (tools\npcabilities)
    dist\content\town_platforms.bin           the floor of the five towns (two city platform maps)  (mapc, from the game's containers)
    dist\content\town_layout_items.tsv,        the buildings, walls and terraces of the five towns' layouts at the level each town starts at (deploy\citynode_seed.json):
                                               what stands where (a python list from content.db, the townitems step),
      town_layouts.bin                         then their collision geometry (mapc, from the game's containers, the townlayouts step)
    dist\content\area_geom.bin, area_nav.bin   the navigation mesh (combat needs it)             (mapc and aoc_navbuild)
    dist\content\client_config\, zoi_chunks\   the game's Config files and its zone-of-influence grid (read by the generators below)
    the sources the build includes             world\zoi_surface_table.h, node_constants.h, constants_gen.go, region_data.h, garden_defs.h,
                                               region_rects.tsv, the Riverlands' rectangles, and the test fixtures (listed in .gitignore)
    dist\content\aoc.usmap                     a copy of layouts\aoc.usmap, where the tools look for it

  It needs: the game (Steam, or GAME_ROOT / -GameRoot), the .NET 8 SDK (mapc), Go (contentc), Python 3.10+ (the generators), and Visual Studio 2022 Build Tools
  with CMake and vcpkg (aoc_navbuild, built by scripts\build.ps1). The first run fetches CUE4Parse (tools\mapc\fetch_cue4parse.ps1) and restores mapc's NuGet
  packages, so it needs the network once. A full run takes about 10 minutes on a fast PC (the longest step is the map read for the navigation mesh) and up to
  4 GB of memory for any one program; the first build of the C++ libraries (vcpkg) comes on top and can take a long time.

  Every step is skipped when what it reads is unchanged since the last run (a stamp per step in dist\content\.extract), so install.bat and the launchers can call
  this every time. Four steps hold the bytes they read, not the id of the step that wrote them: the navigation mesh step, the longest, reads the map, the towns' floors and
  buildings, the Riverlands' rectangles and where the five towns' nodes stand in content.db; the townlayouts step reads the list the townitems step writes; the waterbodies step
  reads the Riverlands' rectangles; the navbuild step (the builder of the navigation mesh) reads its own sources and the CMake lines that build it. Each runs again when
  one of those changes, not when other game numbers (or a test registration in the CMake files) do. The supported client build is the one of 2026-01-29 (AOCClient-Win64-Shipping.exe
  235,606,624 bytes, CacheDB.dbc 144,085,052 bytes); with another build the script warns and goes on.

.PARAMETER GameRoot
  The game's "Game" folder (the one that holds AOCClient.exe and AOC\). Default: GAME_ROOT, config\paths.json, Steam's libraries, the usual folders.
.PARAMETER Only
  Run only these steps: tools, config, curves, names, foliagetypes, database, region, headers, fixtures, navbuild, roads, townfloors, townitems, townlayouts, npcabilities, waterbodies, navmesh.
.PARAMETER Skip
  Leave these steps out (for example -Skip fixtures when you do not build the tests).
.PARAMETER Force
  Run the selected steps again even if their stamps are current.
.PARAMETER CheckOnly
  Find the game and the tools, say which steps would run, and change nothing.
.PARAMETER Jobs
  Parallel jobs of the C++ build (default: half of the logical processors, at most 8).
.PARAMETER NavThreads
  Threads of the navigation mesh build (default: half of the logical processors, at most 8; the result does not depend on it).
#>
[CmdletBinding()]
param(
    [string]   $GameRoot,
    [string[]] $Only,
    [string[]] $Skip,
    [switch]   $Force,
    [switch]   $CheckOnly,
    [int]      $Jobs = 0,
    [int]      $NavThreads = 0
)

$ErrorActionPreference = 'Stop'
$Only = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })     # powershell -File hands over "a,b" as one string
$Skip = @($Skip | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$repoRoot  = Split-Path $PSScriptRoot -Parent
$distDir   = Join-Path $repoRoot 'dist'
$outDir    = Join-Path $distDir 'content'
$stampDir  = Join-Path $outDir '.extract'
$toolsDir  = Join-Path $distDir 'tools'
$usmapSrc  = Join-Path $repoRoot 'layouts\aoc.usmap'
$mapcDll   = Join-Path $repoRoot 'tools\mapc\bin\Release\net8.0\mapc.dll'
$npcAbilitiesDll = Join-Path $repoRoot 'tools\npcabilities\bin\Release\net8.0\npcabilities.dll'
$itemNamesDll = Join-Path $repoRoot 'tools\itemnames\bin\Release\net8.0\itemnames.dll'
$waterBodiesDll = Join-Path $repoRoot 'tools\waterbodies\bin\Release\net8.0\waterbodies.dll'
$contentc  = Join-Path $toolsDir 'contentc.exe'
$statprog  = Join-Path $toolsDir 'statprog.exe'
$navbuild  = Join-Path $distDir 'Release\aoc_navbuild.exe'
$logFile   = Join-Path $stampDir 'current.log'
$lastLog   = Join-Path $stampDir 'last_run.log'
# The creature kinds that attack with their own animation: container folders of the game's files (the Blueprints and the animation montages beside them), one per family or kind.
# worldd animates exactly the Blueprints this reads; a kind that is not listed keeps its single swing.
# from PR #10 by MrJambix: every family under Beast, Humanoid and Monster (not one folder per kind any more), and the cultists
$NpcFolders = @('AOC/Content/DesignAssets/Population/NPC/Beast', 'AOC/Content/DesignAssets/Population/NPC/Humanoid', 'AOC/Content/DesignAssets/Population/NPC/Monster',
               # the bandits (raiders, captains, archers, mages, healers: their Blueprints, trees and animation montages) and the one raider montage that lives beside the raider's animations
               'AOC/Content/DesignAssets/Population/NPC/PCRaces/Bandits', 'AOC/Content/Characters/NPC/Human/BanditRaider', 'AOC/Content/DesignAssets/Population/NPC/PCRaces/Cultists',
               # the Summoner's pets (not under the families above)
               'AOC/Content/DesignAssets/Population/NPC/TestNPCs/Pets')
# The folders whose montages also export the time of their animation end notify (the montage table's anim_end): where an ability's task is done and its cooldowns start (the bandits' and the Ocular's).
# The other creatures' abilities are done when their montage is over.
$NpcAnimEndFolders = @('AOC/Content/DesignAssets/Population/NPC/PCRaces/Bandits', 'AOC/Content/Characters/NPC/Human/BanditRaider', 'AOC/Content/DesignAssets/Population/NPC/Monster/Aberration/Beholder')
# The folders whose creature Blueprints are read for what they notice and how far they follow (their intelligence component): every creature of the population, animated or not.
$NpcSensesFolders = @('AOC/Content/DesignAssets/Population')
# The string tables that an item's name points at in the design data (an ItemName that is a table entry, not a text of its own): read into item_names.tsv, which contentc puts into the item records.
$StringTables = @('AOC/Content/UI_Kit/Items.uasset')

# The client build this code was made for (the player's own files are only compared by size).
$Supported = @{ ExeBytes = 235606624; DbcBytes = 144085052; Date = '2026-01-29' }
$ExeRel  = 'AOC\Binaries\Win64\AOCClient-Win64-Shipping.exe'
$DbcRel  = 'AOC\Plugins\DesignDataPlugin\Generated\Client\CacheDB.dbc'
$PaksRel = 'AOC\Content\Paks'

$cores = [Environment]::ProcessorCount
if ($Jobs -le 0)       { $Jobs = [Math]::Max(2, [Math]::Min(8, [int]($cores / 2))) }
if ($NavThreads -le 0) { $NavThreads = [Math]::Max(2, [Math]::Min(8, [int]($cores / 2))) }

# ---------------------------------------------------------------------------------------------------------------------
# Output
# ---------------------------------------------------------------------------------------------------------------------
function Write-Log([string]$text) {
    if (-not $CheckOnly -and (Test-Path -LiteralPath $stampDir)) { try { Add-Content -LiteralPath $logFile -Value $text -Encoding ASCII } catch { } }
}
function Say([string]$text, [string]$color = '') {
    if ($color) { Write-Host $text -ForegroundColor $color } else { Write-Host $text }
    Write-Log $text
}
function Fail([string]$text, [string[]]$hint = @()) {
    Say "ERROR: $text" 'Red'
    foreach ($h in $hint) { Say "       $h" 'Yellow' }
    exit 1
}
function Format-Seconds([double]$s) { if ($s -ge 90) { '{0:N1} min' -f ($s / 60) } else { '{0:N1} s' -f $s } }

# ---------------------------------------------------------------------------------------------------------------------
# Hashes (the stamps)
# ---------------------------------------------------------------------------------------------------------------------
$sha = [System.Security.Cryptography.SHA256]::Create()
function Get-TextHash([string]$text) {
    ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($text))) -replace '-', '').ToLower()
}
function Get-FileSha([string]$path) {
    ([BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($path))) -replace '-', '').ToLower()
}
$codeHashCache = @{}
# One hash over the files under the given repo-relative folders or files. Build products, tests, notes and the files this script writes are left out.
function Get-CodeHash([string[]]$paths) {
    $key = $paths -join '|'
    if ($codeHashCache.ContainsKey($key)) { return $codeHashCache[$key] }
    $lines = New-Object System.Collections.Generic.List[string]
    foreach ($p in $paths) {
        $full = Join-Path $repoRoot $p
        if (-not (Test-Path -LiteralPath $full)) { $lines.Add("$p missing"); continue }
        $files = if ((Get-Item -LiteralPath $full).PSIsContainer) {
            Get-ChildItem -LiteralPath $full -Recurse -File | Where-Object { $_.FullName -notmatch '\\(bin|obj|__pycache__)\\' -and $_.Name -notmatch '_test\.go$|\.md$|\.pyc$|^region_rects\.tsv$' }
        } else { Get-Item -LiteralPath $full }
        foreach ($f in ($files | Sort-Object FullName)) {
            $rel = $f.FullName.Substring($repoRoot.Length).TrimStart('\')
            $lines.Add("$rel $(Get-FileSha $f.FullName)")
        }
    }
    $h = Get-TextHash ($lines -join "`n")
    $codeHashCache[$key] = $h
    return $h
}

# ---------------------------------------------------------------------------------------------------------------------
# The game
# ---------------------------------------------------------------------------------------------------------------------
# $candidate may be the "Game" folder, its parent, or the client's exe.
function Resolve-GameRoot([string]$candidate) {
    if (-not $candidate) { return $null }
    $c = $candidate.Trim().Trim('"').TrimEnd('\', '/')
    if ($c -match '(?i)\.exe$') {            # Game\AOC\Binaries\Win64\x.exe -> Game
        $c = Split-Path (Split-Path (Split-Path (Split-Path $c -Parent) -Parent) -Parent) -Parent
    }
    foreach ($try in @($c, (Join-Path $c 'Game'))) {
        if ($try -and (Test-Path -LiteralPath (Join-Path $try $PaksRel)) -and (Test-Path -LiteralPath (Join-Path $try $DbcRel))) { return [IO.Path]::GetFullPath($try).TrimEnd('') }
    }
    return $null
}

function Get-RegistryString([string]$path, [string]$name) {
    try { return [string](Get-ItemProperty -LiteralPath $path -Name $name -ErrorAction Stop).$name } catch { return '' }
}

function Find-GameRoot {
    if ($GameRoot) {
        $r = Resolve-GameRoot $GameRoot
        if (-not $r) {
            Fail "-GameRoot '$GameRoot' is not the game's folder (it has no $PaksRel and no $DbcRel)." @(
                'Give the folder that holds AOCClient.exe and the AOC folder (the Game folder of the install), not the launcher folder.',
                'If the install is incomplete, let Steam verify the game files, then run this again.',
                'More: README.md, "Getting started", "If something goes wrong".')
        }
        return [pscustomobject]@{ Path = $r; Via = '-GameRoot' }
    }
    $candidates = New-Object System.Collections.Generic.List[object]
    function Add-Candidate([string]$path, [string]$via) { $candidates.Add([pscustomobject]@{ Path = $path; Via = $via }) }
    if ($env:GAME_ROOT) { Add-Candidate $env:GAME_ROOT 'GAME_ROOT' }
    foreach ($cfg in @((Join-Path $repoRoot 'config\paths.json'), (Join-Path $repoRoot 'dist\Release\config\paths.json'))) {
        if (Test-Path -LiteralPath $cfg) {
            try { $exe = (Get-Content -LiteralPath $cfg -Raw | ConvertFrom-Json).game_executable; if ($exe) { Add-Candidate ([string]$exe) 'game_executable in paths.json' } } catch { }
        }
    }
    # Steam: its install folder and every library in libraryfolders.vdf (the launcher's Auto-Detect looks in the same places)
    $libs = New-Object System.Collections.Generic.List[string]
    foreach ($pair in @(@('HKCU:\Software\Valve\Steam', 'SteamPath'), @('HKLM:\SOFTWARE\Valve\Steam', 'InstallPath'), @('HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'InstallPath'))) {
        $v = Get-RegistryString $pair[0] $pair[1]
        if (-not $v) { continue }
        $v = $v -replace '/', '\'
        $libs.Add($v)
        $vdf = Join-Path $v 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            foreach ($line in (Get-Content -LiteralPath $vdf)) {
                if ($line -match '"path"\s+"([^"]+)"') { $libs.Add(($Matches[1] -replace '\\', '\')) }
            }
        }
    }
    foreach ($l in $libs) { Add-Candidate (Join-Path $l 'steamapps\common\Ashes of Creation\Game') 'a Steam library' }
    # the usual folders on every fixed drive
    foreach ($d in [IO.DriveInfo]::GetDrives()) {
        if ($d.DriveType -ne 'Fixed') { continue }
        $root = $d.Name.TrimEnd('\')
        foreach ($sub in @('', '\Program Files (x86)\Steam', '\Steam', '\Games', '\Ashes of Creation', '\AshesOfCreation')) {
            Add-Candidate "$root$sub\steamapps\common\Ashes of Creation\Game" 'a usual folder'
            Add-Candidate "$root$sub\Game" 'a usual folder'
            Add-Candidate "$root$sub" 'a usual folder'
        }
    }
    foreach ($c in $candidates) {
        $r = Resolve-GameRoot $c.Path
        if ($r) { return [pscustomobject]@{ Path = $r; Via = $c.Via } }
    }
    return $null
}

# ---------------------------------------------------------------------------------------------------------------------
# Tools
# ---------------------------------------------------------------------------------------------------------------------
function Find-Exe([string]$name, [string[]]$extra = @()) {
    $c = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($c) { return $c.Source }
    foreach ($e in $extra) { if (Test-Path -LiteralPath $e) { return $e } }
    return $null
}

function Find-Python {
    foreach ($try in @('python', 'py')) {
        $c = Get-Command $try -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $c) { continue }
        [string[]]$prefix = @()
        if ($try -eq 'py') { $prefix = @('-3') }
        $oldPref = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try {
            $pyArgs = @($prefix) + @('-c', 'import sys; print(sys.version_info[0], sys.version_info[1])')
            $res = @(& $c.Source @pyArgs 2>$null)
            $code = $LASTEXITCODE
            $v = if ($res.Count -gt 0) { [string]$res[0] } else { '' }
            if ($code -eq 0 -and $v -match '^(\d+) (\d+)$' -and ([int]$Matches[1] -gt 3 -or ([int]$Matches[1] -eq 3 -and [int]$Matches[2] -ge 10))) {
                return [pscustomobject]@{ Exe = $c.Source; Prefix = $prefix; Version = ($v -replace ' ', '.') }
            }
        } catch { } finally { $ErrorActionPreference = $oldPref }
    }
    return $null
}

function Find-DotnetSdk8 {
    $dn = Find-Exe 'dotnet' @("$env:ProgramFiles\dotnet\dotnet.exe")
    if (-not $dn) { return $null }
    foreach ($s in @(& $dn --list-sdks 2>$null)) { if ($s -match '^(\d+)\.' -and [int]$Matches[1] -eq 8) { return $dn } }
    return $null
}

# Quote one argument for a Windows command line.
function ConvertTo-ArgText([string]$a) {
    if ($a -eq '') { return '""' }
    if ($a -notmatch '[\s"]') { return $a }
    $q = $a -replace '(\\*)"', '$1$1\"'
    $q = $q -replace '(\\+)$', '$1$1'
    return '"' + $q + '"'
}

function Show-NewText([string]$path, [long]$pos) {
    if (-not (Test-Path -LiteralPath $path)) { return $pos }
    $fs = $null
    try {
        $fs = New-Object IO.FileStream($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
        if ($fs.Length -le $pos) { return $pos }
        [void]$fs.Seek($pos, [IO.SeekOrigin]::Begin)
        $buf = New-Object byte[] ([int]($fs.Length - $pos))
        $n = $fs.Read($buf, 0, $buf.Length)
        $text = [Text.Encoding]::UTF8.GetString($buf, 0, $n)
        if ($text) { Write-Host -NoNewline $text; Write-Log $text.TrimEnd("`r", "`n") }
        return $pos + $n
    } finally { if ($fs) { $fs.Dispose() } }
}

$script:stepPeak = [long]0
# Runs a program, shows its output as it comes, returns its exit code; the peak working set of the biggest program of a step is kept for the summary.
function Invoke-Tool {
    param([string]$Exe, [string[]]$Arguments = @(), [string]$WorkDir = $repoRoot, [string]$Name = 'tool')
    $so = Join-Path $stampDir "$Name.out.txt"
    $se = Join-Path $stampDir "$Name.err.txt"
    Remove-Item -Force -ErrorAction SilentlyContinue $so, $se
    $argText = ($Arguments | ForEach-Object { ConvertTo-ArgText $_ }) -join ' '
    Write-Log ("> $Exe $argText")
    $p = Start-Process -FilePath $Exe -ArgumentList $argText -WorkingDirectory $WorkDir -RedirectStandardOutput $so -RedirectStandardError $se -NoNewWindow -PassThru
    $null = $p.Handle                 # keeps the exit code readable (Windows PowerShell 5.1)
    $peak = [long]0
    $po = [long]0; $pe = [long]0
    while (-not $p.HasExited) {
        Start-Sleep -Milliseconds 500
        try { $p.Refresh(); if ($p.PeakWorkingSet64 -gt $peak) { $peak = $p.PeakWorkingSet64 } } catch { }
        $po = Show-NewText $so $po
        $pe = Show-NewText $se $pe
    }
    $p.WaitForExit()
    $po = Show-NewText $so $po
    $pe = Show-NewText $se $pe
    $code = $p.ExitCode
    $p.Dispose()
    if ($peak -gt $script:stepPeak) { $script:stepPeak = $peak }
    return [int]$code
}

function Invoke-Checked([string]$Exe, [string[]]$Arguments, [string]$Name, [string]$WorkDir = $repoRoot) {
    $code = Invoke-Tool -Exe $Exe -Arguments $Arguments -WorkDir $WorkDir -Name $Name
    if ($code -ne 0) { throw "$Name failed (exit code $code)" }
}

function Assert-Files([string[]]$rel, [string]$why) {
    foreach ($r in $rel) {
        if (-not (Test-Path -LiteralPath (Join-Path $repoRoot $r))) { throw "$r is missing ($why)" }
    }
}

# ---------------------------------------------------------------------------------------------------------------------
# Start
# ---------------------------------------------------------------------------------------------------------------------
if (-not $CheckOnly) {      # -CheckOnly changes nothing: no folder, no log
    New-Item -ItemType Directory -Force -Path $stampDir | Out-Null
    Set-Content -LiteralPath $logFile -Value ("extract_game_data.ps1 " + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss')) -Encoding ASCII
}

$found = Find-GameRoot
if (-not $found) {
    Fail 'The Ashes of Creation client was not found on this PC.' @(
        'Sandal Core builds its game data from your own installed copy of the game (the game files are only read).',
        'It looked at: -GameRoot, the GAME_ROOT variable, game_executable in config\paths.json, the Steam libraries (libraryfolders.vdf) and the usual folders on every fixed drive.',
        'Install the game (Steam), or tell the script where it is and run this again:',
        '    install.bat -GameRoot "D:\...\steamapps\common\Ashes of Creation\Game"',
        '-GameRoot counts for that run only. To keep it for install.bat and the launchers, set GAME_ROOT once and open a new window:',
        '    setx GAME_ROOT "D:\...\steamapps\common\Ashes of Creation\Game"',
        '(the folder that holds AOCClient.exe and the AOC folder).',
        'More: README.md, "Getting started", "If something goes wrong".')
}
$game = $found.Path
$gameExe  = Join-Path $game $ExeRel
$gameDbc  = Join-Path $game $DbcRel
$gamePaks = Join-Path $game $PaksRel
$exeLen = -1; $exeTicks = 0
if (Test-Path -LiteralPath $gameExe) { $it = Get-Item -LiteralPath $gameExe; $exeLen = $it.Length; $exeTicks = $it.LastWriteTimeUtc.Ticks }
$dbcItem = Get-Item -LiteralPath $gameDbc
$dbcLen = $dbcItem.Length
Say "Game folder : $game (found through $($found.Via))"
if (($exeLen -eq $Supported.ExeBytes) -and ($dbcLen -eq $Supported.DbcBytes)) {
    Say ("Client build: supported ({0}; exe {1:N0} bytes, CacheDB.dbc {2:N0} bytes)" -f $Supported.Date, $exeLen, $dbcLen)
} else {
    Say ("WARNING: this client is not the build this code was made for ({0}: exe {1:N0} bytes, CacheDB.dbc {2:N0} bytes; yours: exe {3:N0}, CacheDB.dbc {4:N0})." -f `
        $Supported.Date, $Supported.ExeBytes, $Supported.DbcBytes, $exeLen, $dbcLen) 'Yellow'
    Say '         The data may be wrong or a step may fail (README.md, "The game data", "After a game patch").' 'Yellow'
}

# what identifies the player's game files: names, sizes and write times of the containers, the exe and the design database
$paks = Get-ChildItem -LiteralPath $gamePaks -File | Sort-Object Name | ForEach-Object { '{0} {1} {2}' -f $_.Name, $_.Length, $_.LastWriteTimeUtc.Ticks }
$gameId = Get-TextHash (($paks -join "`n") + "`n" + ('exe {0} {1}' -f $exeLen, $exeTicks) + "`n" + ('dbc {0} {1}' -f $dbcLen, $dbcItem.LastWriteTimeUtc.Ticks))

$python = Find-Python
$dotnet = Find-DotnetSdk8
$go     = Find-Exe 'go' @('C:\Program Files\Go\bin\go.exe')
$missing = @()
if (-not $python) { $missing += 'Python 3.10 or newer (python on PATH)' }
if (-not $dotnet) { $missing += 'the .NET 8 SDK (dotnet)' }
if (-not $go)     { $missing += 'Go (go on PATH)' }
if (-not (Test-Path -LiteralPath $usmapSrc)) { $missing += 'layouts\aoc.usmap (part of the repository)' }
if ($missing.Count -gt 0) {
    Fail ('Missing: ' + ($missing -join '; ') + '.') @(
        'Run install.bat to install what is missing, open a new window (so the new PATH applies), then run this again.',
        'More: README.md, "Getting started", "What you need".')
}
Say ("Tools       : Python {0}, .NET SDK, Go; {1} jobs for C++, {2} threads for the navigation mesh" -f $python.Version, $Jobs, $NavThreads)

# ---------------------------------------------------------------------------------------------------------------------
# The steps
# ---------------------------------------------------------------------------------------------------------------------
function Get-CodeMapc     { Get-CodeHash @('tools\mapc') }
function Get-CodeContentc { Get-CodeHash @('services\cmd\contentc', 'services\internal\content', 'services\internal\designdb', 'services\internal\usmap', 'services\internal\aocexpr', 'services\internal\chardef', 'services\internal\statprog', 'services\go.mod', 'services\go.sum') }
function Get-CodeNpcAbilities { Get-CodeHash @('tools\npcabilities') }
function Get-CodeItemNames { Get-CodeHash @('tools\itemnames') }
function Get-CodeWaterBodies { Get-CodeHash @('tools\waterbodies') }
function Get-CodeGens     { Get-CodeHash @('tools\capture\gen_zoi_surface.py', 'tools\capture\gen_region_rects.py', 'tools\capture\gen_region.py', 'tools\capture\gen_node_constants.py', 'tools\capture\gen_gm_garden.py', 'tools\capture\gen_tooltips.py', 'tools\worldd\gen_gear_fixture.py', 'tools\worldd\gen_talent_fixture.py') }
# The CMake lines that build aoc_navbuild: server\worldd\CMakeLists.txt from its first line to the end of the aoc_navbuild block (find_package, Recast and Detour, the nav sources of worldd_nav, the
# executable), and, after it, what can still change those three targets: a command whose first argument is aoc_navbuild, worldd_nav or recast_detour (target_sources, target_link_libraries,
# set_property(TARGET ...) and the like; the name may stand on the line after the opening parenthesis), and a command that sets a flag for every target of the file (add_compile_definitions,
# include_directories, set(CMAKE_CXX_FLAGS ...): CMake applies them to a target made before them too).  What else follows (worldd_core's file list, the other programs and the test
# registrations) cannot change the builder, so an edit there leaves the step and the navigation mesh current.  A file in which the end of the block is not found counts whole: an edit
# anywhere runs the steps again.  The file is read as statements (a statement runs to the line where its parentheses close), without line ends, so a checkout's CRLF or LF does not matter.
# scripts\test_extract_keys.ps1 holds the cases.
function Get-NavCMakeLines {
    $file = Join-Path $repoRoot 'server\worldd\CMakeLists.txt'
    if (-not (Test-Path -LiteralPath $file)) { return 'server\worldd\CMakeLists.txt missing' }
    $stmts = New-Object System.Collections.Generic.List[string]
    $buf = New-Object System.Collections.Generic.List[string]
    $depth = 0
    foreach ($line in [IO.File]::ReadAllLines($file)) {
        $code = ($line -replace '"(?:[^"\\]|\\.)*"', '""') -replace '#.*$', ''      # (the parentheses of a string or a comment do not count)
        $buf.Add($line)
        $depth += [regex]::Matches($code, '\(').Count - [regex]::Matches($code, '\)').Count
        if ($depth -le 0) { $stmts.Add(($buf -join "`n")); $buf.Clear(); $depth = 0 }
    }
    if ($buf.Count -gt 0) { $stmts.Add(($buf -join "`n")) }
    $end = -1
    for ($i = 0; $i -lt $stmts.Count; $i++) { if ($stmts[$i] -match '(?m)^\s*set_target_properties\(\s*aoc_navbuild\b') { $end = $i; break } }
    if ($end -lt 0) { return ($stmts -join "`n") }
    $later = '^\s*(?:(?:add_definitions|add_compile_definitions|add_compile_options|add_link_options|include_directories|link_directories|link_libraries|cmake_policy)\(|set\(\s*CMAKE_|list\(\s*APPEND\s+CMAKE_|(?:target_\w+|set_target_properties|set_property|add_dependencies)\(\s*(?:TARGET\s+)?(?:aoc_navbuild|worldd_nav|recast_detour)\b)'
    $keep = New-Object System.Collections.Generic.List[string]
    for ($i = 0; $i -lt $stmts.Count; $i++) {
        if ($i -le $end -or $stmts[$i] -match $later) { $keep.Add($stmts[$i]) }
    }
    return ($keep -join "`n")
}
function Get-CodeNav      { (Get-CodeHash @('server\worldd\nav', 'server\worldd\world\town_platform.cpp', 'server\worldd\world\town_platform.h', 'third_party\recastnavigation', 'CMakeLists.txt', 'vcpkg.json')) + ' ' + (Get-TextHash (Get-NavCMakeLines)) }     # aoc_navbuild links the towns' platform code from world\ as well as nav\
# The level each node starts at in the server's seed file (deploy\citynode_seed.json): the towns' buildings are listed at those levels (tools\capture\gen_town_layouts.py), so a change of a
# level there changes the list and the navigation mesh.  Only "nodes" counts: the workshops and the comment do not change what the map holds.
function Get-SeedLevels {
    $path = Join-Path $repoRoot 'deploy\citynode_seed.json'
    if (-not (Test-Path -LiteralPath $path)) { return 'no seed file' }
    try { $seed = [IO.File]::ReadAllText($path) | ConvertFrom-Json } catch { return 'seed file unreadable' }
    $pairs = New-Object System.Collections.Generic.List[string]
    if ($seed.nodes) { foreach ($p in $seed.nodes.PSObject.Properties) { $pairs.Add(('{0}={1}' -f $p.Name, $p.Value.level)) } }
    return (($pairs | Sort-Object) -join ';')
}
function Get-CodeLayouts  { (Get-CodeHash @('tools\capture\gen_town_layouts.py')) + ' ' + (Get-SeedLevels) }
# The bytes of a file an earlier step writes (and "missing" when it is not there: the step then runs and says what is wrong).
function Get-FileBytesId([string]$rel) {
    $full = Join-Path $repoRoot $rel
    if (Test-Path -LiteralPath $full) { return "$rel $(Get-FileSha $full)" }
    return "$rel missing"
}
# The navigation mesh step reads, of what other steps write, the Riverlands' rectangles (tools\mapc\region_rects.tsv), the towns' buildings (town_layouts.bin) and, in content.db, the
# rows of city_node (aoc_navbuild stands the towns' floors at the nodes; scripts\nav_inputs.py prints them). It reads nothing else of content.db. Its id holds those bytes and rows,
# not the ids of the steps that write them: those ids change with every change of content.db (a new ability), the files and rows they write mostly do not, and the step takes
# 8 minutes or more.
function Get-NodeRowsHash {
    $db = Join-Path $outDir 'content.db'
    if (Test-Path -LiteralPath $db) {
        $oldPref = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try {
            $pyArgs = @($python.Prefix) + @('-I', (Join-Path $PSScriptRoot 'nav_inputs.py'), $db)
            $rows = @(& $python.Exe @pyArgs 2>$null)
            if ($LASTEXITCODE -eq 0) { return Get-TextHash ($rows -join "`n") }
        } catch { } finally { $ErrorActionPreference = $oldPref }
    }
    return 'no node rows ' + [guid]::NewGuid()      # unreadable: never equal to a record, so the step runs (and says what is wrong)
}
function Get-NavmeshInputs {
    $parts = New-Object System.Collections.Generic.List[string]
    foreach ($rel in @('tools\mapc\region_rects.tsv', 'dist\content\town_layouts.bin')) {
        $full = Join-Path $repoRoot $rel
        $parts.Add($(if (Test-Path -LiteralPath $full) { "$rel $(Get-FileSha $full)" } else { "$rel missing" }))
    }
    $parts.Add('city_node ' + (Get-NodeRowsHash))
    return ($parts -join "`n")
}
$ids = @{}

# A step's id says what its output is a function of: the player's game files, the code that makes it and the ids of the steps it reads. Three steps are the exception: they hold the
# bytes they read from an earlier step's file, so a step that runs again and writes the same bytes leaves them current. The navigation mesh step holds the bytes of two files and the node
# rows of content.db (above); townlayouts holds the bytes of the list that townitems writes (town_layout_items.tsv: the list is made from content.db, and most changes of content.db leave
# it as it was); waterbodies holds the bytes of the Riverlands' rectangles (tools\mapc\region_rects.tsv, which the region step writes: it reads nothing else from the steps before it).
# What each of the other steps would need to hold the bytes it reads from content.db, and why they keep the database step's id, is in the README's section on the game data.
# The ids of those three are asked for again each time, not kept: the steps before them write the files they read while the script runs.
function Get-Id([string]$step) {
    if ($ids.ContainsKey($step)) { return $ids[$step] }
    $usmap = Get-FileSha $usmapSrc
    $v = switch ($step) {
        'config'   { Get-TextHash ("config $gameId $usmap " + (Get-CodeMapc)) }
        'curves'   { Get-TextHash ("curves $gameId $usmap " + (Get-CodeMapc)) }
        'names'    { Get-TextHash ("names $gameId $usmap " + (Get-CodeMapc) + (Get-CodeItemNames) + ($StringTables -join ';')) }
        'foliagetypes' { Get-TextHash ("foliagetypes $gameId $usmap " + (Get-CodeMapc)) }
        'database' { Get-TextHash ("database $gameId $usmap " + (Get-CodeContentc) + (Get-Id 'config') + (Get-Id 'curves') + (Get-Id 'names') + (Get-Id 'foliagetypes')) }
        'region'   { Get-TextHash ("region $gameId $usmap " + (Get-CodeMapc) + (Get-CodeGens) + (Get-Id 'database')) }
        'headers'  { Get-TextHash ("headers " + (Get-CodeGens) + (Get-Id 'config') + (Get-Id 'region')) }
        'fixtures' { Get-TextHash ("fixtures " + (Get-CodeGens) + (Get-CodeContentc) + (Get-Id 'database')) }
        'navbuild' { Get-TextHash ("navbuild " + (Get-CodeNav)) }
        'roads'    { Get-TextHash ("roads $gameId $usmap " + (Get-CodeMapc) + (Get-CodeContentc) + (Get-Id 'region')) }
        'townfloors' { Get-TextHash ("townfloors $gameId $usmap " + (Get-CodeMapc)) }
        'townitems' { Get-TextHash ("townitems " + (Get-CodeLayouts) + (Get-Id 'database')) }
        'townlayouts' { Get-TextHash ("townlayouts $gameId $usmap " + (Get-CodeMapc) + (Get-FileBytesId 'dist\content\town_layout_items.tsv')) }
        'npcabilities' { Get-TextHash ("npcabilities $gameId $usmap " + (Get-CodeMapc) + (Get-CodeNpcAbilities) + ($NpcFolders -join ';') + ($NpcAnimEndFolders -join ';') + ($NpcSensesFolders -join ';') + (Get-Id 'database')) }
        'waterbodies' { Get-TextHash ("waterbodies $gameId $usmap " + (Get-CodeMapc) + (Get-CodeWaterBodies) + (Get-FileBytesId 'tools\mapc\region_rects.tsv')) }
        'navmesh'  { Get-TextHash ("navmesh $gameId $usmap " + (Get-CodeMapc) + (Get-Id 'navbuild') + (Get-Id 'townfloors') + (Get-NavmeshInputs)) }
    }
    if (@('navmesh', 'townlayouts', 'waterbodies') -notcontains $step) { $ids[$step] = $v }      # asked for again each time: the steps before them write what they read while the script runs
    return $v
}

function Get-Stamp([string]$step) {
    $f = Join-Path $stampDir "$step.json"
    if (-not (Test-Path -LiteralPath $f)) { return $null }
    try { return Get-Content -LiteralPath $f -Raw | ConvertFrom-Json } catch { return $null }
}

function Test-Current($s) {
    if ($s.Always) { return $false }
    $st = Get-Stamp $s.Name
    if (-not $st -or $st.inputs -ne (Get-Id $s.Name)) { return $false }
    foreach ($o in $s.Outputs) {
        $p = Join-Path $repoRoot $o
        if (-not (Test-Path -LiteralPath $p)) { return $false }
        $it = Get-Item -LiteralPath $p
        if (-not $it.PSIsContainer -and $it.Length -eq 0) { return $false }
    }
    return $true
}

$steps = @(
    @{ Name = 'tools'; Title = 'Build mapc (.NET) and contentc (Go)'; Always = $true; Outputs = @(); Run = {
        $fetch = Join-Path $repoRoot 'tools\mapc\fetch_cue4parse.ps1'
        if (-not (Test-Path -LiteralPath (Join-Path $repoRoot 'third_party\CUE4Parse\CUE4Parse\CUE4Parse.csproj'))) {
            if ($env:SANDAL_CUE4PARSE_DIR) { Say "Copying CUE4Parse from $($env:SANDAL_CUE4PARSE_DIR) ..." } else { Say 'Fetching CUE4Parse (the pinned commit; needs git and the network) ...' }
            Invoke-Checked 'powershell.exe' @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $fetch) 'fetch_cue4parse'
        }
        $env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'; $env:DOTNET_NOLOGO = '1'
        Invoke-Checked $dotnet @('build', '-c', 'Release', (Join-Path $repoRoot 'tools\mapc'), '-v', 'q', '-nologo', '-nodeReuse:false', '-p:UseSharedCompilation=false') 'dotnet_build'
        Assert-Files @('tools\mapc\bin\Release\net8.0\mapc.dll') 'the mapc build did not produce it'
        Invoke-Checked $dotnet @('build', '-c', 'Release', (Join-Path $repoRoot 'tools\npcabilities'), '-v', 'q', '-nologo', '-nodeReuse:false', '-p:UseSharedCompilation=false') 'dotnet_build_npcabilities'
        Assert-Files @('tools\npcabilities\bin\Release\net8.0\npcabilities.dll') 'the npcabilities build did not produce it'
        Invoke-Checked $dotnet @('build', '-c', 'Release', (Join-Path $repoRoot 'tools\itemnames'), '-v', 'q', '-nologo', '-nodeReuse:false', '-p:UseSharedCompilation=false') 'dotnet_build_itemnames'
        Assert-Files @('tools\itemnames\bin\Release\net8.0\itemnames.dll') 'the itemnames build did not produce it'
        Invoke-Checked $dotnet @('build', '-c', 'Release', (Join-Path $repoRoot 'tools\waterbodies'), '-v', 'q', '-nologo', '-nodeReuse:false', '-p:UseSharedCompilation=false') 'dotnet_build_waterbodies'
        Assert-Files @('tools\waterbodies\bin\Release\net8.0\waterbodies.dll') 'the waterbodies build did not produce it'
        New-Item -ItemType Directory -Force -Path $toolsDir | Out-Null
        $svc = Join-Path $repoRoot 'services'
        Invoke-Checked $go @('build', '-trimpath', '-buildvcs=false', '-o', $contentc, './cmd/contentc') 'go_build_contentc' $svc
        Invoke-Checked $go @('build', '-trimpath', '-buildvcs=false', '-o', $statprog, './internal/statprog/cmd/statprog') 'go_build_statprog' $svc
    } },
    @{ Name = 'config'; Title = "Export the game's Config files and copy aoc.usmap"; Outputs = @('dist\content\client_config\DefaultCombat.ini', 'dist\content\client_config\DefaultAoCRecordConstants.ini', 'dist\content\aoc.usmap'); Run = {
        Assert-Files @('tools\mapc\bin\Release\net8.0\mapc.dll') 'run the tools step first'
        Copy-Item -Force -LiteralPath $usmapSrc -Destination (Join-Path $outDir 'aoc.usmap')
        Invoke-Checked $dotnet @($mapcDll, 'export-config', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir) 'mapc_export_config'
    } },
    @{ Name = 'curves'; Title = 'Read the profession curves and the mounts from the game containers (mapc)'; Outputs = @('dist\content\artisan_curves.tsv', 'dist\content\mount_speeds.tsv', 'dist\content\mount_riders.tsv'); Run = {
        Assert-Files @('tools\mapc\bin\Release\net8.0\mapc.dll') 'run the tools step first'
        $common = @('--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir)
        Invoke-Checked $dotnet (@($mapcDll, 'artisan-curves') + $common) 'mapc_artisan_curves'
        Invoke-Checked $dotnet (@($mapcDll, 'mount-speeds') + $common) 'mapc_mount_speeds'
    } },
    @{ Name = 'names'; Title = "Read the words the items are named with from the game containers (itemnames; a few seconds)"; Outputs = @('dist\content\item_names.tsv'); Run = {
        Assert-Files @('tools\itemnames\bin\Release\net8.0\itemnames.dll') 'run the tools step first'
        $nameArgs = @($itemNamesDll, 'read', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir)
        foreach ($t in $StringTables) { $nameArgs += @('--table', $t) }
        Invoke-Checked $dotnet $nameArgs 'itemnames_read'
    } },
    @{ Name = 'foliagetypes'; Title = "Read the FoliageType assets the towns' layouts name from the game containers (mapc; a few seconds)"; Outputs = @('dist\content\node_foliage_types.tsv'); Run = {
        Assert-Files @('tools\mapc\bin\Release\net8.0\mapc.dll') 'run the tools step first'
        Invoke-Checked $dotnet @($mapcDll, 'node-foliage-types', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir) 'mapc_node_foliage_types'
    } },
    @{ Name = 'database'; Title = 'Build content.db from CacheDB.dbc (contentc)'; Outputs = @('dist\content\content.db'); Run = {
        Assert-Files @('dist\tools\contentc.exe', 'dist\content\client_config\DefaultCombat.ini', 'dist\content\artisan_curves.tsv', 'dist\content\item_names.tsv', 'dist\content\node_foliage_types.tsv') 'run the tools, config, curves, names and foliagetypes steps first'
        $savedLimit = $env:GOMEMLIMIT
        if (-not $env:GOMEMLIMIT) { $env:GOMEMLIMIT = '3GiB' }     # contentc peaks at 4.4 GB without it and at 2.9 GB with it, in the same time
        try {
            Invoke-Checked $contentc @('--dbc', $gameDbc, '--usmap', (Join-Path $outDir 'aoc.usmap'), '--config', (Join-Path $outDir 'client_config'),
                '--artisan-curves', (Join-Path $outDir 'artisan_curves.tsv'), '--item-names', (Join-Path $outDir 'item_names.tsv'), '--foliage-types', (Join-Path $outDir 'node_foliage_types.tsv'),
                '--out', (Join-Path $outDir 'content.db')) 'contentc'
        } finally { $env:GOMEMLIMIT = $savedLimit }
    } },
    @{ Name = 'region'; Title = "Read the zone-of-influence grid and cut the Riverlands' rectangles"; Outputs = @('dist\content\zoi_chunks', 'fixtures\region\riverlands_rects.json', 'fixtures\region\riverlands_zoi_rects.json', 'server\worldd\spawns\region_data.h', 'tools\mapc\region_rects.tsv'); Run = {
        Assert-Files @('dist\content\content.db', 'tools\mapc\bin\Release\net8.0\mapc.dll') 'run the earlier steps first'
        Invoke-Checked $dotnet @($mapcDll, 'export-zoi', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir) 'mapc_export_zoi'
        $gen = Join-Path $repoRoot 'tools\capture'
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $gen 'gen_region_rects.py'), '--chunks', (Join-Path $outDir 'zoi_chunks'), '--content-db', (Join-Path $outDir 'content.db'))) 'gen_region_rects'
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $gen 'gen_region.py'))) 'gen_region'
    } },
    @{ Name = 'headers'; Title = "Generate worldd's tables and the citynode constants"; Outputs = @('server\worldd\world\zoi_surface_table.h', 'server\worldd\world\node_constants.h', 'services\internal\citynode\constants_gen.go', 'server\worldd\spawns\garden_defs.h'); Run = {
        Assert-Files @('dist\content\content.db', 'dist\content\zoi_chunks', 'dist\content\client_config\DefaultAoCRecordConstants.ini') 'run the earlier steps first'
        $gen = Join-Path $repoRoot 'tools\capture'
        $db = Join-Path $outDir 'content.db'
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $gen 'gen_zoi_surface.py'), '--chunks', (Join-Path $outDir 'zoi_chunks'), '--content-db', $db)) 'gen_zoi_surface'
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $gen 'gen_node_constants.py'), '--ini', (Join-Path $outDir 'client_config\DefaultAoCRecordConstants.ini'))) 'gen_node_constants'
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $gen 'gen_gm_garden.py'), '--content-db', $db)) 'gen_gm_garden'
    } },
    @{ Name = 'fixtures'; Title = 'Generate the test fixtures'; Outputs = @('server\worldd\stats\testdata\corpus.txt', 'server\worldd\tests\talent_fixture.sql', 'server\worldd\tests\gear_fixture.h', 'server\worldd\tests\tooltip_key.h'); Run = {
        Assert-Files @('dist\content\content.db', 'dist\tools\statprog.exe') 'run the earlier steps first'
        $db = Join-Path $outDir 'content.db'
        New-Item -ItemType Directory -Force -Path (Join-Path $repoRoot 'server\worldd\stats\testdata') | Out-Null
        Invoke-Checked $statprog @('corpus', '--db', $db, '--out', (Join-Path $repoRoot 'server\worldd\stats\testdata\corpus.txt')) 'statprog_corpus'
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $repoRoot 'tools\worldd\gen_talent_fixture.py'), $db)) 'gen_talent_fixture'
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $repoRoot 'tools\worldd\gen_gear_fixture.py'), $db)) 'gen_gear_fixture'
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $repoRoot 'tools\capture\gen_tooltips.py'), '--db', $db)) 'gen_tooltips'
    } },
    @{ Name = 'navbuild'; Title = 'Build aoc_navbuild, the navigation mesh builder (C++; the first build also builds the C++ libraries with vcpkg)'; Outputs = @('dist\Release\aoc_navbuild.exe'); Run = {
        Assert-Files @('server\worldd\world\zoi_surface_table.h', 'server\worldd\spawns\region_data.h', 'server\worldd\spawns\garden_defs.h') 'run the earlier steps first'
        Invoke-Checked 'powershell.exe' @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $repoRoot 'scripts\build.ps1'), '-Target', 'aoc_navbuild', '-Jobs', "$Jobs") 'build_navbuild'
    } },
    @{ Name = 'roads'; Title = 'Read the road splines of the Riverlands (mapc) and resolve them (contentc)'; Outputs = @('dist\content\roads_raw.tsv', 'dist\content\roads.tsv', 'dist\content\roads_levels.tsv'); Run = {
        Assert-Files @('dist\content\content.db', 'tools\mapc\region_rects.tsv', 'dist\tools\contentc.exe', 'tools\mapc\bin\Release\net8.0\mapc.dll') 'run the earlier steps first'
        Invoke-Checked $dotnet @($mapcDll, 'roads', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir) 'mapc_roads'
        $db = Join-Path $outDir 'content.db'
        $raw = Join-Path $outDir 'roads_raw.tsv'
        Invoke-Checked $contentc @('roads', '--content', $db, '--raw', $raw, '--out', (Join-Path $outDir 'roads.tsv')) 'contentc_roads'
        Invoke-Checked $contentc @('roads', '--levels', '--content', $db, '--raw', $raw, '--out', (Join-Path $outDir 'roads_levels.tsv')) 'contentc_roads_levels'
    } },
    @{ Name = 'townfloors'; Title = 'Read the floor of the five towns from the two city platform maps (mapc; a few seconds)'; Outputs = @('dist\content\town_platforms.bin'); Run = {
        Assert-Files @('tools\mapc\bin\Release\net8.0\mapc.dll') 'run the tools step first'
        Invoke-Checked $dotnet @($mapcDll, 'town-floors', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir) 'mapc_town_floors'
    } },
    @{ Name = 'townitems'; Title = 'List the buildings, walls and terraces of the five towns (a list from content.db; a few seconds)'; Outputs = @('dist\content\town_layout_items.tsv'); Run = {
        Assert-Files @('dist\content\content.db') 'run the database step first'
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $repoRoot 'tools\capture\gen_town_layouts.py'), '--content-db', (Join-Path $outDir 'content.db'), '--out', (Join-Path $outDir 'town_layout_items.tsv'))) 'gen_town_layouts'
    } },
    # mapc waits for 3 GB of free memory before it starts. Its peak working set was 1.69 GB in the one run measured (8 seconds; the child it starts holds its heap to 4 GB), so 3 GB leaves 1.3 GB, 77 percent
    # more than that peak, for a slower read. It asked for 8 GB before, and one run waited 36 minutes for them to do 8 seconds of work.
    @{ Name = 'townlayouts'; Title = "Read the meshes the five towns' layouts name from the game (the townitems step's list and the game's containers; mapc, a few seconds)"; Outputs = @('dist\content\town_layouts.bin'); Run = {
        Assert-Files @('dist\content\town_layout_items.tsv', 'tools\mapc\bin\Release\net8.0\mapc.dll') 'run the tools and townitems steps first'
        Invoke-Checked $dotnet @($mapcDll, 'town-layouts', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir, '--min-free-gb', '3') 'mapc_town_layouts'
    } },
    @{ Name = 'npcabilities'; Title = 'Read the creature Blueprints and animation montages that give the creatures their attacks, what every creature notices and how far it follows, and the humanoid Blueprints and records that dress and name the people (tools/npcabilities; about two minutes)'; Outputs = @('dist\content\npc_abilities.tsv', 'dist\content\npc_montages.tsv', 'dist\content\npc_moves.tsv', 'dist\content\npc_targeting.tsv', 'dist\content\npc_senses.tsv', 'dist\content\npc_aggro_curves.tsv', 'dist\content\npc_looks.tsv', 'dist\content\npc_appearances.tsv', 'dist\content\npc_names.tsv', 'dist\content\npc_trees.tsv', 'dist\content\npc_display_names.tsv', 'dist\content\npc_levels.tsv'); Run = {
        Assert-Files @('tools\npcabilities\bin\Release\net8.0\npcabilities.dll', 'dist\content\content.db') 'run the tools and database steps first'
        $npcArgs = @($npcAbilitiesDll, 'read', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir)
        foreach ($f in $NpcFolders) { $npcArgs += @('--dir', $f) }
        foreach ($f in $NpcAnimEndFolders) { $npcArgs += @('--anim-end-dir', $f) }
        foreach ($f in $NpcSensesFolders) { $npcArgs += @('--senses-dir', $f) }
        $savedHeap = $env:DOTNET_GCHeapHardLimit
        if (-not $env:DOTNET_GCHeapHardLimit) { $env:DOTNET_GCHeapHardLimit = '0x100000000' }     # reading every creature Blueprint peaks at 7.7 GB without this limit
        try { Invoke-Checked $dotnet $npcArgs 'npcabilities_read' } finally { $env:DOTNET_GCHeapHardLimit = $savedHeap }
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $repoRoot 'tools\npcabilities\targeting.py'), '--content-db', (Join-Path $outDir 'content.db'),
            '--abilities', (Join-Path $outDir 'npc_abilities.tsv'), '--out', (Join-Path $outDir 'npc_targeting.tsv'))) 'npcabilities_targeting'
        $savedHeap = $env:DOTNET_GCHeapHardLimit
        if (-not $env:DOTNET_GCHeapHardLimit) { $env:DOTNET_GCHeapHardLimit = '0x100000000' }     # reading the people's looks peaks at 7.6 GB without this limit and at 4.0 GB with it, with the same tables
        try { Invoke-Checked $dotnet @($npcAbilitiesDll, 'looks', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir) 'npcabilities_looks' } finally { $env:DOTNET_GCHeapHardLimit = $savedHeap }
        Invoke-Checked $python.Exe ($python.Prefix + @('-I', '-u', (Join-Path $repoRoot 'tools\npcabilities\looks.py'), '--content-db', (Join-Path $outDir 'content.db'), '--out-dir', $outDir)) 'npcabilities_names'
    } },
    @{ Name = 'waterbodies'; Title = "Read the lakes and rivers a line can be cast into from the map's Water grid (tools/waterbodies; a few seconds)"; Outputs = @('dist\content\fishing_water.tsv'); Run = {
        Assert-Files @('tools\mapc\region_rects.tsv', 'tools\waterbodies\bin\Release\net8.0\waterbodies.dll') 'run the tools and region steps first'
        Invoke-Checked $dotnet @($waterBodiesDll, 'read', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir) 'waterbodies_read'
    } },
    @{ Name = 'navmesh'; Title = 'Read the map and build the navigation mesh, the NPC motion table and the foliage (mapc; the longest step)'; Outputs = @('dist\content\npc_motion.tsv', 'dist\content\region_foliage.tsv', 'dist\content\area_geom.bin', 'dist\content\area_nav.bin'); Run = {
        Assert-Files @('tools\mapc\region_rects.tsv', 'dist\Release\aoc_navbuild.exe', 'tools\mapc\bin\Release\net8.0\mapc.dll', 'dist\content\town_platforms.bin', 'dist\content\town_layouts.bin', 'dist\content\content.db') 'run the earlier steps first'
        $savedHeap = $env:DOTNET_GCHeapHardLimit
        if (-not $env:DOTNET_GCHeapHardLimit) { $env:DOTNET_GCHeapHardLimit = '0x100000000' }     # the NPC Blueprint pass peaks at 7.7 GB without this limit and at 4.0 GB with it, in the same time; the map read's child programs set their own
        try {
            Invoke-Checked $dotnet @($mapcDll, 'build', '--paks', $gamePaks, '--usmap', $usmapSrc, '--out-dir', $outDir, '--navbuild', $navbuild, '--threads', "$NavThreads") 'mapc_build'
        } finally { $env:DOTNET_GCHeapHardLimit = $savedHeap }
    } }
)

$names = @($steps | ForEach-Object { $_.Name })
foreach ($n in @($Only) + @($Skip)) {
    if ($n -and $names -notcontains $n) { Fail "Unknown step '$n'. The steps are: $($names -join ', ')." }
}
$selected = @($steps | Where-Object { ($Only.Count -eq 0 -or $Only -contains $_.Name) -and ($Skip.Count -eq 0 -or $Skip -notcontains $_.Name) })

# ---------------------------------------------------------------------------------------------------------------------
# Run
# ---------------------------------------------------------------------------------------------------------------------
function Test-Todo($s) { $Force -or $s.Always -or -not (Test-Current $s) }

if ($CheckOnly) {
    Say ''
    foreach ($s in $selected) {
        $state = if ($s.Always) { 'builds the tools when a later step runs' } elseif (Test-Todo $s) { 'would run' } else { 'up to date' }
        Say ('  {0,-9} {1}' -f $s.Name, $state)
    }
    exit 0
}

$lockFile = Join-Path $stampDir 'running.lock'
if (Test-Path -LiteralPath $lockFile) {
    $other = 0
    try { $other = [int](Get-Content -LiteralPath $lockFile -TotalCount 1) } catch { }
    if ($other -gt 0 -and $other -ne $PID -and (Get-Process -Id $other -ErrorAction SilentlyContinue)) {
        Fail "Another extract_game_data.ps1 is running (process $other)." 'Wait for it to finish.'
    }
}
Set-Content -LiteralPath $lockFile -Value $PID -Encoding ASCII

$summary = New-Object System.Collections.Generic.List[object]
$total = [Diagnostics.Stopwatch]::StartNew()
$anyWork = (@($selected | Where-Object { -not $_.Always -and (Test-Todo $_) }).Count -gt 0) -or ($Only -contains 'tools')
$index = 0
$ran = 0
try {
    foreach ($s in $selected) {
        $index++
        if ($s.Always -and -not $anyWork) { continue }
        if (-not (Test-Todo $s)) { $summary.Add([pscustomobject]@{ Step = $s.Name; State = 'up to date'; Seconds = 0.0; PeakGB = 0.0 }); continue }
        Say ''
        Say ("[{0}/{1}] {2}" -f $index, $selected.Count, $s.Title) 'Cyan'
        $script:stepPeak = [long]0
        $idBefore = if ($s.Outputs.Count -gt 0) { Get-Id $s.Name }      # the id of the inputs the step starts from: an input that changes while the step runs must leave its stamp out of date
        $sw = [Diagnostics.Stopwatch]::StartNew()
        & $s.Run
        $sw.Stop()
        if ($s.Outputs.Count -gt 0) {
            Assert-Files $s.Outputs "the $($s.Name) step finished without writing it"
            $stamp = [ordered]@{ step = $s.Name; inputs = $idBefore; finished = (Get-Date).ToUniversalTime().ToString('s') + 'Z'; seconds = [Math]::Round($sw.Elapsed.TotalSeconds, 1); outputs = $s.Outputs }
            ($stamp | ConvertTo-Json) | Set-Content -LiteralPath (Join-Path $stampDir "$($s.Name).json") -Encoding ASCII
        }
        $peakGb = [Math]::Round($script:stepPeak / 1GB, 2)
        Say ("    done in {0}; the biggest program held {1:N2} GB at most" -f (Format-Seconds $sw.Elapsed.TotalSeconds), $peakGb) 'Green'
        $summary.Add([pscustomobject]@{ Step = $s.Name; State = 'ran'; Seconds = [Math]::Round($sw.Elapsed.TotalSeconds, 1); PeakGB = $peakGb })
        $ran++
    }
} catch {
    Say ''
    Say "ERROR in step '$($selected[$index - 1].Name)': $($_.Exception.Message)" 'Red'
    Say "       What each program printed is in $stampDir (last_run.log has all of it). Steps that finished keep their stamps; run this again to continue (README.md, 'If something goes wrong')." 'Yellow'
    Copy-Item -Force -LiteralPath $logFile -Destination $lastLog
    Remove-Item -Force -ErrorAction SilentlyContinue $lockFile
    exit 1
}
Remove-Item -Force -ErrorAction SilentlyContinue $lockFile
$total.Stop()

Say ''
if ($ran -eq 0) {
    Write-Host 'Game data: up to date.' -ForegroundColor Green
} else {
    foreach ($r in $summary) { Say ('  {0,-9} {1,-10} {2,-10} {3}' -f $r.Step, $r.State, $(if ($r.State -eq 'ran') { Format-Seconds $r.Seconds } else { '' }), $(if ($r.State -eq 'ran') { '{0:N2} GB' -f $r.PeakGB } else { '' })) }
    Say ("Game data ready in {0}: {1}" -f (Format-Seconds $total.Elapsed.TotalSeconds), $outDir) 'Green'
    Copy-Item -Force -LiteralPath $logFile -Destination $lastLog
}
exit 0
