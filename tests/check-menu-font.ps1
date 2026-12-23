# Sharp menu letters built from the game's font files. Never starts the game.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Fo:build\menu_font_test.obj /Fe:build\menu_font_test.exe tests\menu_font.cpp /link gdi32.lib user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Menu font test build failed' }
    & .\build\menu_font_test.exe '..\Area 51 Game\AREA-51' build\font-large.bmp build\font-small.bmp
    if ($LASTEXITCODE) { throw 'Menu font test failed' }
}
finally { Pop-Location }
