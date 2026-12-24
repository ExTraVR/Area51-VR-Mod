
# The jump fix against the game's own ground check: jumps survive uneven ground and always land.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /Fo:build\jump_physics_test.obj /Fe:build\jump_physics_test.exe tests\jump_physics.cpp'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Jump physics test build failed' }
    & .\build\jump_physics_test.exe
    if ($LASTEXITCODE) { throw 'Jump physics test failed' }
}
finally { Pop-Location }
