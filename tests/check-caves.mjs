// Run from the mod root with node tests/check-caves.mjs [CAVES directory].
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const dir = process.argv[2] || 'build/v0976-caves-level';
function decode(root, label) {
    const out = 'build/v0976-' + label + '-caves.txt';
    execFileSync(process.execPath, ['cmake/decode-level.mjs',root,out]);
    return fs.readFileSync(out,'utf8').split(/(?=^@\d+ )/m).map(section => {
        const [header,...lines] = section.trimEnd().split('\n');
        const fields = {guid:header.split(' ')[1]};
        for (const line of lines) {
            const split = line.indexOf('=');
            const v = line.slice(split+1);
            fields[line.slice(2,split)] = v.startsWith('"') ? JSON.parse(v) : v;
        }
        return fields;
    });
}
const retail = decode('build/rollback-caves-original','retail');
const level = decode(dir,'patched');
assert.equal(level.length,1012);
for (const [i,original] of retail.entries()) {
    assert.equal(level[i].guid,original.guid);
    if (![426,529,530,531,590].includes(i)) assert.deepEqual(level[i],original);
}
function actions(i) {
    const o = level[i];
    return Array.from({length:Number(o['Trigger Object\\NumIfActions'])},(_,k) => {
        const prefix = 'Do\\Action['+k+']\\';
        const a = {type:Number(o['Trigger Object\\AIfType['+k+']'])};
        for (const key in o) if (key.startsWith(prefix)) a[key.slice(prefix.length)] = o[key];
        return a;
    });
}
const press = actions(426), initial = actions(530), stage = actions(1011);
assert.deepEqual(press[8],actions(529)[0]);
assert.equal(press[8]['Restore Trigger'],level[530].guid);
assert.equal(level[529]['Trigger Object\\Start Active'],'0');
assert.equal(level[1011]['Trigger Object\\Start Active'],'0');
assert.equal(level[1011]['Trigger Object\\Reset Style'],'DESTROY');
assert.equal(level[1011].guid,'F2A1957400010001');
assert(!initial.some(a=>a.type===101 || a.type===121));
assert.equal(initial.length,26);
assert(![...initial,...stage].some(a=>a['Object Guid']===level[429].guid),'Spotlight Light 1 keeps its retail state');
assert.deepEqual(initial.at(-2),actions(577)[1]);
assert.equal(initial.at(-1)['Object Guid'],level[1011].guid);
assert.equal(initial.at(-1).Operation,'Activate');
for (const i of [19,146,426,427,517,529,574])
    assert(initial.some(a=>a.type===1 && a['Object Guid']===level[i].guid),'Cleanup #'+i);
for (const i of [588,589])
    assert(initial.some(a=>a.PainType==='Generic_Lethal' && a['Object Guid']===level[i].guid));

// A single-tick teleport can leave the renderer in the neighboring cave.
// Require a correction after each move, followed by at least one more
// tracking tick before the next move or reveal.
assert.deepEqual(stage.map(a=>a.type),[15,101,5,101,51,101,5,1,101,51,101,15,3,27,2,2,2]);
assert.equal(stage[0].FadeColor,'0xff000000');
assert.equal(stage[1].Delay,'0.75');
assert.deepEqual(stage[2],actions(572)[2]);
assert.equal(stage[6].Marker,level[531].guid);
assert.equal(stage[6].AlignToMarker,'1');
assert.equal(stage[7]['Object Guid'],level[570].guid);
for (const i of [4,9]) {
    assert(Number(stage[i-1].Delay)>=.1 && Number(stage[i+1].Delay)>=.05);
    assert.equal(stage[i]['Object Var'],'Player\\Player');
    assert.equal(stage[i].Property,'Base\\ZoneInfo');
    assert.equal(stage[i].PropTypeS,'INT');
    assert.equal(stage[i].Code,'2');
    assert.equal(stage[i]['Int Op'],'7');
}
assert.equal(stage[11].FadeColor,'0x0');
assert.deepEqual(stage[12],press[0]);
assert.deepEqual(stage[15],press[4]);
assert.equal(actions(469)[5]['Target State'],'Open');
assert.equal(level[469]['If\\Condition[0]\\Object Guid'],level[426].guid);
console.log('PASS: single save, two cleared turrets, hidden checkpoint moves, zone recovery, reveal and gate approach.');

