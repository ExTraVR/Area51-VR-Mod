# The Area 51 PCVR Mod installer. Players open it with "Install Area 51 VR.cmd".
#
#   New       downloads the free 2008 US release, the v1.2 patch and the wrappers from the
#             Preservation Project (lucasc.me), installs them, then adds the mod.
#   Existing  adds or updates the mod in a game folder that is already there.
#   Remove    takes the mod out and puts the replaced files back.
#
# Every download is checked by SHA-256. No administrator rights are needed, and no game files are
# included. For tests: -Unattended, with -Downloads for a folder that already holds the downloads.
param(
    [switch]$Unattended,
    [ValidateSet('New', 'Existing', 'Remove')][string]$Mode = 'New',
    [string]$GameDir = 'C:\Games\AREA-51',
    [string]$Downloads = '',
    [switch]$NoLevels,
    [switch]$NoShortcut
)

$ErrorActionPreference = 'Stop'
$Package = Split-Path $PSScriptRoot -Parent
$Site = 'https://lucasc.me/share/area-51/'
$GuideUrl = 'https://lucasc.me/post/area-51-2005-windows-10-11-patches-guide'
$GameZip = @{ File = 'area-51-installer-1.0.zip'; Size = 2072611016; Sha = '' }     # checked by the .exe inside
$GameExe = @{ File = 'area-51-installer-1.0.exe'; Size = 2075433985; Sha = '03D9EF7B1E985D5232DAFCA5906A467B49A37956111D914886BA5E032064CE35' }
$PatchZip = @{ File = 'area-51-update-mp-patch.zip'; Size = 59619497; Sha = 'C8ADE780814254A2ED72E76ECB7DC8057A42E7BBC2178C620CCC3CB5F78417C0' }
$WrapZip = @{ File = 'area-51-d3d-patch.zip'; Size = 4968449; Sha = '010D2244A719A9F10A5B493D63FFEB6D6ACA45166863934A53E63454755FBF19' }
$PatchedExe = @('F9A3693967E05931EB5CF3A73E89799F6ECFF3234DB793D62AD97061806EBFAB',    # v1.2 US with OpenSpy
                'C89391AAE925D55BD25B6C0C1643569475AFD42EBB900083803AB41F1424D38E')    # v1.2 US
$UnpatchedExe = 'EFB77C4407DB37A58A0E069D43FB803154ED9CB21B8EC82A6C30450C7F7540BF'                                                          # the free release as installed
$ModFiles = @('d3d9.dll', 'd3d9_dxvk.dll', 'openxr_loader.dll', 'dxvk.conf', 'dxwrapper.ini', 'vr_mod.ini', 'THIRD-PARTY-NOTICES.txt', 'DXVK-LICENSE.txt')
# Hand and gun poses the mod would otherwise have to learn in play. Ones already there are kept.
$PoseFiles = @('vr_mod_pistol_hands.ini', 'vr_mod_shotgun_hands.ini', 'vr_mod_dual_shotgun_hands.ini', 'vr_mod_body.ini', 'vr_mod_gun.ini', 'vr_mod_meshes.ini', 'vr_scanner_anchor.txt')
$script:Cancel = $false
$script:Report = { param([string]$text, [double]$part = -1) if ($text -ne $script:last) { $script:last = $text; Write-Host $text } }
$script:last = ''

Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

function Step([string]$text, [double]$part = -1) { & $script:Report $text $part; if ($script:Cancel) { throw 'Cancelled.' } }
function Get-Sha([string]$path) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash }
function Test-ModDll([string]$path) {
    (Test-Path -LiteralPath $path) -and (Get-Item -LiteralPath $path).Length -lt 20MB -and
        [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($path)).Contains('A51VR_IsModProxy')
}

