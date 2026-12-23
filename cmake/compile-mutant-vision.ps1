$ErrorActionPreference='Stop'
$fxc='C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\fxc.exe'
$header=@('// Generated from mutant_vision.hlsl with fxc /T ps_3_0.')
foreach($entry in 'silhouette','reduce','streaks','main') {
    $out="build\mutant_$entry.cso"
    & $fxc /nologo /T ps_3_0 /E $entry /Fo $out src/mutant_vision.hlsl
    if($LASTEXITCODE){throw 'fxc failed'}
    $bytes=[IO.File]::ReadAllBytes((Resolve-Path $out))
    $header+="constexpr DWORD kVision_$entry[] = {"
    for($i=0;$i -lt $bytes.Length;$i+=24){
        $row=for($j=$i;$j -lt [Math]::Min($bytes.Length,$i+24);$j+=4){'0x{0:X8}' -f [BitConverter]::ToUInt32($bytes,$j)}
        $header+='    '+($row -join ', ')+','
    }
    $header+='};'
}
$header | Set-Content -Encoding ascii src/mutant_vision_shader.hpp
