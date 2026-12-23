$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    # Read the actual ONEOFTHM victim events. RESOURCE.DFS identifies
    # NPC_ACT_CIV_03_ILLUMINATI_LOAD0-0.ANIM at this byte in RESOURCE.000.
    $bank=Resolve-Path '..\Area 51 Game\AREA-51\LEVELS\CAMPAIGN\ONEOFTHM\RESOURCE.000'
    $file=[IO.File]::OpenRead($bank.Path)
    try {
        $file.Position=17143078
        $data=[byte[]]::new(118698)
        if ($file.Read($data,0,$data.Length) -ne $data.Length) {throw 'Missing scientist clips'}
    } finally { $file.Dispose() }
    $events=176+[BitConverter]::ToInt32($data,152)+[BitConverter]::ToInt32($data,160)
    $frames=197,150,131,114,96
    for ($i=0;$i -lt 5;$i++) {
        $name=10156+$i*160
        if ([Text.Encoding]::ASCII.GetString($data,$name,12) -ne ('SEQ_Exc_sci'+($i+1)) -or
            [BitConverter]::ToUInt16($data,$name+74) -ne 30 -or
            [BitConverter]::ToUInt16($data,$name+58) -ne 2) {throw 'Unexpected scientist clip'}
        $first=[BitConverter]::ToUInt16($data,$name+60)
        foreach ($label in 'nSE_Blood','nSE_PainSkin') {
            $eventOffset=$events+352*$first
            if ([Text.Encoding]::ASCII.GetString($data,$eventOffset+152,$label.Length) -ne $label -or
                [BitConverter]::ToInt32($data,$eventOffset+36) -ne $frames[$i]) {throw "Unexpected impact frame for clip $i"}
            ++$first
        }
    }
    $file=[IO.File]::OpenRead($bank.Path)
    try {
        $file.Position=17426232
        $data=[byte[]]::new(37257)
        if ($file.Read($data,0,$data.Length) -ne $data.Length) {throw 'Missing guard clips'}
    } finally { $file.Dispose() }
    $events=176+[BitConverter]::ToInt32($data,152)+[BitConverter]::ToInt32($data,160)
    $frames=149,195,92,110,133
    for ($i=0;$i -lt 5;$i++) {
        $eventOffset=$events+352*$i
        if ([Text.Encoding]::ASCII.GetString($data,$eventOffset+152,8) -ne 'nSE_fire' -or
            [BitConverter]::ToInt32($data,$eventOffset+36) -ne $frames[$i]) {throw "Unexpected guard event $i"}
    }
    'PASS: verified the five retail victim clips and both guard tracks. Third hit at 131, fourth shot at 149.'
    # Only pull in the controller. The rest of hooks.cpp references the entire renderer.
    $source=Get-Content src/hooks.cpp -Raw
    $start=$source.IndexOf('const char* g_scriptReturn=')
    $end=$source.IndexOf('void ProbeFrameAfterSkip')
    $source.Substring($start,$end-$start) | Set-Content build/skip-controller.inl
    # Exercise the live escape loop against simulated game objects and native calls.
    $state=Get-Content src/gamestate.cpp -Raw
    $start=$state.IndexOf('struct Escape {')
    $state.Substring($start,$state.IndexOf('Escape escape;',$start)-$start) | Set-Content build/escape-state.inl
    $start=$state.IndexOf('void EngageGuards(')
    $end=$state.LastIndexOf('}',$state.IndexOf('bool RescueAvailable('))
    $state.Substring($start,$end-$start) | Set-Content build/escape-run.inl
    $start=$state.IndexOf('__declspec(noinline) void SetRescueDoorOpen(')
    $bridge=$state.Substring($start,$state.IndexOf('bool GuardShot(',$start)-$start)
    $start=$state.IndexOf('__declspec(noinline) bool DoorwayTracer(')
    $bridge+=$state.Substring($start,$state.IndexOf('// door::WakeUp uses',$start)-$start)
    # Never call retail addresses in a test executable.
    $bridge=$bridge.Replace('0049E590h','offset setOpenStub').Replace('0x49E740','&tickStub')
    $bridge=$bridge.Replace('0x9165D0,0','uintptr_t(&buffer),0').Replace('00463F60h','offset tracerStub')
    $bridge=$bridge.Replace('0046C1D0h','offset shotStub')
    if ($bridge -match '0049E590h|0x49E740|0x9165D0|00463F60h|0046C1D0h') { throw 'Unsubstituted bridge address' }
    $bridge | Set-Content build/rescue-bridge.inl
    $start=$state.IndexOf('__declspec(noinline) static bool StopEdgarVoice(')
    $bridge=$state.Substring($start,$state.IndexOf('const char* EdgarDialog(',$start)-$start)
    $bridge=$bridge.Replace('00633EB0h','offset validStub').Replace('00633C50h','offset releaseStub')
    if ($bridge -match '00633EB0h|00633C50h') { throw 'Unsubstituted voice address' }
    $bridge | Set-Content build/burial-bridge.inl
    foreach ($test in 'cinema','burial','rescue_bridge','pistol','tutorial') {
        $command='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /Ibuild\_deps\minhook-src\include /Fo:build\{0}_test.obj /Fe:build\{0}_test.exe tests\{0}.cpp /link /OPT:REF' -f $test
        & $env:ComSpec /d /c $command
        if ($LASTEXITCODE) { throw "$test test build failed" }
        & ".\build\${test}_test.exe" '..\Area 51 Game\AREA-51\A51.exe'
        if ($LASTEXITCODE) { throw "$test test failed" }
    }
}
finally { Pop-Location }
