# Independent C# bitstream decoder validates the staged or installed archive.
param([switch]$Installed,[string]$LevelRoot)
$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Text;
public class SearchData {
 byte[] b; int at;
 uint read(int n) {
    uint v=0;
    while(n-->0){ v=(v<<1) | (uint)((b[at>>3]>>(7-(at&7)))&1);at++; }
    return v;
 }
 float f(){ return BitConverter.ToSingle(BitConverter.GetBytes(read(32)),0); }
 string vec(){return f()+","+f()+","+f();}
 string val(int type){
    switch(type){
      case 1: case 7:return f().ToString();
      case 2: case 10:return ((int)read(32)).ToString();
      case 3:return read(1).ToString();
      case 5: case 6: return vec();
      case 8: return vec()+" "+vec();
      case 9: uint l=read(32);return read(32).ToString("X8")+l.ToString("X8");
      default:
        int len=(int)read(8);
        string str="";int s=at&7;
        int buffer=0,bits=0,remain=len*8;
        while(remain>0){
            int width=Math.Min(remain,8-(at&7));
            buffer|=(int)read(width)<<bits;bits+=width;remain-=width;
            if(bits>=8){ if((buffer&255)!=0) str+=(char)(buffer&255);buffer>>=8;bits-=8;}
        }
        return str;
    }
 }
 public string run(string file,int bin,int dictStart,int dictLength){
    b=File.ReadAllBytes(file);
    int o=bin+18, n=BitConverter.ToInt32(b,o-12), p=o+16*n;
    int count=BitConverter.ToInt32(b,o-8);
    string[] dict=Encoding.ASCII.GetString(b,dictStart,dictLength).Split('\0');
    at=(p+count*4)*8;
    var sb=new StringBuilder();
    for(int i=0;i<n;i++,o+=16){
       int k=BitConverter.ToUInt16(b,o+2);
       sb.AppendLine("@"+i+" "+dict[BitConverter.ToUInt16(b,o)]+" "+BitConverter.ToUInt64(b,o+8).ToString("X16")+" "+at/8);
       for(int j=0;j<k;j++,p+=4){
          int t=BitConverter.ToUInt16(b,p);
          var name=dict[BitConverter.ToUInt16(b,p+2)];
          sb.AppendLine(name+"="+val(t));
       }
    }
    sb.AppendLine("END "+at/8);
    return sb.ToString();
 }
}
'@
$stage='build/v0965-tophat-level'
$live='../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/FLYNOBJS'
$dir=if ($LevelRoot) {$LevelRoot} elseif ($Installed) {$live} else {$stage}
$original='build/rollback-tophat-original'
$manifest=Get-Content "$stage/manifest.json" -Raw | ConvertFrom-Json
foreach($file in 'LEVEL.DFS','LEVEL.000') {
    if ((Get-FileHash "$original/$file").Hash -ne $manifest.original.$file -or
        (Get-FileHash "$dir/$file").Hash -ne $manifest.patched.$file) {throw "Unexpected archive hash for $file"}
}
# Verify the entire original archive and every unrelated index byte.
$sha=[Security.Cryptography.SHA256]::Create()
try {
    $bytes=[IO.File]::ReadAllBytes((Resolve-Path "$dir/LEVEL.000"))
    $length=(Get-Item "$original/LEVEL.000").Length
    $prefix=[BitConverter]::ToString($sha.ComputeHash($bytes,0,$length)).Replace('-','')
    if($prefix -ne $manifest.original.'LEVEL.000') { throw 'Original level data overwritten' }
} finally { $sha.Dispose() }
$before=[IO.File]::ReadAllBytes((Resolve-Path "$original/LEVEL.DFS"))
$after=[IO.File]::ReadAllBytes((Resolve-Path "$dir/LEVEL.DFS"))
$index=[BitConverter]::ToUInt32($before,36)
if ($before.Length -ne $after.Length -or [BitConverter]::ToUInt32($after,48) -ne $bytes.Length) {throw 'Archive size mismatch'}
# Normalize the CRC, end offset and the offsets/sizes of BIN_LEVEL and LEV_DICT.
foreach ($p in 8,48,($index+24*10+16),($index+24*10+20),($index+24*11+16),($index+24*11+20)) {
    [Array]::Copy($before,$p,$after,$p,4)
}
if ([BitConverter]::ToString($before) -cne [BitConverter]::ToString($after)) {throw 'Unexpected level index change'}
'PASS: original level bytes retained, only object stream and dictionary redirected.'
if ($Installed -or (Test-Path "$live/RESOURCE.DFS")) {
    if ((Get-FileHash "$live/RESOURCE.000").Hash -ne '89BB5DA18FB4214DF27BD8723FC8C0FC187C5C69FF74EF9014E23DA2D89C80D9' -or
        (Get-FileHash "$live/RESOURCE.DFS").Hash -ne 'F48922D8613DD49C8535E8B27CDBE77BE625F621AD6EC9D060FA7918A5F64937') {
        throw 'Hangar resource files differ from the original PC installer.'
    }
    'PASS: all 524 hangar resources and their index match the PC installer.'
}
function Read-LevelObjects($root) {
$dfs=[IO.File]::ReadAllBytes((Resolve-Path "$root/LEVEL.DFS"))
function U32([int]$p){[BitConverter]::ToUInt32($dfs,$p)}
$index=U32 36
$bin=U32 ($index+24*10+16)
$dict=U32 ($index+24*11+16)
$dictLength=U32 ($index+24*11+20)
$decoded=([SearchData]::new()).run((Resolve-Path "$root/LEVEL.000").Path,$bin,$dict,$dictLength)
($decoded -replace '(?m)^END .*\r?\n','') -split '(?m)(?=^@\d+ )' | Where-Object {$_ -match '^@'}
}
$retail=@(Read-LevelObjects $original)
$objects=@(Read-LevelObjects $dir)
if ($retail.Count -ne 717 -or $objects.Count -ne 721) {throw 'Unexpected hangar object count'}
for($i=0;$i -lt 717;++$i) {
    # The CP3 restore is compared against CP2 below.
    if ($i -eq 552) {continue}
    $a=$retail[$i] -replace '^([^\r\n]+) \d+\r?\n', '$1|'
    $b=$objects[$i] -replace '^([^\r\n]+) \d+\r?\n', '$1|'
    if ($i -eq 543) {
        if (!$b.Contains('Trigger Object\Start Active=0')) {throw 'Bridge checkpoint still active'}
        $b=$b.Replace('Trigger Object\Start Active=0','Trigger Object\Start Active=1')
    }
    if ($i -eq 346) {
        $b=$b.Replace('Trigger Object\NumIfActions=14','Trigger Object\NumIfActions=13')
        $b=$b -replace '(?m)^(?:Trigger Object\\AIfType\[13\]=121|Do\\Action\[13\]\\[^\r\n]*)\r?\n',''
    }
    if ($a -cne $b) {throw "Original properties changed on object $i"}
}
'PASS: changes limited to the save at TOPHAT, disabled bridge save, CP3 restore, legacy alias, one arrival trigger and two markers.'
$marker=$objects[718]; $restore=$objects[552]; $terminal=$objects[346]
if ($marker -notmatch '^@718 Marker F2A1955600010002 ' -or $restore -notmatch '^@552 TriggerEx E0AAC95CEB0BC000 ' -or
    $terminal -notmatch '^@346 TriggerEx 65F50D18B0CE2800 ' -or $objects[717] -notmatch '^@717 TriggerEx F2A1955600010001 ') {throw 'Checkpoint GUIDs changed'}
