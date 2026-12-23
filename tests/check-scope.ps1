# Exercise the in-game lens on a hidden Direct3D 9 surface without launching A51.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /MT /utf-8 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DUNICODE /D_UNICODE /Ibuild\_deps\openxr-src\include /Fo:build\scope_test.obj /Fe:build\scope_test.exe tests\scope.cpp /link /OPT:REF d3d9.lib user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Scope test build failed' }
    & .\build\scope_test.exe render
    if ($LASTEXITCODE) { throw 'Scope rendering test failed' }
}
finally { Pop-Location }