# Downloads with Windows' own curl, continuing where an interrupted download stopped.
function Get-Download($item, [string]$dir, [string]$what) {
    $path = Join-Path $dir $item.File
    if ((Test-Path -LiteralPath $path) -and (Get-Item -LiteralPath $path).Length -eq $item.Size -and (-not $item.Sha -or (Get-Sha $path) -eq $item.Sha)) { return $path }
    $part = "$path.part"
    if ((Test-Path -LiteralPath $part) -and (Get-Item -LiteralPath $part).Length -gt $item.Size) { Remove-Item -LiteralPath $part -Force }
    if (-not (Test-Path -LiteralPath $part) -or (Get-Item -LiteralPath $part).Length -lt $item.Size) {
        $arguments = '-q -s -f -L -C - --retry 5 --retry-delay 3 --connect-timeout 30 -A "Area51-VR-Setup" -o "{0}" "{1}{2}"' -f $part, $Site, $item.File
        $curl = Start-Process "$env:WINDIR\System32\curl.exe" -ArgumentList $arguments -WindowStyle Hidden -PassThru
        $null = $curl.Handle
        try {
            while (-not $curl.WaitForExit(200)) {
                $have = if (Test-Path -LiteralPath $part) { (Get-Item -LiteralPath $part).Length } else { 0 }
                Step ('Downloading {0}: {1:N0} of {2:N0} MB' -f $what, ($have / 1MB), ($item.Size / 1MB)) ($have / $item.Size)
            }
        } finally { if (-not $curl.HasExited) { $curl.Kill() } }
        if ($curl.ExitCode) { throw "The download of $what stopped (error $($curl.ExitCode)). Check your internet connection and try again. It continues where it stopped." }
    }
    if ((Get-Item -LiteralPath $part).Length -ne $item.Size -or ($item.Sha -and (Get-Sha $part) -ne $item.Sha)) {
        Remove-Item -LiteralPath $part -Force
        throw "The download of $what isn't the version this installer knows, so it was not used. Please report this on the mod's GitHub page."
    }
    Move-Item -LiteralPath $part -Destination $path -Force
    $path
}

# Copies the entries under $prefix out of a zip.
function Expand-Part([string]$zip, [string]$prefix, [string]$to, [string[]]$skip = @()) {
    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        foreach ($entry in $archive.Entries) {
            $name = $entry.FullName.Replace('\', '/')
            if (-not $name.StartsWith($prefix) -or $name.EndsWith('/')) { continue }
            $relative = $name.Substring($prefix.Length)
            if ($skip -contains $relative -or $relative.Contains('..')) { continue }
            $target = Join-Path $to $relative.Replace('/', '\')
            New-Item -ItemType Directory -Path (Split-Path $target) -Force | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $target, $true)
            Step 'Applying the patches...'
        }
    } finally { $archive.Dispose() }
}

function Get-GameInstaller([string]$dir) {
    $exe = Join-Path $dir $GameExe.File
    if ((Test-Path -LiteralPath $exe) -and (Get-Item -LiteralPath $exe).Length -eq $GameExe.Size) {
        Step 'Checking the game...'
        if ((Get-Sha $exe) -eq $GameExe.Sha) { return $exe }
    }
    $zip = Get-Download $GameZip $dir 'the game'
    $archive = [IO.Compression.ZipFile]::OpenRead($zip); $sha = [Security.Cryptography.SHA256]::Create(); $good = $false
    try {
        $entry = $archive.GetEntry($GameExe.File)
        if ($entry -and $entry.Length -eq $GameExe.Size) {
            $in = $entry.Open(); $out = [IO.File]::Create($exe); $buffer = New-Object byte[] 4MB; $done = 0
            try {
                while (($n = $in.Read($buffer, 0, $buffer.Length)) -gt 0) {
                    $out.Write($buffer, 0, $n); [void]$sha.TransformBlock($buffer, 0, $n, $null, 0); $done += $n
                    Step 'Unpacking and checking the game...' ($done / $GameExe.Size)
                }
            } finally { $out.Dispose(); $in.Dispose() }
            [void]$sha.TransformFinalBlock($buffer, 0, 0)
            $good = [BitConverter]::ToString($sha.Hash).Replace('-', '') -eq $GameExe.Sha
        }
    } finally { $archive.Dispose(); $sha.Dispose() }
    if (-not $good) {
        Remove-Item -LiteralPath $exe, $zip -Force -ErrorAction SilentlyContinue
        throw 'The downloaded game is damaged or a different version, so it was not used. Try again.'
    }
    $exe
}

