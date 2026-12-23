# VR SETTINGS: all four tabs drawn and operated offline. Never starts the game.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Isrc /Fo:build\settings_page_test.obj /Fe:build\settings_page_test.exe tests\settings_page.cpp /link user32.lib gdi32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Settings page test build failed' }
    & .\build\settings_page_test.exe
    if ($LASTEXITCODE) { throw 'Settings page test failed' }
}
finally { Pop-Location }