if (($objects[717] -replace '^[^\r\n]*','') -cne ($restore -replace '^[^\r\n]*','')) {throw 'Legacy TOPHAT restore differs from CP3'}
if ($marker -notmatch '(?m)^Base\\Position=-6335,1820,-11835\r?$' -or $marker -notmatch '(?m)^Base\\ZoneInfo=19\r?$') {throw 'Wrong spawn'}
$m=[regex]::Match($marker,'(?m)^Base\\Rotation=0,([^,]+),0\r?$'); if(!$m.Success){throw 'No marker yaw'}
$yaw=[double]::Parse($m.Groups[1].Value,[Globalization.CultureInfo]::InvariantCulture)
$dx=-6516.6035+6335; $dz=-11805.462+11835
$dot=([Math]::Sin($yaw)*$dx+[Math]::Cos($yaw)*$dz)/[Math]::Sqrt($dx*$dx+$dz*$dz)
if($dot -lt 0.9999){throw 'Spawn rotation does not face terminal'}
function Read-Action($scriptText,$n) {
    $p="Do\Action[$n]\"
    $lines=$scriptText -split '\r?\n'
    $field="Trigger Object\AIfType[$n]="
    $type=$lines | Where-Object { $_.StartsWith($field) }
    $values=$lines | Where-Object { $_.StartsWith($p) } | ForEach-Object {$_.Substring($p.Length)}
    if(!$type -or !$values){throw "Missing action $n"}
    return $type.Substring($field.Length)+"|"+($values -join '|')
}
if (!$terminal.Contains('Do\Action[10]\Conditional[0]\Property=AnimSurface\IsAnimDone') -or
    !$terminal.Contains('Do\Action[10]\Conditional[0]\Check Bool=1') -or
    !$terminal.Contains('Do\Action[11]\Set Enum=LO_Lazaar_saucer_000_HoverDown') -or
    !$terminal.Contains('Do\Action[13]\Restore Trigger=E0AAC95CEB0BC000') -or
    (Read-Action $terminal 13) -cne (Read-Action $retail[543] 0)) {throw 'Save must follow completion of the native lowering sequence'}
