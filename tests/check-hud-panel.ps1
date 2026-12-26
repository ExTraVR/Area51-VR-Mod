# The flat HUD stays off the desktop picture while the headset is off. Never starts the game.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /W4 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Ibuild\_deps\minhook-src\include /Fo:build\hud_panel_test.obj /Fe:build\hud_panel_test.exe tests\hud_panel.cpp /link user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'HUD panel test build failed' }
    & .\build\hud_panel_test.exe (Resolve-Path '..\Area 51 Game\AREA-51\d3d9_dxvk.dll').Path
    if ($LASTEXITCODE) { throw 'HUD panel test failed' }
}
finally { Pop-Location }
