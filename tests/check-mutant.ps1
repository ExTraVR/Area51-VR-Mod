# One of Them. Optional live DXVK test uses a hidden window and no headset.
param([switch]$Render)
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /Fo:build\mutant_test.obj /Fe:build\mutant_test.exe tests\mutant.cpp'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Mutant test build failed' }
    & .\build\mutant_test.exe
    if ($LASTEXITCODE) { throw 'Mutant test failed' }
    $bank='..\Area 51 Game\AREA-51\LEVELS\CAMPAIGN\ONEOFTHM\RESOURCE.000'
    $stream=[IO.File]::OpenRead((Resolve-Path $bank))
    try {
        $stream.Position=20374544
        $bytes=[byte[]]::new(331559)
        if ($stream.Read($bytes,0,$bytes.Length) -ne $bytes.Length) {throw 'Short player animation group'}
        $directions='Center','Down','Left','Right','Up'
        foreach($i in 0..4) {
            $name=18588+160*$i
            $event=289707+352*$i
            if ([Text.Encoding]::ASCII.GetString($bytes,$name,32).Split([char]0)[0] -ne "MUT_PLR_AttackFrom$($directions[$i])" -or
                [BitConverter]::ToUInt16($bytes,$name+60) -ne (93+$i) -or
                [BitConverter]::ToUInt32($bytes,$event) -ne 12 -or
                [Text.Encoding]::ASCII.GetString($bytes,$event+150,9) -ne 'MeleeFrom') {throw 'Mutation contact marker changed'}
        }
        'Five retail directional attacks have contact on frame 12.'
    } finally { $stream.Dispose() }
    # Audited ONEOFTHM trigger #659 checks Group #639 Has Living Actors == false
    # before closing #660 and invoking #637. Flag changes to that script or its dictionary.
    $level=[IO.File]::ReadAllBytes((Resolve-Path '..\Area 51 Game\AREA-51\LEVELS\CAMPAIGN\ONEOFTHM\LEVEL.000'))
    $sha=[Security.Cryptography.SHA256]::Create()
    try {
        $scriptHash=[BitConverter]::ToString($sha.ComputeHash($level,5586011,594644)).Replace('-','')
        $dictHash=[BitConverter]::ToString($sha.ComputeHash($level,6180655,91476)).Replace('-','')
        if ($scriptHash -ne '9B167CEC336961EF9A59163A80AE2595EBD5D62E90181CB4D635275802FAEF00' -or
            $dictHash -ne '2BF9076788DADD106F72BDCC38A80C3590DD9BEDB880305024187D7D2B23DE9B') {
            throw 'Recheck the chamber trigger, door and enemy group against this level.'
        }
        'ONEOFTHM matches the verified chamber and three-enemy script.'
    } finally { $sha.Dispose() }
    # Exercise the production solver without linking the avatar renderer.
    $source=Get-Content src/hazmat.cpp -Raw
    $parts=foreach ($pair in @(@('enum Joint','JointCount };'),@('XMVECTOR V(const XMFLOAT3','struct Gait'),@('struct ElbowBend','bool PistolHeld'))) {
        $start=$source.IndexOf($pair[0])
        $end=$source.IndexOf($pair[1],$start)
        if ($pair[0] -eq 'enum Joint') { $end+=$pair[1].Length }
        $source.Substring($start,$end-$start)
    }
    $parts[0], 'struct { XMFLOAT3 pivot[JointCount]; } g_suit;', $parts[1], $parts[2] | Set-Content build/mutant-ik.inl
    $source=Get-Content src/gamestate.cpp -Raw
    $start=$source.IndexOf('bool MutantTarget(')
    $end=$source.IndexOf('namespace {',$start)
    $source.Substring($start,$end-$start) | Set-Content build/dash-target.inl
    $start=$source.IndexOf('uintptr_t FeedingActor(')
    $end=$source.IndexOf('bool HasDemutationChamber(',$start)
    $source.Substring($start,$end-$start) | Add-Content build/dash-target.inl
    $source=Get-Content src/input.cpp -Raw
    $start=$source.IndexOf('dash::Burst g_dash;')
    $end=$source.IndexOf('bool SwingMelee(',$start)
    $source.Substring($start,$end-$start) | Set-Content build/dash-bridge.inl
    $start=$source.IndexOf('bool MutantTargetHighlighted(')
    $end=$source.IndexOf('void InstallMutantDash(',$start)
    $source.Substring($start,$end-$start) | Add-Content build/dash-bridge.inl
    $source=Get-Content src/hooks.cpp -Raw
    $start=$source.IndexOf('void* g_gameTimeStep=')
    $end=$source.IndexOf('void InstallMutantImpact(',$start)
    $source.Substring($start,$end-$start) | Set-Content build/impact-bridge.inl
    $checks=@('mutant_dash','mutant_audio','mutant_ik','turret_audio','booth_glass')
    if ($Render) {
        $source=Get-Content src/sight.cpp -Raw
        $parts=foreach ($pair in @(@('constexpr DWORD kLaserFvf','bool CheckVertices('),
                                    @('enum class Mode {','} // namespace'),
                                    @('void DrawSaliva(','void DrawSpheres('))) {
            $start=$source.IndexOf($pair[0])
            $end=$source.IndexOf($pair[1],$start)
            $source.Substring($start,$end-$start)
        }
        $parts | Set-Content build/saliva-render.inl
        $checks+='mutant_render'
    }
    foreach ($test in $checks) {
        $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /permissive- /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /Fo:build\{0}.obj /Fe:build\{0}.exe tests\{0}.cpp /link /OPT:REF user32.lib d3d9.lib winmm.lib && set "DXVK_LOG_LEVEL=error" && set "DXVK_LOG_PATH=%CD%\build" && build\{0}.exe' -f $test
        & $env:ComSpec /d /c $cmd
        if ($LASTEXITCODE) { throw "$test failed" }
    }
}
finally { Pop-Location }
