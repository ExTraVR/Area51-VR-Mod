# 64-bit OpenXR add-ons cannot stop VR in this 32-bit game. Never starts the game. A few seconds.
# Also starts OpenXR on this PC, which needs a VR runtime. -NoRuntime leaves that part out.
param([switch]$NoRuntime)
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /W4 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Ibuild\_deps\openxr-src\include /Fo:build\xr_layers_test.obj /Fe:build\xr_layers_test.exe tests\xr_layers.cpp /link advapi32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Layer test build failed' }
    if ($NoRuntime) { & .\build\xr_layers_test.exe }
    else { & .\build\xr_layers_test.exe build\Release\openxr_loader.dll }
    if ($LASTEXITCODE) { throw 'Layer test failed' }
}
finally { Pop-Location }