$entry=$objects[719]; $bay=$objects[720]
if ($entry -notmatch '^@719 TriggerEx F2A1956500010001 ' -or $bay -notmatch '^@720 Marker F2A1956500010002 ' -or
    !$bay.Contains('Base\Position=-11850,1810,-9350') -or !$bay.Contains('Base\ZoneInfo=9')) { throw 'Incorrect bay marker or entry trigger' }
foreach ($field in 'Trigger Object\Type=SIMPLE','Trigger Object\Start Active=0','Trigger Object\Behavior=ONCE','Trigger Object\Reset Style=DESTROY','RootConditionData\NumIfConditions=0','Trigger Object\NumIfActions=29') {
    if (!$entry.Contains($field)) {throw "Unexpected entry trigger setting $field"}
}
if (!$restore.Contains('Trigger Object\NumIfActions=26') -or
    $restore -match '(?m)^Trigger Object\\AIfType\[\d+\]=(101|102|121)\r?$' -or
    $entry -match '(?m)^Trigger Object\\AIfType\[\d+\]=(102|121)\r?$' -or
    ($restore+$entry).Contains('LO_Lazaar_saucer_000_Drop')) {throw 'Wait on one-tick restore or repeated save/drop'}
for($i=0;$i -lt 17;$i++) {
    $expected=(Read-Action $retail[277] $i).Replace('BLACK2-05_CP2','BLACK2-05_CP3')
    if((Read-Action $restore $i) -cne $expected) {throw "CP2 action $i changed"}
}
function Check-Actions($scriptText,$first,$source,$indices) {
    foreach ($i in $indices) {
        if ((Read-Action $scriptText $first) -cne (Read-Action $retail[$source] $i)) { throw "Action $first differs from $source action $i" }
        ++$first
    }
}
function Check-Consumed($scriptText,$n,$id) {
    $guid=[regex]::Match($retail[$id],' ([A-F0-9]{16}) \d+\r?\n').Groups[1].Value
    $action=Read-Action $scriptText $n
    if (!$guid -or !$action.StartsWith('1|') -or !$action.Contains("Object Guid=$guid|")) {throw "Wrong consumed trigger $guid at $n"}
}
Check-Actions $restore 17 282 0
$spent=14,29,261,290,282,365
for($i=0;$i -lt $spent.Count;$i++) { Check-Consumed $restore ($i+18) $spent[$i] }
Check-Actions $restore 24 29 0
$activate=Read-Action $retail[277] 0
if ((Read-Action $restore 25) -cne $activate.Replace('25AE5A5EF08CB800','F2A1956500010001')) {throw 'No deferred arrival'}
Check-Actions $entry 0 29 0
$move=Read-Action $retail[277] 12
$wait=Read-Action $retail[29] 1
if ((Read-Action $entry 1) -cne $wait.Replace('Delay=0.25','Delay=0.75') -or
    (Read-Action $entry 2) -cne $move.Replace('94CA625BFC8A2800','F2A1956500010002') -or
    (Read-Action $entry 3) -cne $wait.Replace('Delay=0.25','Delay=0.65') -or
    (Read-Action $entry 4) -cne $move.Replace('94CA625BFC8A2800','F2A1955600010002') -or
    (Read-Action $entry 5) -cne (Read-Action $retail[29] 2).Replace('FadeTime=3','FadeTime=0.35')) { throw 'Expected CP2, bay entry, terminal and native reveal on separate updates' }
Check-Actions $entry 6 346 @(0,2,3,4,8,9,11,12)
Check-Consumed $entry 14 354
Check-Consumed $entry 15 346
Check-Actions $entry 16 282 (2..8)
Check-Actions $entry 23 261 @(0,1)
if ((Read-Action $entry 25) -cne $activate.Replace('25AE5A5EF08CB800','94CA631C0101F801')) {throw 'Approach guard still held'}
Check-Actions $entry 26 261 2
Check-Actions $entry 27 290 0
Check-Actions $entry 28 365 0
# Each inactive bay / approach actor should wake once and only after placement.
foreach ($i in 295,297,301,393,394,395,515) {
    $guid=[regex]::Match($retail[$i],' ([A-F0-9]{16}) \d+\r?\n').Groups[1].Value
    $activations=@(16..28 | Where-Object { $a=Read-Action $entry $_; $a.StartsWith('2|') -and $a.Contains("Object Guid=$guid|") -and $a.Contains('Operation=Activate') })
    if (!$guid -or !$retail[$i].Contains('Character\Start Active=0') -or $activations.Count -ne 1) {throw "Incorrect activation for guard $i"}
}
'PASS: 17 native CP2 actions, delayed bay and terminal moves, fade-in, completed TOPHAT and seven single guard activations.'
# Check that the field, both particle emitters and both loops still follow
# the game's saucer. Neither checkpoint needs a synthetic field or lamp.
foreach($id in 307,358) {
    $link=$objects[$id]
    foreach ($field in 'Coupler\Active=1','Coupler\Parent Object=93A45DD88C767000','Coupler\Child Count=3') {
        if (!$link.Contains($field)) {throw "Missing native field attachment on coupler $id"}
    }
    foreach ($child in '93A455D90EE01000','93A4509910300400','93A45D1910375000') {
        if (!$link.Contains("\Object=$child")) {throw "Missing saucer effect $child"}
    }
}
if (!$objects[399].Contains('RenderInst\File=LO_Distortion.rigidgeom') -or
    !$objects[399].Contains('AnimSurface\IsActive=1') -or !$objects[399].Contains('AnimSurface\PlayAnim=LO_Distortion')) { throw 'Inactive distortion' }