// Cross-check the logged position against the actual static console, floor
// and the portal plane in the PC archive, independent of marker names.
const dfs = fs.readFileSync(path.join(dir,'LEVEL.DFS'));
const data = fs.readFileSync(path.join(dir,'LEVEL.000'));
function entry(ext) {
    for (let i=0;i<dfs.readUInt32LE(20);i++) {
        const record = dfs.readUInt32LE(36)+24*i;
        const str = dfs.readUInt32LE(44)+dfs.readUInt32LE(record+12);
        if (dfs.toString('ascii',str,dfs.indexOf(0,str))!==ext) continue;
        const offset = dfs.readUInt32LE(record+16);
        return data.subarray(offset,offset+dfs.readUInt32LE(record+20));
    }
    assert.fail('Missing '+ext);
}
const surfaces = entry('.PLAYSURFACE');
const names = 28+1021*8+24*surfaces.readUInt32LE(20);
const zone7 = names+128*surfaces.readUInt32LE(12)+7*28;
function surface(index,expectedName) {
    const p = surfaces.readUInt32LE(zone7+4)+128*index;
    const name = names+128*surfaces.readUInt16LE(p+122);
    assert.equal(surfaces.toString('ascii',name,surfaces.indexOf(0,name)),expectedName);
    assert.equal(surfaces.readUInt16LE(p+120),7);
    const vector = at=>[0,4,8].map(k=>surfaces.readFloatLE(p+at+k));
    return {origin:vector(48),min:vector(64),max:vector(80)};
}
const screen = surface(163,'Ex_cpu_console_str_000.rigidgeom');
const floor = surface(385,'Ex_refinery_flr_008.rigidgeom');
const portal = entry('.ZONE').subarray(16+6*160);
assert.deepEqual([portal[136],portal[137]],[7,12]);
assert.equal(portal.readFloatLE(104),1);
assert.equal(floor.origin[2]+portal.readFloatLE(112),0);
for (const i of [0,1]) {
    assert(floor.origin[i]>portal.readFloatLE(i*4) && floor.origin[i]<portal.readFloatLE(16+i*4));
}
const feet = level[531]['Base\\Position'].split(',').map(Number);
const focus = level[427]['Base\\Position'].split(',').map(Number);
assert.deepEqual(feet,[5862,-6094,8826]);
assert.deepEqual(focus,[5882,-6010,8985]);
const fence = surface(268,'EX_Door_chainlink_001.rigidgeom');
const crate = surface(350,'Ex_crate_002.rigidgeom');
const retailGlob = retail[590]['Base\\Position'].split(',').map(Number);
const glob = level[590]['Base\\Position'].split(',').map(Number);
assert.equal(retail[590]['Glob\\IsActive'],'0');
assert.deepEqual(Object.keys(level[590]).filter(k=>level[590][k]!==retail[590][k]),['Base\\Position']);
assert(Math.hypot(retailGlob[0]-crate.origin[0],retailGlob[2]-crate.origin[2])<400);
for (const i of [373,386]) {
    const pickup = level[i]['Base\\Position'].split(',').map(Number);
    assert(Math.hypot(pickup[0]-retailGlob[0],pickup[2]-retailGlob[2])<250);
}
assert.deepEqual([glob[0],glob[2]],[retailGlob[0],retailGlob[2]]);
assert(glob[1]<=floor.min[1]-10000);
assert.deepEqual(level[429],retail[429]);
console.log('PASS: the dormant glob by the pickups at crate #350 is parked 140 m below the floor; Spotlight Light 1 is retail.');
assert(focus.every((v,i)=>v>=screen.min[i] && v<=screen.max[i]));
assert(feet.every((v,i)=>v>=floor.min[i] && v<=floor.max[i]));
assert(feet[2]+30<screen.min[2]);
const yaw = Number(level[531]['Base\\Rotation'].split(',')[1]);
assert(Math.abs(yaw-Math.atan2(focus[0]-feet[0],focus[2]-feet[2]))<.00051);
console.log('PASS: zone 7 walkway, floor origin on portal 7/12, logged button inside the console, facing within 0.03 degrees.');

// Model the two possible teleport results. In the portal case the first
// player tick crosses at t=0, after which the tracker advances from the
// eye, well clear of the portal. A property write needs another player
// tick to reach the tracker. Meta delays yield at least one update.
for (const crossesPortal of [true,false]) {
    let objectZone=11, viewZone=11, moved=false;
    const arrivals=[];
    for (const action of stage) {
        if (action.type===5) {
            arrivals.push(viewZone);
            const marker=level.find(o=>o.guid===action.Marker);
            objectZone=Number(marker['Base\\ZoneInfo']);
            moved=true;
        } else if (action.type===101) {
            if (moved && crossesPortal) objectZone=portal[137];
            viewZone=objectZone;
            moved=false;
        } else if (action.type===51) {
            objectZone=Number(action['Int Op']);
        } else if (action.FadeColor==='0x0') {
            arrivals.push(viewZone);
        }
    }
    assert.deepEqual(arrivals,[11,7,7]);
}
console.log('PASS: simulated view zones at both moves and reveal, with and without the spurious portal crossing.');
