# Borderless desktop window: the game keeps its full render size. Shows a small test window for a moment, never starts the game.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /W4 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo:build\mirror_window_test.obj /Fe:build\mirror_window_test.exe tests\mirror_window.cpp /link user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Mirror window test build failed' }
    & .\build\mirror_window_test.exe (Resolve-Path '..\Area 51 Game\AREA-51\d3d9_dxvk.dll').Path
    if ($LASTEXITCODE) { throw 'Mirror window test failed' }
}
finally { Pop-Location }
