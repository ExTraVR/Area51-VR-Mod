<#
.SYNOPSIS
    Builds the mod and packages it for players.

.DESCRIPTION
    1. Builds d3d9.dll and openxr_loader.dll, 32-bit Release, in build\package
       (your everyday build folder and the installed game are not touched).
    2. Fills Release_Package\ with exactly the files in $Names.
    3. Checks them: 32-bit, no Visual Studio runtime, no private paths, nothing extra.
    4. Writes Area51_PCVR_Mod_v<version>.zip, for players to copy into their game folder.
    Nothing is uploaded.

.EXAMPLE
    .\package_release.ps1
    .\package_release.ps1 -Version 0.9.1
#>
[CmdletBinding()]
param(
    # Shown in the menu and the zip's name. 0.x versions are called beta. The project's own version is not changed.
    [ValidatePattern('^\d{1,3}\.\d{1,3}\.\d{1,3}$')]
    [string]$Version = '0.9.0'
)

Set-StrictMode -Version 2
$ErrorActionPreference = 'Stop'

$Root      = $PSScriptRoot
$BuildDir  = Join-Path $Root 'build\package'
$StageDir  = Join-Path $Root 'Release_Package'
$Label     = if ($Version -like '0.*') { "beta v$Version" } else { "v$Version" }
$ZipName   = "Area51_PCVR_Mod_v$Version.zip"
$ZipPath   = Join-Path $Root $ZipName
$Utf8      = New-Object Text.UTF8Encoding($false)

# The whole package. Anything not listed here can never get in.
$Names = @('d3d9.dll', 'd3d9_dxvk.dll', 'openxr_loader.dll', 'vr_mod.ini', 'dxvk.conf', 'README.txt', 'THIRD-PARTY-NOTICES.txt', 'DXVK-LICENSE.txt',
    'VR_Levels\Install VR levels.cmd', 'VR_Levels\Undo VR levels.cmd', 'VR_Levels\patcher.ps1', 'VR_Levels\changes.dat')

# DXVK, unchanged from its official release: the 32-bit d3d9.dll, shipped as d3d9_dxvk.dll.
$DxvkUrl    = 'https://github.com/doitsujin/dxvk/releases/download/v2.5.3/dxvk-2.5.3.tar.gz'
$DxvkMember = 'dxvk-2.5.3/x32/d3d9.dll'
$DxvkSha    = '3d6b529dc4f7f55639aad580e81b2939ab1489cdbb9f1550dce74e41656bbf5b'
$DxvkFile   = Join-Path $Root 'package\dxvk\d3d9.dll'    # not in git; downloaded when missing

function Get-Dxvk {
    if (-not (Test-Path -LiteralPath $DxvkFile)) {
        Write-Host 'Downloading DXVK 2.5.3 from its GitHub page...'
        $temp = Join-Path $BuildDir 'dxvk'
        New-Item -ItemType Directory -Path $temp -Force | Out-Null
        [Net.ServicePointManager]::SecurityProtocol = 'Tls12'
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest $DxvkUrl -OutFile (Join-Path $temp 'dxvk.tar.gz') -UseBasicParsing
        & "$env:WINDIR\System32\tar.exe" -xzf (Join-Path $temp 'dxvk.tar.gz') -C $temp $DxvkMember
        if ($LASTEXITCODE) { throw 'Could not unpack DXVK.' }
        $new = Join-Path $temp $DxvkMember
        if ((Get-Sha256 $new) -ne $DxvkSha) { throw 'The downloaded DXVK is not the expected file.' }
        Copy-Item -LiteralPath $new -Destination $DxvkFile
    }
    if ((Get-Sha256 $DxvkFile) -ne $DxvkSha) { throw "package\dxvk\d3d9.dll is not the official DXVK 2.5.3. Delete it and run again." }
}

function Find-CMake {
    $command = Get-Command cmake -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $found = & $vswhere -latest -products * -find 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' | Select-Object -First 1
        if ($found) { return $found }
    }
    throw 'CMake was not found. Install Visual Studio 2022 with "Desktop development with C++".'
}

