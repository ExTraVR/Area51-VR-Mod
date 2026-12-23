# Standalone x86 tests. Reads the retail file as data only.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo:build\items_test.obj /Fe:build\items_test.exe tests\items.cpp /link /OPT:REF'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Items test build failed' }
    & .\build\items_test.exe '..\Area 51 Game\AREA-51\AUDIO\HOT.000'
    if ($LASTEXITCODE) { throw 'Items test failed' }
}
finally { Pop-Location }

