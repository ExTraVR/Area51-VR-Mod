# Hits while scoped: no shake, blur or view kick. Reads A51.exe, never starts it.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Ibuild\_deps\minhook-src\include /Fo:build\hit_shake_test.obj /Fe:build\hit_shake_test.exe tests\hit_shake.cpp /link user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Hit shake test build failed' }
    & .\build\hit_shake_test.exe '..\Area 51 Game\AREA-51\A51.exe'
    if ($LASTEXITCODE) { throw 'Hit shake test failed' }
}
finally { Pop-Location }
