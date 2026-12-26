$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    New-Item -ItemType Directory -Force build\gpu_capture_obj | Out-Null
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /W4 /permissive- /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Ibuild\_deps\vkheaders-src\include /Fo:build\gpu_capture_obj\ /Fe:build\gpu_capture_test.exe tests\gpu_capture.cpp src\skip_prompt.cpp src\smooth_text.cpp /link d3d11.lib dxgi.lib user32.lib gdi32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'GPU capture test build failed' }
    $oldPath=$env:DXVK_LOG_PATH; $oldLevel=$env:DXVK_LOG_LEVEL
    try {
        $env:DXVK_LOG_PATH='none'; $env:DXVK_LOG_LEVEL='warn'
        & .\build\gpu_capture_test.exe (Resolve-Path -LiteralPath '..\Area 51 Game\AREA-51\d3d9_dxvk.dll').Path
    } finally { $env:DXVK_LOG_PATH=$oldPath; $env:DXVK_LOG_LEVEL=$oldLevel }
    if ($LASTEXITCODE) { throw "GPU capture test failed with $LASTEXITCODE" }
} finally { Pop-Location }
