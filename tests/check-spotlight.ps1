# The gate spotlight can be shot out. Reads the game's files, never starts it.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Ibuild\_deps\minhook-src\include /Fo:build\spotlight_test.obj /Fe:build\spotlight_test.exe tests\spotlight.cpp /link user32.lib winmm.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Spotlight test build failed' }
    & .\build\spotlight_test.exe '..\Area 51 Game\AREA-51\A51.exe' '..\Area 51 Game\AREA-51\AUDIO/' '..\Area 51 Game\AREA-51\LEVELS\CAMPAIGN\CAVES\RESOURCE.DFS' '..\Area 51 Game\AREA-51\PRELOAD.DFS'
    if ($LASTEXITCODE) { throw 'Spotlight test failed' }
}
finally { Pop-Location }
