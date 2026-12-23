# Read-only campaign assets, synthetic controllers, real display and interaction code.
$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fo:build\sniper_test.obj /Fe:build\sniper_test.exe tests\sniper.cpp /link /OPT:REF winmm.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Sniper test build failed' }
    & .\build\sniper_test.exe
    if ($LASTEXITCODE) { throw 'Sniper test failed' }
}
finally { Pop-Location }
