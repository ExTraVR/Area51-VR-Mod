# Requires the Release build's x86 MinHook objects.
$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /Ibuild\_deps\minhook-src\include /Fo:build\wheel_test.obj /Fe:build\wheel_test.exe tests\wheel.cpp /link /OPT:REF build\a51vr_d3d9.dir\Release\buffer.obj build\a51vr_d3d9.dir\Release\hook.obj build\a51vr_d3d9.dir\Release\trampoline.obj build\a51vr_d3d9.dir\Release\hde32.obj'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Wheel test build failed' }
    & .\build\wheel_test.exe '..\Area 51 Game\AREA-51\A51.exe'
    if ($LASTEXITCODE) { throw 'Wheel test failed' }
}
finally { Pop-Location }
