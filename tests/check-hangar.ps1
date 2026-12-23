# Verify the native load path and the CP3-only briefing skip.
$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /W4 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /Ibuild\_deps\minhook-src\include /Fo:build\hangar_test.obj /Fe:build\hangar_test.exe tests\hangar.cpp /link /OPT:REF user32.lib build\a51vr_d3d9.dir\Release\buffer.obj build\a51vr_d3d9.dir\Release\hook.obj build\a51vr_d3d9.dir\Release\trampoline.obj build\a51vr_d3d9.dir\Release\hde32.obj && build\hangar_test.exe'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) {throw 'Hangar briefing or arrival check failed'}
} finally { Pop-Location }
