# Death arm hold ends on the respawn, not before. Reads A51.exe, never starts it.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Fo:build\respawn_test.obj /Fe:build\respawn_test.exe tests\respawn.cpp'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Respawn test build failed' }
    & .\build\respawn_test.exe '..\Area 51 Game\AREA-51\A51.exe'
    if ($LASTEXITCODE) { throw 'Respawn test failed' }
}
finally { Pop-Location }
