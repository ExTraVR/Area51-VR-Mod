# A fresh install binds fire to Enter; the mod must put the default keys back. Never starts the game.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Isrc /Fo:build\key_bindings_test.obj /Fe:build\key_bindings_test.exe tests\key_bindings.cpp /link user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Key bindings test build failed' }
    & .\build\key_bindings_test.exe
    if ($LASTEXITCODE) { throw 'Key bindings test failed' }
}
finally { Pop-Location }
