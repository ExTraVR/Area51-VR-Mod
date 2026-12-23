param([switch]$Render)
$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    # Substitute the game's two live dependencies in the local fixture only.
    $source=Get-Content -LiteralPath src/enemy_stereo.cpp -Raw
    $source=$source.Replace('mov edx,004B67B0h','mov edx,offset TestFaction').Replace('dash::Field<unsigned>(kPip,0)','testPip')
    if ($source -match '004B67B0h|Field<unsigned>\(kPip,0\)' -or !$source.Contains('offset TestFaction') -or !$source.Contains('testPip')) {
        throw 'Unexpected game dependencies in enemy stereo test'
    }
    Set-Content -LiteralPath build/enemy-stereo.inl -Value $source -Encoding utf8
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /W4 /Gy /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /Isrc /Ibuild\_deps\minhook-src\include /Fo:build\enemy_stereo_test.obj /Fe:build\enemy_stereo_test.exe tests\enemy_stereo.cpp /link /OPT:REF user32.lib build\a51vr_d3d9.dir\Release\buffer.obj build\a51vr_d3d9.dir\Release\hook.obj build\a51vr_d3d9.dir\Release\trampoline.obj build\a51vr_d3d9.dir\Release\hde32.obj'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) {throw 'Enemy stereo fixture compilation failed'}
    $arguments=@('..\Area 51 Game\AREA-51\A51.exe')
    if ($Render) { $arguments+='render' }
    $oldLogPath=$env:DXVK_LOG_PATH
    try {
        $env:DXVK_LOG_PATH=(Resolve-Path build).Path
        & .\build\enemy_stereo_test.exe @arguments
    } finally { $env:DXVK_LOG_PATH=$oldLogPath }
    if ($LASTEXITCODE) {throw "Enemy stereo fixture failed with $LASTEXITCODE"}
} finally { Pop-Location }