function Assert-Folder([string]$dir) {
    if ($dir -notmatch '^[A-Za-z]:\\[\x20-\x7E]+$' -or $dir -match '[<>"|?*%]') { throw 'Choose a folder on a drive, such as C:\Games\AREA-51, using only plain English letters and numbers.' }
    foreach ($bad in $env:ProgramFiles, ${env:ProgramFiles(x86)}, $env:WINDIR) {
        if ($bad -and $dir.StartsWith($bad, 'OrdinalIgnoreCase')) { throw 'Windows protects that folder. Choose another one, such as C:\Games\AREA-51.' }
    }
}

function Install-Game([string]$dir) {
    if ((Test-Path -LiteralPath $dir) -and (Get-ChildItem -LiteralPath $dir -Force | Select-Object -First 1)) { throw "There are already files in $dir. Choose a new, empty folder, or choose ""I already have the game""." }
    $drive = New-Object IO.DriveInfo $dir.Substring(0, 2)
    if ($drive.AvailableFreeSpace -lt 8GB) { throw "Drive $($dir.Substring(0, 2)) needs at least 8 GB of free space. About 3 GB stays in use." }
    $ours = -not $Downloads
    $cache = if ($ours) { "$dir - downloads" } else { $Downloads }
    New-Item -ItemType Directory -Path $cache -Force | Out-Null
    $patch = Get-Download $PatchZip $cache 'the patches'
    $wrap = Get-Download $WrapZip $cache 'the wrappers'
    $exe = Get-GameInstaller $cache
    Step 'Installing the game...'
    $old = $env:__COMPAT_LAYER
    try {
        $env:__COMPAT_LAYER = 'RunAsInvoker'      # it only needs the chosen folder, not administrator rights
        $run = Start-Process $exe -ArgumentList "/S /D=$dir" -PassThru
        $null = $run.Handle
    } finally { $env:__COMPAT_LAYER = $old }
    while (-not $run.WaitForExit(200)) { & $script:Report 'Installing the game...' -1 }
    if ($run.ExitCode -or -not (Test-Path -LiteralPath "$dir\A51.exe")) { throw "The game's own installer did not finish (code $($run.ExitCode))." }
    Expand-Part $patch 'USA (1.2 MP)/' $dir
    Expand-Part $wrap '' $dir @('README.txt')
    if ($PatchedExe -notcontains (Get-Sha "$dir\A51.exe")) { throw 'The game was not patched correctly.' }
    if ($ours) { $script:Clean = $cache }
}

function Update-ExistingGame([string]$dir) {
    $sha = Get-Sha "$dir\A51.exe"
    $patchIt = $sha -eq $UnpatchedExe
    if (-not $patchIt -and $PatchedExe -notcontains $sha) { throw 'This is not the version of the game the mod was made for (the US version with the v1.2 patch). Nothing was changed. Choose "Install everything" to set up the right one in a new folder.' }
    if (-not $patchIt -and (Test-Path -LiteralPath "$dir\dxwrapper.dll")) { return }
    $ours = -not $Downloads
    $cache = if ($ours) { "$dir - downloads" } else { $Downloads }
    New-Item -ItemType Directory -Path $cache -Force | Out-Null
    if ($patchIt) { Expand-Part (Get-Download $PatchZip $cache 'the patches') 'USA (1.2 MP)/' $dir }
    if (-not (Test-Path -LiteralPath "$dir\dxwrapper.dll")) {
        # The mod's own d3d9.dll must survive this.
        $skip = @('README.txt', 'UserVConfig.ini'); if (Test-ModDll "$dir\d3d9.dll") { $skip += 'd3d9.dll', 'dxvk.conf' }
        Expand-Part (Get-Download $WrapZip $cache 'the wrappers') '' $dir $skip
    }
    if ($ours) { $script:Clean = $cache }
}

