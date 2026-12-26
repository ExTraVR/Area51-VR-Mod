# The desktop picture's shape during VR gameplay. Never starts the game. A few seconds.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /W4 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo:build\mirror_picture_test.obj /Fe:build\mirror_picture_test.exe tests\mirror_picture.cpp /link user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Desktop picture test build failed' }
    $oldPath = $env:DXVK_LOG_PATH
    try {
        $env:DXVK_LOG_PATH = 'none'
        & .\build\mirror_picture_test.exe (Resolve-Path '..\Area 51 Game\AREA-51\d3d9_dxvk.dll').Path
    } finally { $env:DXVK_LOG_PATH = $oldPath }
    if ($LASTEXITCODE) { throw 'Desktop picture test failed' }
}
finally { Pop-Location }
