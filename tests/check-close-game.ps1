# Closing the game really ends it. Starts copies of the test itself, never the game. About 15 s.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /W4 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo:build\close_game_test.obj /Fe:build\close_game_test.exe tests\close_game.cpp /link user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Close test build failed' }
    & .\build\close_game_test.exe
    if ($LASTEXITCODE) { throw 'Close test failed' }
}
finally { Pop-Location }
