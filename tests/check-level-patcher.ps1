# The players' level patcher (package/VR_Levels), run through its .cmd files in stand-in game folders
# under build. The installed game is only read. Needs the original levels kept in build\rollback-*.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$live = Join-Path $root '..\Area 51 Game\AREA-51\LEVELS\CAMPAIGN'
$work = Join-Path $root 'build\level patcher test (it''s & temp)'
$from = @{ ASCEND1 = 'ascend1'; BOARDING = 'boarding'; CAVES = 'caves'; EXIT = 'exit'; FLYNOBJS = 'tophat'; HOTZONE = 'hotzone' }
$files = 'LEVEL.000', 'LEVEL.DFS'
$env:A51_AUTOMATED_TEST = '1'
function Hash($p) { (Get-FileHash -LiteralPath $p).Hash }
function Original($level, $file) { Join-Path $root "build\rollback-$($from[$level])-original\$file" }
function Installed($level, $file) { Join-Path $work "AREA-51\LEVELS\CAMPAIGN\$level\$file" }
function Check($ok, $what) { if (-not $ok) { throw "FAILED: $what" }; "ok: $what" }
function Run($name) {
    $script:said = (& (Join-Path $work "AREA-51\VR_Levels\$name.cmd")) -join "`n"
    $script:code = $LASTEXITCODE
}
function All-Match($source) { foreach ($l in $from.Keys) { foreach ($f in $files) { if ((Hash (Installed $l $f)) -ne (Hash (& $source $l $f))) { return $false } } }; $true }
$isLive = { param($l, $f) Join-Path $live "$l\$f" }
$isOriginal = { param($l, $f) Original $l $f }

if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
try {
    foreach ($l in $from.Keys) {
        New-Item -ItemType Directory -Path (Split-Path (Installed $l 'x')) -Force | Out-Null
        foreach ($f in $files) { Copy-Item -LiteralPath (Original $l $f) -Destination (Installed $l $f) }
    }
    Copy-Item -LiteralPath (Join-Path $root 'package\VR_Levels') -Destination (Join-Path $work 'AREA-51\VR_Levels') -Recurse
    Run 'Install VR levels'
    Check ($code -eq 1 -and $said -match 'A51.exe was not found' -and (All-Match $isOriginal)) 'outside a game folder it changes nothing'
    Set-Content -LiteralPath (Join-Path $work 'AREA-51\A51.exe') 'stand-in'

    $time = [Diagnostics.Stopwatch]::StartNew(); Run 'Install VR levels'
    if ($code) { $said }
    Check ($code -eq 0 -and (All-Match $isLive)) "all 12 patched files are identical to the installed game's ($([int]$time.Elapsed.TotalSeconds) s)"
    $kept = $true; foreach ($l in $from.Keys) { foreach ($f in $files) { $kept = $kept -and (Hash (Join-Path $work "AREA-51\VR_Levels\Backup\$l\$f")) -eq (Hash (Original $l $f)) } }
    Check $kept 'the backups are the originals'
    Run 'Install VR levels'
    Check ($code -eq 0 -and ([regex]::Matches($said, 'already installed')).Count -eq 6 -and (All-Match $isLive)) 'running it again changes nothing'

    Run 'Undo VR levels'
    Check ($code -eq 0 -and (All-Match $isOriginal)) 'undo gives back the exact originals'
    Run 'Undo VR levels'
    Check ($code -eq 0 -and ([regex]::Matches($said, 'already original')).Count -eq 6) 'undo again changes nothing'

    # Interrupted between a level's two files, one way and the other.
    Copy-Item -LiteralPath (& $isLive 'EXIT' 'LEVEL.000') -Destination (Installed 'EXIT' 'LEVEL.000')
    Run 'Undo VR levels'
    Check ($code -eq 0 -and (All-Match $isOriginal)) 'undo finishes an interrupted install'
    Copy-Item -LiteralPath (& $isLive 'EXIT' 'LEVEL.000') -Destination (Installed 'EXIT' 'LEVEL.000')
    Run 'Install VR levels'
    Check ($code -eq 0 -and (All-Match $isLive)) 'install finishes an interrupted install'
    Run 'Undo VR levels'

    # A different version of one level: skipped untouched, the others still go in.
    $odd = Installed 'CAVES' 'LEVEL.000'; $bytes = [IO.File]::ReadAllBytes($odd); $bytes[5000000] = $bytes[5000000] -bxor 1; [IO.File]::WriteAllBytes($odd, $bytes); $was = Hash $odd
    Run 'Install VR levels'
    Check ($code -eq 1 -and $said -match 'Caves\s+SKIPPED' -and ([regex]::Matches($said, '  installed|\sinstalled')).Count -eq 5 -and (Hash $odd) -eq $was -and
        (Hash (Installed 'CAVES' 'LEVEL.DFS')) -eq (Hash (Original 'CAVES' 'LEVEL.DFS')) -and (Hash (Installed 'EXIT' 'LEVEL.DFS')) -eq (Hash (& $isLive 'EXIT' 'LEVEL.DFS'))) 'a different version is left alone, the other five go in'

    # Undo without the backup: refused, and the working patched level stays.
    Remove-Item -LiteralPath (Join-Path $work 'AREA-51\VR_Levels\Backup\EXIT') -Recurse -Force
    Run 'Undo VR levels'
    Check ($code -eq 1 -and $said -match 'The Last Exit\s+SKIPPED' -and (Hash (Installed 'EXIT' 'LEVEL.000')) -eq (Hash (& $isLive 'EXIT' 'LEVEL.000'))) 'undo without a backup leaves the level working'
    Check (-not (Get-ChildItem -LiteralPath $work -Recurse -Filter '*.vrtemp')) 'no temporary files left behind'
    'PASS: the level patcher.'
} finally { if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force } }
