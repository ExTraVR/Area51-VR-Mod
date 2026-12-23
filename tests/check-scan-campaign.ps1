# Compare the installed level records, then run the mod's x86 targeting math.
$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    & node tests/scan_campaign.mjs
    if ($LASTEXITCODE) { throw 'Campaign scan audit failed' }
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /W4 /O2 /MT /Fo:build\scan_campaign.obj /Fe:build\scan_campaign.exe tests\scan_campaign.cpp'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Scan comparison build failed' }
    & .\build\scan_campaign.exe
    if ($LASTEXITCODE) { throw 'Scan comparison failed' }
}
finally { Pop-Location }
