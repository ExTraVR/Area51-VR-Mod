# The energy field in the doorway before the second generator. Never starts the game.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /Ibuild\_deps\openxr-src\include /Fo:build\energy_door_test.obj /Fe:build\energy_door_test.exe tests\energy_door.cpp /link d3d9.lib user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Energy door test build failed' }
    & .\build\energy_door_test.exe
    if ($LASTEXITCODE) { throw 'Energy door test failed' }
    # The prop, the terminal and what the terminal removes, as shipped in the level.
    $level = [IO.File]::ReadAllText('build\scripted-scenes\ASCEND3.txt')
    foreach ($s in 'A91CA89D82F97001', 'A91CA95D83128800', 'A91CA95D83206000', 'A_cw_st_frcf_000.rigidgeom') {
        if (-not $level.Contains($s)) { throw "ASCEND3 has no $s" }
    }
    'PASS: the shield, its terminal and the action are in the retail level.'
}
finally { Pop-Location }