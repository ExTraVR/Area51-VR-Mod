// Run from the mod root with node tests/check-hotzone.mjs [level directory].
// Checks the beta v0.1.16 HOTZONE checkpoint in the generator room against retail.
import fs from 'node:fs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
function decode(dir,label){
    const file='build/hotzone-'+label+'-check.txt';
    execFileSync(process.execPath,['cmake/decode-level.mjs',dir,file]);
    return fs.readFileSync(file,'utf8').trimEnd().split(/(?=^@\d+ )/m).map(s=>{
        const [header,...lines]=s.split('\n'), o={guid:header.split(' ')[1]};
        for(const l of lines){
            if(!l.trim())continue;
            const at=l.indexOf('='), v=l.slice(at+1).trimEnd();
            o[l.slice(2,at)]=v.startsWith('"')?JSON.parse(v):v;
        }
        return o;
    });
}
const before=decode('build/rollback-hotzone-original','before');
const after=decode(process.argv[2]||'build/v0118-hotzone-level','after');
function actions(o){
    return Array.from({length:Number(o['Trigger Object\\NumIfActions'])},(_,i)=>{
        const a={type:o['Trigger Object\\AIfType['+i+']']};
        const prefix='Do\\Action['+i+']\\';
        for(const k in o) if(k.startsWith(prefix))a[k.slice(prefix.length)]=o[k];
        return a;
    });
}
const G=i=>before[i].guid;
const MARKER='F2A1958000040001', MCCANN='F2A1958000040002', SAVE='F2A1958000040003', RESTORE='F2A1958000040004', TEXT='F2A1958000040005';
assert.equal(before.length,1116); assert.equal(after.length,1121);
assert.deepEqual(after.slice(1116).map(o=>o.guid),[MARKER,MCCANN,TEXT,SAVE,RESTORE]);
// Only "021 Start Electric waves" #921 changes: it arms the save as its last action.
for(let i=0;i<1116;i++){
    if(i!==921){ assert.deepEqual(after[i],before[i],'#'+i); continue; }
    const a=actions(after[i]), b=actions(before[i]);
    assert.equal(a.length,b.length+1); assert.deepEqual(a.slice(0,b.length),b);
    assert.equal(a.at(-1).type,'2'); assert.equal(a.at(-1)['Object Guid'],SAVE); assert.equal(a.at(-1).Operation,'Activate');
}
const [marker,mccann,text,save,restore]=after.slice(1116);
// Respawn 14.5 ft in front of the first field (#922, near face x -550), centred on
// the lane (z -5250), facing it (-X).
assert.equal(marker['Base\\Position'],'-108,40,-5250'); assert.equal(marker['Base\\Rotation'],'0,-1.571,0');
assert.equal(marker['Base\\ZoneInfo'],'22');
assert.equal(mccann['Base\\Position'],before[948]['Base\\Position']);
// Save: inactive until #921 runs, inside the entrance, our title.
assert.equal(save['Trigger Object\\Start Active'],'0');
assert.equal(save['Trigger Object\\Type'],'SPATIAL'); assert.equal(save['Spatial Trigger\\Type'],'AXIS_CUBE');
assert.equal(save['Spatial Trigger\\Activation Triggers'],'PLAYER');
const sa=actions(save);
assert.equal(sa.length,1); assert.equal(sa[0].type,'121');
assert.equal(sa[0]['Restore Trigger'],RESTORE); assert.equal(sa[0]['Checkpoint Name'],'VR_BLUE_CHECKPT_GENERATOR');
assert.equal(actions(text)[0]['Title Name'],'VR_BLUE_CHECKPT_GENERATOR');
assert.equal(actions(text)[1]['Title Name'],'BLUE_OBJ_LINK_UP');
// Restore: plain state changes only. No dialog, cinema, fade, goto or blocking action.
const r=actions(restore), ids=a=>a['Object Guid'];
for(const a of r) assert(!['0','15','21','22','23','105','120'].includes(a.type),'type '+a.type);
for(const a of r) if('Block' in a) assert.equal(a.Block,'0');
assert.equal(restore['Trigger Object\\Type'],'SIMPLE'); assert.equal(restore['Trigger Object\\Start Active'],'0');
const moves=r.filter(a=>a.type==='5');
assert.deepEqual(moves.map(a=>[a['Object Var'],a.Marker]),
    [['Globals\\PlayerGuid',MARKER],['Globals\\Cripsy',G(674)],['Globals\\Ramirez',G(675)],['Globals\\McCan',MCCANN]]);
assert(r.some(a=>a.type==='2'&&ids(a)===TEXT));
const destroyed=r.filter(a=>a.type==='1').map(ids);
for(const i of [700,744,122,655,713,714,758,666,759,711,701,775,947,956,921,994,1001,1002,164,165])
    assert(destroyed.includes(G(i)),'destroys #'+i);
assert(destroyed.includes(SAVE));
// Fields on, as #921 starts them.
for(const i of [918,919,922,942,925]) assert(r.some(a=>a.type==='2'&&ids(a)===G(i)&&a.Operation==='Activate'),'activates #'+i);
assert(r.some(a=>a.type==='2'&&ids(a)===G(659)&&a.Operation==='Deactivate'));
// McCann's console state: power-off armed, his reminder on, door #6 unlocked.
assert(r.some(a=>a.type==='2'&&ids(a)===G(908)&&a.Operation==='Activate'));
assert(r.some(a=>a.type==='2'&&ids(a)===G(751)&&a.Operation==='Activate'));
assert(r.some(a=>a.type==='3'&&a['Door Guid']===G(6)&&a['Target State']==='Closed'));
assert(r.some(a=>a['Ambient Track']==='BLUE_AMB_COMBO_4'));
// The lever, power, McCann's death scene, the final battle and the level end stay as retail.
for(const i of [906,907,908,909,910,926,946,667,689,690,737,761,772,780,977,996,998])
    assert(!r.some(a=>ids(a)===G(i)&&a.type==='1'),'leaves #'+i);
assert(!r.some(a=>a.type==='50'),'no Gen Room variable changes');
const waypoint=fs.readFileSync('src/waypoint.hpp','utf8');
assert(waypoint.includes('generatorLeverId=0x'+G(906)+'ull'));
assert(waypoint.includes('generatorRerouteId=0x'+G(909)+'ull'));
assert.equal(before[906]['Base\\Position'],'-2965,545,-5185');
assert.equal(before[906]['Pos\\TriggerGuid'],G(909));
assert.equal(before[909]['Trigger Object\\Start Active'],'0');
assert.equal(actions(before[909])[11]['Object Guid'],G(906));
assert(!r.some(a=>ids(a)===G(909)),'the restore waits for the player to use the lever');
console.log(`PASS: HOTZONE generator checkpoint (restore has ${r.length} actions); lever, power and McCann's scene preserved.`);
console.log('PASS: every other HOTZONE object identical to retail.');