foreach($id in 400,401) {
    if(!$objects[$id].Contains('Particle Emitter\OnActivate=1') -or
       !$objects[$id].Contains('Particle Emitter\FxFile=LO_Saucer_DIce_IMMORTAL_001.fxo')) {throw 'Missing active saucer particle effect'}
}
foreach ($field in 'Coupler\Active=1','Coupler\Parent Object=93A455D90EE14400','Coupler\Child [0]\Object=9D153959697BC000','Coupler\Child [1]\Object=9D153959697DC400') {
    if(!$objects[610].Contains($field)) {throw "Missing saucer audio attachment $field"}
}
'PASS: native saucer distortion, both particle emitters and both attached loop sources.'
if(!$terminal.Contains('Do\Action[6]\Object Guid=9D153959697F4400') -or ($restore+$entry).Contains('9D153959697F4400')) {throw 'Unexpected release sound on reload'}
if($Installed -or (Test-Path '../Area 51 Game/AREA-51/AUDIO/HOT.DFS')){
    $sources=foreach($entry in $objects){
        if($entry -match '^@\d+ (Simple )?Sound Emitter ' -and $entry -match '(?m)^Base\\ZoneInfo=19\r?$'){
            $package=[regex]::Match($entry,'Emitter\\Audio Package External Resource=([^\r\n]+)').Groups[1].Value
            $label=[regex]::Match($entry,'Emitter\\Label=([^\r\n]+)').Groups[1].Value
            "$package|$label"
        }
    }
    if ($sources.Count -ne 18) {throw "Expected 18 hangar sound sources, found $($sources.Count)"}
    $sources | node tests/hangar-audio.cjs
    if($LASTEXITCODE){throw 'Hangar audio validation failed'}
}
'PASS: original release on activation, original loop change on TOPHAT reload.'
# The direct VR lift request must match native actions, not invent movement.
$ride=$objects|Where-Object {$_ -match '^@371 TriggerEx 94CA665C567C3800 '}
$recall=$objects|Where-Object {$_ -match '^@379 TriggerEx E0AAC89D79AAE800 '}
$track=$objects|Where-Object {$_ -match '^@383 Tracker E0AACC1DA7EB6000 '}
$path=$objects|Where-Object {$_ -match '^@385 Path 93A4511C369A2400 '}
if ($ride -notmatch '(?m)^Do\\Action\[0\]\\Object Guid=E0AACC1DA7EB6000\r?$' -or $ride -notmatch '(?m)^Do\\Action\[1\]\\Object Guid=94CA665C567BA000\r?$' -or $ride -notmatch '(?m)^Do\\Action\[1\]\\Operation=Deactivate\r?$' -or $ride -notmatch '(?m)^Do\\Action\[2\]\\Object Guid=C017579E60A96C00\r?$') {throw 'Native ride actions changed'}
if ($recall -notmatch '(?m)^Do\\Action\[0\]\\Object Guid=E0AACC1DA7EB6000\r?$' -or $recall -notmatch '(?m)^Do\\Action\[1\]\\Object Guid=C017579E60A96C00\r?$') {throw 'Native recall actions changed'}
if ($track -notmatch '(?m)^Tracker\\PathGuid=93A4511C369A2400\r?$' -or $path -notmatch '(?m)^Path\\Key\[0\]\\Position=-8000,400,-11900\r?$' -or $path -notmatch '(?m)^Path\\Key\[1\]\\Position=-8000,1180,-11900\r?$' -or $path -notmatch '(?m)^Path\\Key\[1\]\\DeltaTime=6\r?$') {throw 'Native travel path changed'}
'PASS: native return lift ride and recall action lists, endpoint positions and six-second tracker path.'
'PASS: both save IDs use the same terminal-facing Checkpoint 3 with no extra bridge save.'
} finally { Pop-Location }