# The mod's RESOLUTION SCALE 1.00 is 3840x2160. The game's own default (1280x1024) looks blurry in a
# headset. Only a first install sets this, so a scale the player picks later stays.
function Set-Resolution([string]$dir) {
    $path = "$dir\UserVConfig.ini"; if (-not (Test-Path -LiteralPath $path)) { return }
    $text = [IO.File]::ReadAllText($path)
    $text = [regex]::Replace($text, '(ScreenWidth\s*=\s*)\d+', '${1}3840'); $text = [regex]::Replace($text, '(ScreenHeight\s*=\s*)\d+', '${1}2160')
    [IO.File]::WriteAllText($path, $text)
}
function Install-Mod([string]$dir) {
    Step 'Adding the VR mod...'
    foreach ($name in $ModFiles + $PoseFiles) { if (-not (Test-Path -LiteralPath (Join-Path $Package $name))) { throw "$name is missing. Extract the whole zip and run the installer from there." } }
    $update = Test-ModDll "$dir\d3d9.dll"
    $backup = "$dir\VR_Backup"
    if (-not $update) {
        New-Item -ItemType Directory -Path $backup -Force | Out-Null
        foreach ($name in 'd3d9.dll', 'dxvk.conf', 'dxwrapper.ini', 'UserVConfig.ini') { if (Test-Path -LiteralPath "$dir\$name") { Copy-Item -LiteralPath "$dir\$name" -Destination $backup -Force } }
        Set-Resolution $dir
    }
    if ([IO.Path]::GetFullPath($Package).TrimEnd('\') -ne [IO.Path]::GetFullPath($dir).TrimEnd('\')) {
        foreach ($name in $PoseFiles) { if (-not (Test-Path -LiteralPath "$dir\$name")) { Copy-Item -LiteralPath (Join-Path $Package $name) -Destination $dir; Unblock-File -LiteralPath "$dir\$name" } }
        foreach ($name in $ModFiles) {
            if ($name -eq 'vr_mod.ini' -and $update -and (Test-Path -LiteralPath "$dir\$name")) { continue }     # keep the player's settings
            Copy-Item -LiteralPath (Join-Path $Package $name) -Destination $dir -Force
            Unblock-File -LiteralPath "$dir\$name"
        }
        Copy-Item -LiteralPath (Join-Path $Package 'README.txt') -Destination "$dir\VR README.txt" -Force
        New-Item -ItemType Directory -Path "$dir\VR_Levels" -Force | Out-Null
        foreach ($file in Get-ChildItem -LiteralPath (Join-Path $Package 'VR_Levels') -File) { Copy-Item -LiteralPath $file.FullName -Destination "$dir\VR_Levels" -Force; Unblock-File -LiteralPath "$dir\VR_Levels\$($file.Name)" }
    }
}

function Invoke-Levels([string]$dir, [switch]$Undo) {
    Step $(if ($Undo) { 'Restoring the original levels...' } else { 'Adding the VR checkpoints...' })
    $out = [IO.Path]::GetTempFileName()
    try {
        $arguments = '-NoProfile -ExecutionPolicy Bypass -File "{0}"{1}' -f "$dir\VR_Levels\patcher.ps1", $(if ($Undo) { ' -Undo' })
        $run = Start-Process "$env:WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe" -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput $out
        $null = $run.Handle
        while (-not $run.WaitForExit(200)) { & $script:Report $script:last -1 }
        if ($run.ExitCode) { $script:Notes += "Some levels were not changed:`r`n" + [IO.File]::ReadAllText($out).Trim() }
    } finally { Remove-Item -LiteralPath $out -Force -ErrorAction SilentlyContinue }
}

function Remove-Mod([string]$dir) {
    if (-not (Test-ModDll "$dir\d3d9.dll")) { throw 'The VR mod is not in this folder. Nothing was changed.' }
    if (Test-Path -LiteralPath "$dir\VR_Levels\Backup") { Invoke-Levels $dir -Undo; if ($script:Notes.Count) { throw "$($script:Notes[0])`r`n`r`nThe mod was not removed." } }
    Step 'Removing the VR mod...'
    $backup = "$dir\VR_Backup"
    # Without a saved d3d9.dll the game keeps DXVK, which it needs to look right.
    if (Test-Path -LiteralPath "$backup\d3d9.dll") { Copy-Item -LiteralPath "$backup\d3d9.dll" -Destination $dir -Force } else { Move-Item -LiteralPath "$dir\d3d9_dxvk.dll" -Destination "$dir\d3d9.dll" -Force }
    foreach ($name in 'dxvk.conf', 'dxwrapper.ini') { Remove-Item -LiteralPath "$dir\$name" -Force -ErrorAction SilentlyContinue; if (Test-Path -LiteralPath "$backup\$name") { Copy-Item -LiteralPath "$backup\$name" -Destination $dir } }
    foreach ($name in 'd3d9_dxvk.dll', 'openxr_loader.dll', 'THIRD-PARTY-NOTICES.txt', 'DXVK-LICENSE.txt', 'VR README.txt') { Remove-Item -LiteralPath "$dir\$name" -Force -ErrorAction SilentlyContinue }
    if (Test-Path -LiteralPath "$backup\UserVConfig.ini") { Copy-Item -LiteralPath "$backup\UserVConfig.ini" -Destination $dir -Force }
    if (Test-Path -LiteralPath "$dir\UserInputConfig.before_vr.ini") { Move-Item -LiteralPath "$dir\UserInputConfig.before_vr.ini" -Destination "$dir\UserInputConfig.ini" -Force }     # the mod set it aside
    Get-ChildItem -LiteralPath $dir -File -Filter 'vr_*' | Remove-Item -Force
    foreach ($name in 'VR_Levels', 'VR_Backup') { if (Test-Path -LiteralPath "$dir\$name") { Remove-Item -LiteralPath "$dir\$name" -Recurse -Force } }
}

function Get-PcNotes {
    if (-not (Test-Path "$env:WINDIR\SysWOW64\vulkan-1.dll")) { 'Vulkan was not found. Update your graphics driver before you play.' }
    $runtime = (Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\Khronos\OpenXR\1' -ErrorAction SilentlyContinue).ActiveRuntime
    if (-not $runtime -or -not (Test-Path -LiteralPath $runtime)) { 'No VR software for 32-bit games was found on this PC. Use Virtual Desktop with its OpenXR runtime set to VDXR, or Steam Link with SteamVR 2.17 or newer.' }
}

function Invoke-Setup([string]$mode, [string]$dir, [bool]$levels, [bool]$shortcut) {
    $script:Notes = @(); $script:Clean = ''; $script:Cancel = $false; $dir = $dir.Trim().Trim('"').TrimEnd('\')
    Assert-Folder $dir
    if (Get-Process -Name A51 -ErrorAction SilentlyContinue) { throw 'Area 51 is running. Close it and try again.' }
    if ($mode -ne 'New' -and -not (Test-Path -LiteralPath "$dir\A51.exe")) { throw "A51.exe is not in $dir. Choose the game's AREA-51 folder." }
    try {
        if ($mode -eq 'Remove') { Remove-Mod $dir; return 'The VR mod was removed. The game is still installed and plays on your monitor.' }
        if ($mode -eq 'New') { Install-Game $dir } else { Update-ExistingGame $dir }
        Install-Mod $dir
        if ($levels) { Invoke-Levels $dir }
        if ($shortcut) {
            $link = (New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path ([Environment]::GetFolderPath('Desktop')) 'Area 51 VR.lnk'))
            $link.TargetPath = "$dir\A51.exe"; $link.WorkingDirectory = $dir; $link.Save()
        }
        if ($script:Clean -and (Test-Path -LiteralPath $script:Clean)) {
            foreach ($item in $GameZip, $GameExe, $PatchZip, $WrapZip) { Remove-Item -LiteralPath (Join-Path $script:Clean $item.File) -Force -ErrorAction SilentlyContinue }
            if (-not (Get-ChildItem -LiteralPath $script:Clean -Force | Select-Object -First 1)) { Remove-Item -LiteralPath $script:Clean -Force }
        }
        $script:Notes += @(Get-PcNotes)
        $text = "Area 51 VR is ready.`r`n`r`n1. Connect your headset. With Virtual Desktop, set its OpenXR runtime to VDXR.`r`n2. Start the game" + $(if ($shortcut) { ' with the "Area 51 VR" shortcut on your desktop.' } else { ": $dir\A51.exe" }) + "`r`n3. If it closes right away, start it once more. The game's FOV fix sometimes fails at startup."
        if ($script:Notes.Count) { $text += "`r`n`r`nPlease note:`r`n" + ($script:Notes -join "`r`n`r`n") }
        return $text
    } catch [UnauthorizedAccessException] { throw "Windows did not allow changes in $dir. Choose another folder, such as C:\Games\AREA-51." }
}

if ($Unattended) {
    try { Write-Host (Invoke-Setup $Mode $GameDir (-not $NoLevels) (-not $NoShortcut)); exit 0 } catch { Write-Host "STOPPED: $($_.Exception.Message)"; exit 1 }
}

# ---- The window ----
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
[Windows.Forms.Application]::EnableVisualStyles()
$form = New-Object Windows.Forms.Form -Property @{ Text = 'Area 51 PCVR Mod'; ClientSize = '560,452'; FormBorderStyle = 'FixedSingle'; MaximizeBox = $false; StartPosition = 'CenterScreen'; Font = (New-Object Drawing.Font 'Segoe UI', 10) }
function Add-Control($type, $props) { $c = New-Object "Windows.Forms.$type" -Property $props; $form.Controls.Add($c); $c }
$null = Add-Control 'Label' @{ Text = 'Area 51 in VR'; Location = '20,14'; Size = '520,34'; Font = (New-Object Drawing.Font 'Segoe UI Semibold', 16) }
$new = Add-Control 'RadioButton' @{ Text = 'Install everything (the game, its patches and the VR mod)'; Location = '24,58'; Size = '516,26'; Checked = $true }
$existing = Add-Control 'RadioButton' @{ Text = 'I already have the game: add or update the VR mod'; Location = '24,86'; Size = '516,26' }
$remove = Add-Control 'RadioButton' @{ Text = 'Remove the VR mod'; Location = '24,114'; Size = '516,26' }
$folderLabel = Add-Control 'Label' @{ Location = '20,152'; Size = '520,22' }
$folder = Add-Control 'TextBox' @{ Text = $GameDir; Location = '24,176'; Size = '410,26' }
$browse = Add-Control 'Button' @{ Text = 'Browse...'; Location = '444,174'; Size = '92,30' }
$levelsBox = Add-Control 'CheckBox' @{ Text = 'Add the extra checkpoints and level fixes (recommended)'; Location = '24,214'; Size = '516,26'; Checked = $true }
$shortcutBox = Add-Control 'CheckBox' @{ Text = 'Put a shortcut on the desktop'; Location = '24,240'; Size = '516,26'; Checked = $true }
$about = Add-Control 'Label' @{ Location = '20,274'; Size = '520,44'; ForeColor = 'DimGray' }
$guide = Add-Control 'LinkLabel' @{ Text = 'About the Preservation Project'; Location = '20,318'; Size = '520,22' }
$status = Add-Control 'Label' @{ Text = 'Ready.'; Location = '20,348'; Size = '520,22' }
$bar = Add-Control 'ProgressBar' @{ Location = '24,372'; Size = '512,20' }
$go = Add-Control 'Button' @{ Text = 'Install'; Location = '316,406'; Size = '108,34' }
$close = Add-Control 'Button' @{ Text = 'Close'; Location = '430,406'; Size = '106,34' }
$form.AcceptButton = $go
$script:Busy = $false

$refresh = {
    $folderLabel.Text = if ($new.Checked) { 'Install to a new folder:' } else { 'Your game folder (the one with A51.exe):' }
    $go.Text = if ($remove.Checked) { 'Remove' } else { 'Install' }
    $levelsBox.Enabled = $shortcutBox.Enabled = -not $remove.Checked
    $about.Text = if ($new.Checked) { "Downloads about 2.1 GB from Lulech23's Preservation Project (lucasc.me) and needs 8 GB of free space while it installs." } elseif ($existing.Checked) { 'Your saves and VR settings are kept. The files it replaces are saved in VR_Backup.' } else { 'Puts back the files the mod replaced. The game and your saves stay.' }
}
foreach ($r in $new, $existing, $remove) { $r.Add_CheckedChanged($refresh) }
if (Test-Path -LiteralPath (Join-Path $Package 'A51.exe')) { $existing.Checked = $true; $folder.Text = $Package }
& $refresh
$browse.Add_Click({
    $pick = New-Object Windows.Forms.FolderBrowserDialog -Property @{ Description = $folderLabel.Text }
    if ($pick.ShowDialog($form) -eq 'OK') {
        $path = $pick.SelectedPath.TrimEnd('\')
        # A folder that already holds something gets its own subfolder for a new install.
        if ($new.Checked -and (Get-ChildItem -LiteralPath "$path\" -Force -ErrorAction SilentlyContinue | Select-Object -First 1)) { $path = "$path\AREA-51" }
        $folder.Text = $path
    }
})
$guide.Add_LinkClicked({ Start-Process $GuideUrl })
$script:Report = {
    param([string]$text, [double]$part = -1)
    if ($status.Text -ne $text) { $status.Text = $text }
    $style = if ($part -ge 0) { 'Blocks' } else { 'Marquee' }
    if ("$($bar.Style)" -ne $style) { $bar.Style = $style }
    if ($part -ge 0) { $bar.Value = [int][Math]::Min(100, 100 * $part) }
    $script:last = $text
    [Windows.Forms.Application]::DoEvents()
}
$inputs = $new, $existing, $remove, $folder, $browse, $levelsBox, $shortcutBox, $go
$go.Add_Click({
    $mode = if ($new.Checked) { 'New' } elseif ($existing.Checked) { 'Existing' } else { 'Remove' }
    $script:Busy = $true; foreach ($c in $inputs) { $c.Enabled = $false }; $close.Text = 'Cancel'
    try {
        $text = Invoke-Setup $mode $folder.Text $levelsBox.Checked $shortcutBox.Checked
        $status.Text = 'Done.'; $bar.Style = 'Blocks'; $bar.Value = 100
        [void][Windows.Forms.MessageBox]::Show($form, $text, 'Area 51 PCVR Mod', 'OK', 'Information')
    } catch {
        $bar.Style = 'Blocks'; $bar.Value = 0; $status.Text = 'Not finished.'
        [void][Windows.Forms.MessageBox]::Show($form, $_.Exception.Message, 'Area 51 PCVR Mod', 'OK', 'Warning')
    } finally { $script:Busy = $false; foreach ($c in $inputs) { $c.Enabled = $true }; & $refresh; $close.Text = 'Close'; $close.Enabled = $true }
})
$close.Add_Click({ if ($script:Busy) { $script:Cancel = $true; $close.Enabled = $false } else { $form.Close() } })
$form.Add_FormClosing({ if ($script:Busy) { $_.Cancel = $true; $script:Cancel = $true } })
[void]$form.ShowDialog()
