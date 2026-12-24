# Counting missed headset frames. Never starts the game.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    New-Item -ItemType Directory -Force build | Out-Null
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /W4 /MT /utf-8 /Fo:build\pacing_test.obj /Fe:build\pacing_test.exe tests\pacing.cpp'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Pacing test build failed' }
    & .\build\pacing_test.exe
    if ($LASTEXITCODE) { throw 'Pacing test failed' }
}
finally { Pop-Location }
