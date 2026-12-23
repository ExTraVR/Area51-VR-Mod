// Run from the mod root with node tests/check-exit.mjs [level directory].
// Checks the v0.9.92 EXIT checkpoint at the maglev drop-off against retail.
import fs from 'node:fs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
function decode(dir,label){
    const file='build/exit-'+label+'-check.txt';
    execFileSync(process.execPath,['cmake/decode-level.mjs',dir,file]);
    return fs.readFileSync(file,'utf8').trimEnd().split(/(?=^@\d+ )/m).map(s=>{
        const [header,...lines]=s.split('\n'), o={guid:header.split(' ')[1]};
        for(const l of lines){
            if(!l.trim())continue;
            const at=l.indexOf('='), v=l.slice(at+1);
            o[l.slice(2,at)]=v.startsWith('"')?JSON.parse(v):v;
        }
        return o;
    });
}
const before=decode('build/rollback-exit-original','before');
const after=decode(process.argv[2]||'build/v0992-exit-level','after');
function actions(o){
    return Array.from({length:Number(o['Trigger Object\\NumIfActions'])},(_,i)=>{
        const a={type:o['Trigger Object\\AIfType['+i+']']};
        const prefix='Do\\Action['+i+']\\';
        for(const k in o) if(k.startsWith(prefix))a[k.slice(prefix.length)]=o[k];
        return a;
    });
}
const G=i=>before[i].guid;
const SAVE='F2A1957400030003', RESTORE='F2A1957400030002', MARKER='F2A1957400030001', TEXT='F2A1957400030004';
assert.equal(before.length,985); assert.equal(after.length,989);
assert.deepEqual(after.slice(985).map(o=>o.guid),[MARKER,TEXT,SAVE,RESTORE]);
// Only Enter Station #556 and the two retail restores change; each gains one action at the end.
const changed={556:SAVE,559:SAVE,342:SAVE};
for(let i=0;i<985;i++){
    if(!(i in changed)){ assert.deepEqual(after[i],before[i],'#'+i); continue; }
    const a=actions(after[i]), b=actions(before[i]);
    assert.equal(a.length,b.length+1); assert.deepEqual(a.slice(0,b.length),b);
    assert.equal(a.at(-1)['Object Guid'],changed[i]);
    assert.equal(a.at(-1).type,i===556?'2':'1');
    if(i===556) assert.equal(a.at(-1).Operation,'Activate');
}
const [marker,text,save,restore]=after.slice(985);
// Marker on the drop-off platform, facing the Grays door (+X).
assert.equal(marker['Base\\Position'],'10650,25,0'); assert.equal(marker['Base\\Rotation'],'0,1.571,0');
assert.equal(marker['Base\\ZoneInfo'],before[573]['Base\\ZoneInfo']);
// Save: inactive until the car docks, player box short of the door scripts.
assert.equal(save['Trigger Object\\Start Active'],'0');
assert.equal(save['Spatial Trigger\\Type'],'AXIS_CUBE');
assert.equal(save['Base\\Position'],'10625,400,0');
assert.equal(save['Spatial Trigger\\Cube Width'],'650');
const sa=actions(save);
assert.equal(sa.length,2); assert.equal(sa[0].type,'121');
assert.equal(sa[0]['Restore Trigger'],RESTORE); assert.equal(sa[0]['Checkpoint Name'],'GZ_CHECKPOINT_1');
assert.equal(sa[1]['Object Guid'],TEXT);
assert.equal(actions(text)[0]['Title Name'],'GZ_CHECKPOINT_1');
// Restore.
const r=actions(restore), ids=a=>a['Object Guid'];
assert.equal(r[0].Property,'Player\\Can Jump');
assert.equal(r[1]['Title Name'],'GZ_FIND_CORE');
assert.equal(r[2].type,'5'); assert.equal(r[2].Marker,MARKER);
assert.deepEqual(r.slice(3,6).map(ids),[923,927,924].map(G));
assert.equal(r[6]['Source Guid'],G(553)); assert.equal(r[8]['Set Enum'],'A_Mglv_Car_000_Idle_Off');
const destroyed=r.filter(a=>a.type==='1').map(ids);
for(const i of [675,552,536,555,556,557,565,562]) assert(destroyed.includes(G(i)),'destroys #'+i);
assert(destroyed.includes(SAVE));
// The Grays, the Grays door scripts, SETUP and the later checkpoints stay.
for(const i of [979,980,981,982,661,662,663,664,665,666,340,580,560,341,342,559])
    assert(!r.some(a=>ids(a)===G(i)),'leaves #'+i);
assert.equal(r.at(-1)?.type!==undefined,true);
assert(r.some(a=>ids(a)===TEXT&&a.Operation==='Activate'));
assert(r.some(a=>ids(a)===G(570)&&a.Operation==='Activate'));
assert(r.some(a=>ids(a)===G(146)&&a.Operation==='Deactivate'));
assert(r.some(a=>ids(a)===G(147)&&a.Operation==='Activate'));
assert(r.some(a=>ids(a)===G(144)&&a.Operation==='Activate'));
assert(r.some(a=>a['Ambient Track']==='GROUNDZERO_AMB_03_V_1'));
console.log(`PASS: EXIT drop-off checkpoint (restore has ${r.length} actions); Grays, door scripts and retail checkpoints preserved.`);
console.log('PASS: every other EXIT object identical to retail.');
