# The saved troubleshooting pictures of each eye. Never starts the game.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    New-Item -ItemType Directory -Force build\eye_check_obj | Out-Null
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /W4 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo:build\eye_check_obj\ /Fe:build\eye_check_test.exe tests\eye_check.cpp /link gdi32.lib user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Eye check test build failed' }
    $oldPath = $env:DXVK_LOG_PATH
    try {
        $env:DXVK_LOG_PATH = 'none'
        & .\build\eye_check_test.exe (Resolve-Path -LiteralPath '..\Area 51 Game\AREA-51\d3d9_dxvk.dll').Path 'build\eye_check_obj'
    } finally { $env:DXVK_LOG_PATH = $oldPath }
    if ($LASTEXITCODE) { throw "Eye check test failed with $LASTEXITCODE" }
}
finally { Pop-Location }