function Assert-Dll([string]$Path) {
    $name = Split-Path $Path -Leaf
    $bytes = [IO.File]::ReadAllBytes($Path)
    $pe = [BitConverter]::ToInt32($bytes, 0x3C)
    if ([BitConverter]::ToUInt16($bytes, $pe + 4) -ne 0x14C) { throw "$name is not a 32-bit (x86) DLL." }
    $text = [Text.Encoding]::GetEncoding(28591).GetString($bytes)
    $both = $text + "`n" + [Text.Encoding]::Unicode.GetString($bytes)
    # Both DLLs link the C runtime statically. A runtime DLL name means a wrong or Debug build.
    if ($text -match '(?i)(vcruntime\d+\w*|msvcp\d+\w*|msvcr\d+\w*|ucrtbased?)\.dll') { throw "$name needs $($Matches[0]), which players may not have." }
    if ($both -match '(?i)[a-z]:[\\/]Users[\\/][^\x00-\x1f"]{0,80}') { throw "$name contains a private path: $($Matches[0])" }
    if ($env:USERNAME -and $env:USERNAME.Length -ge 4 -and $both -match ('(?i)' + [regex]::Escape($env:USERNAME))) { throw "$name contains your Windows user name." }
}

# The files under a folder, as paths relative to it.
function Get-Relative([string]$Folder) { @(Get-ChildItem -LiteralPath $Folder -Recurse -Force -File | ForEach-Object { $_.FullName.Substring($Folder.Length + 1) }) }

function Get-Sha256([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }

# ---- 1. Build ----------------------------------------------------------------
$cmake = Find-CMake
$configure = @('-S', $Root, '-B', $BuildDir, '-G', 'Visual Studio 17 2022', '-A', 'Win32', "-DA51VR_RELEASE_VERSION=$Version")
# Reuse the libraries the normal build already downloaded. Otherwise CMake downloads them.
foreach ($dep in 'minhook', 'openxr', 'vkheaders') {
    $source = Join-Path $Root "build\_deps\$dep-src"
    if (Test-Path -LiteralPath $source) { $configure += "-DFETCHCONTENT_SOURCE_DIR_$($dep.ToUpperInvariant())=$source" }
}
Write-Host "Building $Label (32-bit Release)..."
& $cmake @configure | Out-Null
if ($LASTEXITCODE) { throw "CMake configure failed ($LASTEXITCODE)." }
$output = & $cmake --build $BuildDir --config Release --target a51vr_d3d9 -- /m /nologo /v:minimal
if ($LASTEXITCODE) { $output | Select-Object -Last 30 | Write-Host; throw "The build failed ($LASTEXITCODE)." }
$bin = Join-Path $BuildDir 'Release'
Get-Dxvk

# ---- 2. Stage ----------------------------------------------------------------
if (Test-Path -LiteralPath $StageDir) {
    $strangers = @(Get-Relative $StageDir | Where-Object { $Names -notcontains $_ })
    if ($strangers.Count) { throw "Release_Package holds something this script didn't make: $($strangers[0]). Move it out and run again." }
    Remove-Item -LiteralPath $StageDir -Recurse -Force
}
New-Item -ItemType Directory -Path $StageDir | Out-Null

Copy-Item -LiteralPath (Join-Path $bin 'd3d9.dll'), (Join-Path $bin 'openxr_loader.dll') -Destination $StageDir
Copy-Item -LiteralPath (Join-Path $Root 'config\vr_mod.ini'), (Join-Path $Root 'package\dxvk.conf') -Destination $StageDir

# The optional level patcher. It has no game data: changes.dat points into the player's own files
# (package\make-level-changes.mjs writes it).
New-Item -ItemType Directory -Path (Join-Path $StageDir 'VR_Levels') | Out-Null
foreach ($name in $Names | Where-Object { $_ -like 'VR_Levels\*' }) {
    $text = [IO.File]::ReadAllText((Join-Path $Root "package\$name")) -replace "`r?`n", "`r`n"
    [IO.File]::WriteAllText((Join-Path $StageDir $name), $text, $Utf8)
}

Copy-Item -LiteralPath $DxvkFile -Destination (Join-Path $StageDir 'd3d9_dxvk.dll')
Copy-Item -LiteralPath (Join-Path $Root 'package\dxvk\LICENSE') -Destination (Join-Path $StageDir 'DXVK-LICENSE.txt')

$readme = [IO.File]::ReadAllText((Join-Path $Root 'package\README.txt')).Replace('{{LABEL}}', $Label) -replace "`r?`n", "`r`n"
[IO.File]::WriteAllText((Join-Path $StageDir 'README.txt'), $readme, $Utf8)

# The licences of the libraries inside the two DLLs require their text to travel with them.
$cache = [IO.File]::ReadAllText((Join-Path $BuildDir 'CMakeCache.txt'))
function Get-DepDir([string]$Name) {
    if ($cache -match "(?m)^FETCHCONTENT_SOURCE_DIR_$($Name.ToUpperInvariant()):\w+=(.+?)\r?$" -and $Matches[1].Trim()) { return $Matches[1].Trim() }
    return (Join-Path $BuildDir "_deps\$Name-src")
}
$notices = "Open-source software included in the Area 51 PCVR Mod.`n"
foreach ($n in @(
        @{ title = 'MinHook (in d3d9.dll)';               file = Join-Path (Get-DepDir 'minhook') 'LICENSE.txt' }
        @{ title = 'OpenXR SDK (openxr_loader.dll)';      file = Join-Path (Get-DepDir 'openxr') 'LICENSE' }
        @{ title = 'JsonCpp (in openxr_loader.dll)';      file = Join-Path (Get-DepDir 'openxr') 'src\external\jsoncpp\LICENSE' }
        @{ title = 'Vulkan-Headers (used by d3d9.dll)';   file = Join-Path (Get-DepDir 'vkheaders') 'LICENSE.md' })) {
    $notices += "`n" + ('=' * 78) + "`n$($n.title)`n" + ('=' * 78) + "`n`n" + [IO.File]::ReadAllText($n.file).Trim() + "`n"
}
[IO.File]::WriteAllText((Join-Path $StageDir 'THIRD-PARTY-NOTICES.txt'), ($notices -replace "`r?`n", "`r`n"), $Utf8)

# ---- 3. Check ----------------------------------------------------------------
$staged = Get-Relative $StageDir
$difference = @(Compare-Object $Names $staged)
if ($difference.Count) { throw "Release_Package doesn't match the file list: $($difference[0].InputObject)" }
Assert-Dll (Join-Path $StageDir 'd3d9.dll')
Assert-Dll (Join-Path $StageDir 'openxr_loader.dll')
if ((Get-Sha256 (Join-Path $StageDir 'd3d9_dxvk.dll')) -ne $DxvkSha) { throw 'd3d9_dxvk.dll is not DXVK 2.5.3.' }
$dllText = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes((Join-Path $StageDir 'd3d9.dll')))
if (-not $dllText.Contains('A51VR_IsModProxy') -or -not $dllText.Contains("$Label - made by ExTra")) { throw "d3d9.dll is not this mod at $Label." }
foreach ($name in $Names | Where-Object { $_ -notlike '*.dll' }) {
    if ([IO.File]::ReadAllText((Join-Path $StageDir $name)) -match '(?i)[a-z]:[\\/]Users[\\/]') { throw "$name contains a private path." }
}

