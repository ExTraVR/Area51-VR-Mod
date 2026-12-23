# Standalone x86 tests. Reads the retail file as data only.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo:build\melee_test.obj /Fe:build\melee_test.exe tests\melee.cpp /link /OPT:REF'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Melee test build failed' }
    & .\build\melee_test.exe '..\Area 51 Game\AREA-51\A51.exe'
    if ($LASTEXITCODE) { throw 'Melee test failed' }
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /MT /DNOMINMAX /Ibuild\_deps\minhook-src\include /Fo:build\carry.obj /Fe:build\carry.exe tests\carry.cpp /link /OPT:REF build\a51vr_d3d9.dir\Release\buffer.obj build\a51vr_d3d9.dir\Release\hook.obj build\a51vr_d3d9.dir\Release\trampoline.obj build\a51vr_d3d9.dir\Release\hde32.obj && build\carry.exe'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Grenade carry test failed' }
}
finally { Pop-Location }
