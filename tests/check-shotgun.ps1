$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /W4 /MT /DNOMINMAX /Fo:build\shotgun_test.obj /Fe:build\shotgun_test.exe tests\shotgun.cpp /link /OPT:REF winmm.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Shotgun test build failed' }
    # A trailing backslash can escape the closing quote in Windows PowerShell.
    & .\build\shotgun_test.exe '..\Area 51 Game\AREA-51\AUDIO/'
    if ($LASTEXITCODE) { throw 'Shotgun test failed' }
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /MT /DNOMINMAX /Ibuild\_deps\minhook-src\include /Fo:build\pairs_test.obj /Fe:build\pairs_test.exe tests\pairs.cpp /link /OPT:REF build\a51vr_d3d9.dir\Release\buffer.obj build\a51vr_d3d9.dir\Release\hook.obj build\a51vr_d3d9.dir\Release\trampoline.obj build\a51vr_d3d9.dir\Release\hde32.obj && build\pairs_test.exe'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Dual item test failed' }
}
finally { Pop-Location }
