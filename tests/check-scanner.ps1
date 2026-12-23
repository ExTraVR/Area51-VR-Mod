# Run after the x86 Release build. No live game or headset required.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    # Retail .text uses equal file and virtual offsets.
    $src=(Get-Content -Raw src/beam.cpp,src/scanner.cpp,src/gamestate.cpp,src/focus.cpp,src/grenade.cpp) -join "`n"
    $b=[IO.File]::ReadAllBytes((Resolve-Path '../Area 51 Game/AREA-51/A51.exe'))
     $sites=@{terminalGates=0xB1990;terminalAction=0xB1A6D;kUseLookBytes=0xB19BD;pitchCode=0xABF34;aimCode=0xAB8F2;firstCode=0xAD26D;secondCode=0xAD30B;glowCode=0xAD6D7;gates=0xAB320;current=0xAC1E9;result=0xAC690;standing=0xABAA1;active=0xABA93;destroyed=0xABAAF;grenadeTypeStores=0x45681;lookingAtClear=0xB196F}
    $sites.circleStores=0xB189A
    $sites.sweepCode=0xACAE1
    $sites.boxType=0xAB3DA
    $sites.boxHandle=0xAB59D
    $sites.boxSize=0xAB632
    $sites.boxArgs=0xAB696
    $sites.boxCode=0xAB6A8
    $sites.nativeActivate=0xB1AA1
    $sites.commTriggerActivate=0x5AE00
    $sites.commFocusOff=0xB2635
    $sites.commForceStart=0x5B180
    $sites.positiveState=0xB12E6
    $sites.audioPlay=0x2335A0
    $sites.focusPlay=0xB1ABA
    $sites.positiveCue=0xB0240
    $sites.highCue=0xAE522
    $sites.lowCue=0xAE5FC
    foreach($entry in @(@(0x31C3E0,'FocusObject_Positive'),@(0x31BB5C,'SNI_Zoom_x10'),@(0x31BB6C,'SNI_Zoom_x2'))) {
        if ([Text.Encoding]::ASCII.GetString($b,$entry[0],$entry[1].Length) -cne $entry[1]) {throw 'Audio descriptor mismatch'}
    }
    foreach($k in $sites.Keys){
        $m=[regex]::Match($src,"\b$k\[\]\s*=\s*\{([^}]+)\}")
        if(!$m.Success){throw $k}
        [byte[]]$code=$m.Groups[1].Value.Split(',')|ForEach-Object{[byte]$_.Trim()}
        $v=[BitConverter]::ToString($b,$sites[$k],$code.Length)
        if($v -ne [BitConverter]::ToString($code)){throw "$k $v"}
        "$k matched $($code.Length) bytes"
    }

    # SEARCH/LEVEL_DATA.BIN_LEVEL object table (BinLevel.hpp, obj_entry).
    $level=[IO.File]::ReadAllBytes((Resolve-Path '../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/SEARCH/LEVEL.000'))
    $header=5608072
    if ([BitConverter]::ToInt32($level,$header+6) -ne 1560) {throw 'Unexpected SEARCH object count'}
    $comm=Get-Content -Raw src/comms.hpp
    foreach($pair in @(@(985,'terminalId','Focus Object'),@(798,'actionId','TriggerEx'),
                        @(1384,'reportGateId','TriggerEx'),@(1340,'reportDialogId','TriggerEx'))) {
        $entry=$header+18+16*$pair[0]
        $id=[BitConverter]::ToUInt64($level,$entry+8).ToString('X16')
        $dict=[Text.Encoding]::ASCII.GetString($level,6340390,143599).Split([char]0)
        if ($dict[[BitConverter]::ToUInt16($level,$entry)] -ne $pair[2] -or
            !$comm.Contains("$($pair[1]) = 0x${id}ull")) {throw "Unexpected SEARCH object $id"}
        "SEARCH $($pair[2]) $id matched"
    }

    # Verify each assisted focus object and its linked trigger in the installed campaign.
    $mission=Get-Content -Raw src/mission_focus.hpp
    $pairs=@{
        GETBIG=@(211,289,212,226)
        LIESPAST=@(519,505,855,854,856,858,850,861,848,847)
        FLYNOBJS=@(162,163,158,157,184,180,161,160,354,346,368,369,370,371,380,379)
        LASTSTND=@(48,54,365,358,910,889,911,882,922,915)
        ILLUMIN=@(240,241,243,188,866,867,79,80,178,177,179,180,723,724,727,728,882,883,885,886,880,893,853,854,1139,1138,1123,1118)
        MUTATION=@(655,598)
        ONEOFTHM=@(904,897)
        SEARCH=@(506,837,507,504,669,670,672,640,836,796)
        SIDETRCK=@(841,842)
    }
    foreach ($map in $pairs.Keys) {
        $dir=Join-Path (Resolve-Path '../Area 51 Game/AREA-51/LEVELS/CAMPAIGN') $map
        $dfs=[IO.File]::ReadAllBytes((Join-Path $dir LEVEL.DFS))
        $strings=[BitConverter]::ToInt32($dfs,44)
        $header=$dict=$null
        $level=[IO.File]::ReadAllBytes((Join-Path $dir LEVEL.000))
        for ($i=0;$i -lt [BitConverter]::ToInt32($dfs,20);++$i) {
            $off=[BitConverter]::ToInt32($dfs,36)+24*$i
            $ext=[Text.Encoding]::ASCII.GetString($dfs,($strings+[BitConverter]::ToInt32($dfs,$off+12)),12).Split([char]0)[0]
            $start=[BitConverter]::ToInt32($dfs,$off+16)
            if ($ext -eq '.BIN_LEVEL') { $header=$start }
            if ($ext -eq '.LEV_DICT') {
                $dict=[Text.Encoding]::ASCII.GetString($level,$start,[BitConverter]::ToInt32($dfs,$off+20)).Split([char]0)
            }
        }
        if (!$header -or !$dict) { throw "Missing level data for $map" }
        $indices=$pairs[$map]
        for ($i=0;$i -lt $indices.Length;$i+=2) {
            $entry=$header+18+16*$indices[$i]
            $trigger=$header+18+16*$indices[$i+1]
            $id=[BitConverter]::ToUInt64($level,$entry+8).ToString('X16')
            $action=[BitConverter]::ToUInt64($level,$trigger+8).ToString('X16')
            $spatial=@{240='4F0C6E9F0EBB0800';178='E0AAC19C42A97400';179='E0AAC19C42ACC401';723='94CA6B9A06B23C01';727='E0AAC51B9C914801';882='E0AAC69E9474B800';885='E0AAC69E94779402';1139='94CA6A1A3199CC00';1123='94CA6B1895B17001'}
            if ($map -eq 'ILLUMIN' -and $spatial.ContainsKey($indices[$i])) {
                # The card and both lift stops use a spatial condition, with no direct action.
                if ($action -ne $spatial[$indices[$i]]) { throw "Unexpected spatial trigger for $id" }
                $action='0000000000000000'
            }
            if ($dict[[BitConverter]::ToUInt16($level,$entry)] -ne 'Focus Object' -or
                $dict[[BitConverter]::ToUInt16($level,$trigger)] -ne 'TriggerEx' -or
                !$mission.Contains("0x$($id)ull,0x$($action)ull")) { throw "Unexpected $map target $id" }
        }
        "$map matched $($indices.Length/2) mission interactions"
    }

    # Compile both suites with assertions enabled. The detours require x86 MSVC.
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /W4 /Fo:build\scanner_flow_test.obj /Fe:build\scanner_flow_test.exe tests\scanner_flow.cpp && build\scanner_flow_test.exe'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Scanner flow checks failed' }
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /permissive- /O2 /Gy /W4 /MT /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Fo:build\scanner_sleeve.obj /Fe:build\scanner_sleeve.exe tests\scanner_sleeve.cpp /link /OPT:REF && build\scanner_sleeve.exe'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Scanner sleeve checks failed' }
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /W4 /MT /Ibuild\_deps\minhook-src\include /Fo:build\scanner_hook_test.obj /Fe:build\scanner_hook_test.exe tests\scanner_hooks_x86.cpp /link /OPT:REF /DYNAMICBASE:NO /BASE:0x20000000 build\a51vr_d3d9.dir\Release\buffer.obj build\a51vr_d3d9.dir\Release\hook.obj build\a51vr_d3d9.dir\Release\trampoline.obj build\a51vr_d3d9.dir\Release\hde32.obj && build\scanner_hook_test.exe'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Scanner x86 hook checks failed' }
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /W4 /MT /DNOMINMAX /Ibuild\_deps\minhook-src\include /Fo:build\mission_use.obj /Fe:build\mission_use.exe tests\mission_use.cpp /link /OPT:REF build\a51vr_d3d9.dir\Release\buffer.obj build\a51vr_d3d9.dir\Release\hook.obj build\a51vr_d3d9.dir\Release\trampoline.obj build\a51vr_d3d9.dir\Release\hde32.obj && build\mission_use.exe'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Mission focus checks failed' }
}
finally {
    Pop-Location
}