# ---- 4. Zip --------------------------------------------------------------------
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
if (Test-Path -LiteralPath $ZipPath) { Remove-Item -LiteralPath $ZipPath -Force }
$zip = [IO.Compression.ZipFile]::Open($ZipPath, 'Create')
try {
    foreach ($name in $Names) {
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, (Join-Path $StageDir $name), $name.Replace('\', '/'), 'Optimal')
    }
} finally { $zip.Dispose() }

# Read the finished zip back: same files, same contents.
$zip = [IO.Compression.ZipFile]::OpenRead($ZipPath)
$sha = [Security.Cryptography.SHA256]::Create()
try {
    if ($zip.Entries.Count -ne $Names.Count) { throw 'The zip has the wrong number of files.' }
    foreach ($name in $Names) {
        $stream = $zip.GetEntry($name.Replace('\', '/')).Open()
        try { $hash = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '').ToLowerInvariant() } finally { $stream.Dispose() }
        if ($hash -ne (Get-Sha256 (Join-Path $StageDir $name))) { throw "$name is damaged in the zip." }
    }
} finally { $zip.Dispose(); $sha.Dispose() }

Write-Host "Done: $ZipPath" -ForegroundColor Green
Write-Host "SHA-256: $(Get-Sha256 $ZipPath)"
$Names | ForEach-Object { '{0,-34}{1,10:N0} bytes' -f $_, (Get-Item -LiteralPath (Join-Path $StageDir $_)).Length } | Write-Host
