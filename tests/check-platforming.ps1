
# Jump timing and CAVES footing logic, plus the retail physics layout it writes to.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /Fo:build\platforming_test.obj /Fe:build\platforming_test.exe tests\platforming.cpp'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Platforming test build failed' }
    & .\build\platforming_test.exe
    if ($LASTEXITCODE) { throw 'Platforming test failed' }
}
finally { Pop-Location }
