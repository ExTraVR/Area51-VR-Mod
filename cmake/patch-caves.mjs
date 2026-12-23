// Local, hash-locked patch of the owner's CAVES level. No game
// assets are distributed: input is the installed retail archive, output
// stays in build. Same archive format and append-only method as
// patch-tophat.mjs.
//
// Excavation gate: after both turrets die (#506/#543) and retail
// Checkpoint 2 (#574), the player presses Door Control Focus #427, whose
// trigger #426 "Door Controls" unlocks gate #C4CD78989202E400 and arms the
// walk-through #469. Retail Checkpoint 3 (#529) only saves after walking
// through the gate. Save it at the press and reuse its restore ID for a
// staged entry via the two earlier checkpoint markers, under the level fade.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import assert from 'node:assert/strict';
const [dir,out]=process.argv.slice(2);
assert(dir && out,'usage: node patch-caves.mjs <retail CAVES> <staging dir>');
const hash=b=>crypto.createHash('sha256').update(b).digest('hex').toUpperCase();
const dfs=fs.readFileSync(path.join(dir,'LEVEL.DFS')), data=fs.readFileSync(path.join(dir,'LEVEL.000'));
assert.equal(hash(dfs),'FE2EE8CC6C4414E72F5E96C7FBA75DA08028FE2449654E6207849E782D48B7AE');
assert.equal(hash(data),'5ACFABE7CEAA0AAB9C92F2060D755DFE5A7FCC42E48B7B48866F15E8FD61C35F');
const u32=(b,p)=>b.readUInt32LE(p), u16=(b,p)=>b.readUInt16LE(p);
const idx=u32(dfs,36), strings=u32(dfs,44);
assert.equal(u32(dfs,40),0);
const entries=Array.from({length:u32(dfs,20)},(_,i)=>idx+24*i);
const str=(b,p)=>b.toString('ascii',p,b.indexOf(0,p));
const find=ext=>entries.find(e=>str(dfs,strings+u32(dfs,e+12))===ext);
const binEntry=find('.BIN_LEVEL'), dictEntry=find('.LEV_DICT');
assert(binEntry && dictEntry);
const readEntry=e=>data.subarray(u32(dfs,e+16),u32(dfs,e+16)+u32(dfs,e+20));
const orig=readEntry(binEntry), dictOrig=readEntry(dictEntry);
let names=dictOrig.toString('ascii').split('\0'); assert.equal(names.pop(),'');
const originalNames=names.slice();
const n=u32(orig,6), np=u32(orig,10), bs=u32(orig,14), pBase=18+16*n, bitBase=pBase+np*4;
assert.equal(n,1011); assert.equal(u32(orig,2),dictOrig.length);
assert.equal(bitBase+bs+1,orig.length);
const toBits=b=>Array.from(b,x=>x.toString(2).padStart(8,'0')).join('');
const bits=toBits(orig.subarray(bitBase)); let at=0;
const read=w=>{const r=bits.slice(at,at+w); assert.equal(r.length,w);at+=w;return r;};
const width=t=>({1:32,2:32,3:1,5:96,6:96,7:32,8:192,9:64,10:32})[t];
function readString(){const len=parseInt(read(8),2), bytes=Buffer.alloc(len);let b=0,nb=0,k=0;while(k<len){const w=Math.min(len*8-k*8-nb,8-at%8);b|=parseInt(read(w),2)<<nb;nb+=w;if(nb>=8){bytes[k++]=b&255;b>>=8;nb-=8;}}return bytes;}
const objects=[];
for(let i=0;i<n;i++){
 const p=18+16*i, count=u16(orig,p+2), first=u32(orig,p+4), guid=orig.readBigUInt64LE(p+8), type=u16(orig,p);
 const props=[];
 for(let j=0;j<count;j++){
   const q=pBase+4*(first+j), t=u16(orig,q), name=names[u16(orig,q+2)]; assert(name);
   props.push({name,t,v:width(t)?read(width(t)):readString()});
 }
 objects.push({type,guid,props});
}
const rawUsed=at;
const bitsNum=(v,w=32)=>Number(v>>>0).toString(2).padStart(w,'0');
const bitsGuid=h=>{const b=BigInt('0x'+h);return bitsNum(Number(b&0xffffffffn))+bitsNum(Number(b>>32n));};
const prop=(o,name)=>{const p=o.props.find(p=>p.name===name);assert(p,`${o.guid.toString(16)} ${name}`);return p;};
const strVal=p=>p.v.toString('ascii').replace(/\0.*$/s,'');
function set(o,name,v){
 const p=prop(o,name);
 p.v=typeof v==='string' && Buffer.isBuffer(p.v) ? Buffer.from(v+(p.v.at(-1)===0?'\0':''),'ascii') : v;
}
const bitsFloat=x=>{const b=Buffer.alloc(4);b.writeFloatLE(x);return bitsNum(b.readUInt32LE());};
function encode(list,dict){
 const parts=[], tbl=Buffer.alloc(list.length*16), properties=[]; let pos=0;
 function add(s){parts.push(s);pos+=s.length;}
 function addString(b){add(bitsNum(b.length,8));let offset=0;while(offset<b.length*8){const w=Math.min(b.length*8-offset,8-pos%8);let v=0;for(let j=0;j<w;j++){const bit=offset+j;v|=((b[bit>>3]>>(bit&7))&1)<<j;}add(v.toString(2).padStart(w,'0'));offset+=w;}}
 for(let i=0;i<list.length;i++){
  const o=list[i],p=16*i;tbl.writeUInt16LE(o.type,p);tbl.writeUInt16LE(o.props.length,p+2);tbl.writeUInt32LE(properties.length,p+4);tbl.writeBigUInt64LE(o.guid,p+8);
  for(const pr of o.props){let ix=dict.indexOf(pr.name);if(ix<0){ix=dict.length;dict.push(pr.name);}assert(ix<32768);const entry=Buffer.alloc(4);entry.writeUInt16LE(pr.t);entry.writeUInt16LE(ix,2);properties.push(entry);if(Buffer.isBuffer(pr.v))addString(pr.v);else add(pr.v);}
 }
 const used=pos; const stream=parts.join('');const streamBytes=Buffer.alloc(Math.ceil(pos/8)+1);
 for(let i=0;i<stream.length;i+=8)streamBytes[i>>3]=parseInt(stream.slice(i,i+8).padEnd(8,'0'),2);
 const dictionary=Buffer.from(dict.join('\0')+'\0','ascii'), hdr=Buffer.from(orig.subarray(0,18));
 hdr.writeUInt32LE(dictionary.length,2);hdr.writeUInt32LE(list.length,6);hdr.writeUInt32LE(properties.length,10);hdr.writeUInt32LE(Math.ceil(pos/8),14);
 return {bin:Buffer.concat([hdr,tbl,...properties,streamBytes]),dictionary,used,stream};
}
// Verify every decoded property and bit exactly before altering anything.
const round=encode(objects,originalNames.slice());
assert.equal(round.used,rawUsed);assert.equal(round.stream,bits.slice(0,rawUsed));
assert(round.dictionary.equals(dictOrig));
assert(round.bin.subarray(0,bitBase).equals(orig.subarray(0,bitBase)));
console.log(`Original ${n} objects and ${np} properties round-trip exactly (${rawUsed} bits).`);

const byGuid=g=>{const i=objects.findIndex(o=>o.guid===BigInt('0x'+g));assert(i>=0,g);return objects[i];};
const focus=byGuid('C4CD789892156400'), press=byGuid('C4CD78989214B800');
const cp3=byGuid('AE5A81DC24FE2800'), restore=byGuid('AE5A81DC2503B000');
const approach=byGuid('C4CD7919DE5E3400');
assert.equal(objects.indexOf(focus),427); assert.equal(objects.indexOf(press),426);
assert.equal(objects.indexOf(cp3),529); assert.equal(objects.indexOf(restore),530);
assert.equal(strVal(prop(focus,'Pos\\DisplayTitle')),'EX04_DIS_GATE_CONTROLS');
assert.equal(prop(focus,'Pos\\TriggerGuid').v,bitsGuid('C4CD78989214B800'));
assert.equal(strVal(prop(press,'Base\\Name')),'Door Controls');
assert.equal(strVal(prop(press,'Do\\Action[0]\\Target State')),'Closed');
assert.equal(prop(press,'Do\\Action[4]\\Object Guid').v,bitsGuid('C4CD7919DE5E3400')); // #469 gate walk-through
assert.equal(strVal(prop(press,'Do\\Action[7]\\Title Name')),'EX04_OBJ_SEARCH_EDGAR');
assert.equal(parseInt(prop(press,'Trigger Object\\NumIfActions').v,2),8);
assert.equal(strVal(prop(cp3,'Trigger Object\\Type')),'SPATIAL');
assert.equal(prop(cp3,'Trigger Object\\Start Active').v,'1');
assert.equal(prop(cp3,'Trigger Object\\AIfType[0]').v,bitsNum(121));
assert.equal(strVal(prop(cp3,'Do\\Action[0]\\Checkpoint Name')),'EX04_EXC2_CHECKPT3');
assert.equal(prop(cp3,'Do\\Action[0]\\Restore Trigger').v,bitsGuid('AE5A81DC2503B000'));
// The restore removes the terminal and its walk-in save and places the player past the gate.
assert.equal(prop(restore,'Do\\Action[10]\\Object Guid').v,bitsGuid('C4CD789892156400'));
assert.equal(prop(restore,'Do\\Action[2]\\Object Guid').v,bitsGuid('AE5A81DC24FE2800'));
assert.equal(prop(restore,'Do\\Action[3]\\Marker').v,bitsGuid('AE5A81DC25047C00'));

function addAction(target,source,oldIndex,newIndex){
 const type=prop(source,`Trigger Object\\AIfType[${oldIndex}]`);
 const count=prop(target,'Trigger Object\\NumIfActions');assert.equal(parseInt(count.v,2),newIndex);
 const insert=target.props.findIndex(p=>p.name==='Trigger Object\\Type');assert(insert>=0);
 target.props.splice(insert,0,{...type,name:`Trigger Object\\AIfType[${newIndex}]`});
 const prefix=`Do\\Action[${oldIndex}]\\`;
 const actions=source.props.filter(p=>p.name.startsWith(prefix));assert(actions.length>0);
 target.props.push(...actions.map(p=>({...p,name:`Do\\Action[${newIndex}]\\`+p.name.slice(prefix.length),v:Buffer.isBuffer(p.v)?Buffer.from(p.v):p.v})));
 count.v=bitsNum(newIndex+1);
}
addAction(press,cp3,0,8);       // save Checkpoint 3 when the gate is unlocked
set(cp3,'Trigger Object\\Start Active','0'); // no second save after walking through
const cp1restore=byGuid('AE5A845CA02B3000');
const cp2restore=byGuid('AE5A8F1D4D984000');
assert.equal(objects.indexOf(cp1restore),577);
assert.equal(objects.indexOf(cp2restore),572);
assert.equal(prop(cp1restore,'Do\\Action[1]\\Marker').v,bitsGuid('AE5A845CA02EA800'));
assert.equal(prop(cp2restore,'Do\\Action[2]\\Marker').v,bitsGuid('AE5A879DC7BA5800'));
assert.equal(prop(cp2restore,'Trigger Object\\AIfType[3]').v,bitsNum(1));
assert.equal(prop(cp2restore,'Do\\Action[3]\\Object Guid').v,bitsGuid('C4CD775876A88800'));
for(const k of [6,7]){
 assert.equal(strVal(prop(restore,`Do\\Action[${k}]\\PainType`)),'Generic_Lethal');
}
assert.equal(prop(restore,'Do\\Action[6]\\Object Guid').v,bitsGuid('C4CD7FD8722FB001'));
assert.equal(prop(restore,'Do\\Action[7]\\Object Guid').v,bitsGuid('C4CD72D6D0534403'));
assert.equal(strVal(prop(restore,'Do\\Action[8]\\Target State')),'Locked');
// Only the CP3 restore uses this marker. Both the original focus point
// and the player's standing position are recorded in the 11:44 play log.
const marker=byGuid('AE5A81DC25047C00');
assert.equal(objects.indexOf(marker),531);
assert.equal(strVal(prop(marker,'Base\\Name')),'move player');
const vec=v=>[0,1,2].map(k=>{const b=Buffer.alloc(4);b.writeUInt32LE(parseInt(v.slice(32*k,32*k+32),2));return b.readFloatLE(0);});
const bitsVec=a=>a.map(bitsFloat).join('');
assert.deepEqual(vec(prop(marker,'Base\\Position').v),[5100,-6080,9210]);
assert.deepEqual(vec(prop(marker,'Base\\Rotation').v),[0,0,0]);
const markerBits=bitsGuid('AE5A81DC25047C00');
const users=objects.filter(o=>o!==marker&&o.props.some(p=>!Buffer.isBuffer(p.v)&&p.t===9&&p.v===markerBits));
assert.deepEqual(users,[restore]);
// The move action teleports the player's feet to the marker. Use the
// recorded standing position from the gate press with 1 cm of clearance
// for the rounded coordinates, so the player starts at walkway height.
const spawn=[5862,-6094,8826];
assert.deepEqual(vec(prop(focus,'Base\\Position').v),[5882,-6010,8985]);
assert.deepEqual(vec(prop(objects[153],'Base\\Position').v),[2267,-6157,5750]);
assert.deepEqual(vec(prop(objects[582],'Base\\Position').v),[5855,-6050,8715]);
const gateZone=prop(focus,'Base\\ZoneInfo').v;
assert.equal(gateZone,bitsNum(7));
assert.equal(prop(marker,'Base\\ZoneInfo').v,gateZone);
assert.equal(prop(objects[582],'Base\\ZoneInfo').v,gateZone);
const [terminalX,,terminalZ]=vec(prop(focus,'Base\\Position').v);
const faceYaw=Math.fround(Math.atan2(terminalX-spawn[0],terminalZ-spawn[2]));
set(marker,'Base\\Position',bitsVec(spawn));
set(marker,'Base\\Rotation',bitsVec([0,faceYaw,0]));
assert.deepEqual(vec(prop(marker,'Base\\Position').v),spawn);
assert.deepEqual(vec(prop(marker,'Base\\Rotation').v),[0,faceYaw,0]);
assert.equal(prop(restore,'Do\\Action[8]\\Door Guid').v,bitsGuid('C4CD78989202E400'));
assert.equal(prop(press,'Do\\Action[0]\\Door Guid').v,prop(restore,'Do\\Action[8]\\Door Guid').v);

// The unlocked door has proximity logic disabled. The player approach
// trigger opens it and arms the post-gate leapers, but only after the
// spent button trigger is gone. Restore that path from the terminal.
assert.equal(objects.indexOf(approach),469);
assert.equal(prop(approach,'Trigger Object\\Start Active').v,'0');
assert.equal(strVal(prop(approach,'Spatial Trigger\\Activation Triggers')),'PLAYER');
assert.equal(prop(approach,'If\\Condition[0]\\Object Guid').v,bitsGuid('C4CD78989214B800'));
assert.equal(strVal(prop(approach,'If\\Condition[0]\\Operation')),'Does NOT exist');
assert.equal(prop(approach,'Do\\Action[5]\\Door Guid').v,prop(restore,'Do\\Action[8]\\Door Guid').v);
assert.equal(strVal(prop(approach,'Do\\Action[5]\\Target State')),'Open');
assert.equal(prop(approach,'Do\\Action[0]\\Object Guid').v,prop(restore,'Do\\Action[13]\\Object Guid').v);
// CheckPointMgr deletes #530 after a single tick. As at TOPHAT, start a
// separate one-shot to run the waits, the remaining moves and the reveal.
const fade=byGuid('AE5A869B58D89000');
const stageGuid='F2A1957400010001';
assert(!objects.some(o=>o.guid===BigInt('0x'+stageGuid)));
assert.equal(objects.indexOf(fade),19);
assert.equal(prop(fade,'Do\\Action[0]\\FadeColor').v,bitsNum(0xff000000));
assert.equal(prop(fade,'Do\\Action[2]\\FadeColor').v,bitsNum(0));
assert.equal(prop(fade,'Trigger Object\\AIfType[1]').v,bitsNum(101));
const count=o=>parseInt(prop(o,'Trigger Object\\NumIfActions').v,2);
function oneShot(template,guid,name){
 assert.equal(strVal(prop(template,'Trigger Object\\Type')),'SIMPLE');
 assert.equal(strVal(prop(template,'Trigger Object\\Behavior')),'ONCE');
 assert.equal(strVal(prop(template,'Trigger Object\\Reset Style')),'DESTROY');
 assert.equal(prop(template,'RootConditionData\\NumIfConditions').v,bitsNum(0));
 assert.equal(prop(template,'Trigger Object\\NumElseActions').v,bitsNum(0));
 const props=template.props.filter(p=>!p.name.startsWith('Trigger Object\\AIfType[') &&
                                     !p.name.startsWith('Do\\Action[')).map(p=>({...p}));
 const trigger={type:template.type,guid,props};
 set(trigger,'Base\\Name',name);
 set(trigger,'Trigger Object\\NumIfActions',bitsNum(0));
 set(trigger,'Trigger Object\\Start Active','0');
 return trigger;
}
function append(target,source,index){
 const next=count(target);
 assert(next<64);
 addAction(target,source,index,next);
 return 'Do\\Action['+next+']\\';
}
const initial=oneShot(cp2restore,restore.guid,'VR CAVES checkpoint 3');
const stage=oneShot(fade,BigInt('0x'+stageGuid),'VR CAVES gate arrival');
set(stage,'Base\\Position',prop(cp2restore,'Base\\Position').v);
set(stage,'Base\\ZoneInfo',gateZone);
function consume(object){
 const action=append(initial,restore,2);
 set(initial,action+'Object Guid',bitsGuid(object.guid.toString(16)));
}
function wait(seconds){
 const action=append(stage,fade,1);
 set(stage,action+'Delay',bitsFloat(seconds));
}

// A dormant alien glob (#590) sits beside the health and plasma grenade
// pickups in front of crate #350. alien_glob::OnRenderTransparent draws
// its nucleus sprite even while inactive, and in VR that billboard shows
// as a flat translucent disc that turns with the right controller. With
// IsActive=0 it runs no logic and nothing references it, so park it far
// below the map, where the floor hides it and the far plane culls it.
const glob=byGuid('AE5A8A5C21704801');
assert.equal(objects.indexOf(glob),590);
const globAt=vec(prop(glob,'Base\\Position').v);
assert.deepEqual(globAt,[6340,-6080,Math.fround(9167.711)]);
assert.equal(prop(glob,'Glob\\IsActive').v,'0');
assert(!objects.some(o=>o!==glob && o.props.some(p=>p.v===bitsGuid(glob.guid.toString(16)))));
set(glob,'Base\\Position',bitsVec([globAt[0],-20000,globAt[2]]));
assert.deepEqual(vec(prop(glob,'Base\\Position').v),[globAt[0],-20000,globAt[2]]);

// The refinery floor's origin (5220,-6100,11400) lies on portal 7/12.
// actor::Teleport seeds the tracker there (retail 004F86D6..004F8723).
// The first tracking update can count the trip to the eyes as a crossing.
// Let that update run, then set the player's zone through native action 51.
// The next update takes the main zone from the player (00442886..004428A9).
const playerProperty=objects[21];
assert.equal(prop(playerProperty,'Trigger Object\\AIfType[0]').v,bitsNum(51));
assert.equal(strVal(prop(playerProperty,'Do\\Action[0]\\Object Var')),'Player\\Player');
assert.equal(strVal(prop(playerProperty,'Do\\Action[0]\\ObjType')),'Player');
assert.equal(prop(playerProperty,'Do\\Action[0]\\Code').v,bitsNum(2));
function settleOnWalkway(){
 wait(.10);
 const action=append(stage,playerProperty,0);
 set(stage,action+'PropTypeS','INT');
 set(stage,action+'Property','Base\\ZoneInfo');
 const value=prop(stage,action+'Set Bool');
 value.name=action+'Int Op';
 value.t=2;
 value.v=gateZone;
}

// Restore the cleared arena before placing the player at the tunnel end.
// Keep CP2's cleanup and pipe logic, CP3's objective and encounter state.
// The CP1 move is independent of its guard spawners and introduction.
consume(fade);
append(initial,fade,0);
append(initial,restore,0); // CP3 audio state
append(initial,restore,1); // search for Edgar
append(initial,restore,2); // retire the walk-in save
for(const k of [1,3,4,5,6,7,8,9,10,11,13,14,15]) append(initial,cp2restore,k);
for(const k of [4,5,10,15,18]) append(initial,restore,k);
// Spotlight Light 1 (#429) keeps its retail state (v0.9.75 turned it off;
// the user asked for it back once it proved not to be the flat circle).
consume(press);
append(initial,cp1restore,1);
const start=append(initial,restore,0);
set(initial,start+'Object Guid',bitsGuid(stageGuid));

append(stage,fade,0);
wait(.75);
append(stage,cp2restore,2);
settleOnWalkway();
wait(.55); // 0.65 s total at CP2
append(stage,restore,3);
// Retire the inactive waypoint in the same tick as the final move. The
// headset can now distinguish this arrival from walking during the fade.
assert.equal(prop(restore,'Do\\Action[16]\\Object Guid').v,bitsGuid('AE5A85DD1381A400'));
assert.equal(prop(objects[570],'Nav Point\\Start Active').v,'0');
append(stage,restore,16);
settleOnWalkway();
wait(.06); // give the corrected zone a frame before the reveal
const reveal=append(stage,fade,2);
set(stage,reveal+'FadeTime',bitsFloat(.35));
append(stage,press,0);    // unlock the gate
append(stage,restore,9);  // navigation
append(stage,restore,12); // post-gate leaper
append(stage,press,4);    // arm #469, which opens the gate on approach
append(stage,restore,17); // CP3 text
objects[530]=initial;
objects.push(stage);

const patched=encode(objects,names);
assert.equal(objects.length,n+1);
assert.equal(parseInt(prop(press,'Trigger Object\\NumIfActions').v,2),9);
assert.equal(count(initial),26);
assert.equal(count(stage),17);

// Append-only: the two rebuilt entries go after the original data.
const align=(x,a=2048)=>Math.ceil(x/a)*a;
const binAt=align(data.length), dictAt=align(binAt+patched.bin.length), total=align(dictAt+patched.dictionary.length);
const result=Buffer.alloc(total);data.copy(result);patched.bin.copy(result,binAt);patched.dictionary.copy(result,dictAt);
const table=Buffer.from(dfs);
for(const [e,start,len] of [[binEntry,binAt,patched.bin.length],[dictEntry,dictAt,patched.dictionary.length]]){table.writeUInt32LE(start,e+16);table.writeUInt32LE(len,e+20);}
assert.equal(u32(table,48),data.length);table.writeUInt32LE(total,48);
function crc(b){let c=0;for(const v of b){c^=v<<8;for(let j=0;j<8;j++)c=((c<<1)^((c&0x8000)?0x1021:0))&0xffff;}return c;}
const originalCrc=Buffer.from(dfs);originalCrc.writeUInt32LE(0,8);assert.equal(crc(originalCrc),u32(dfs,8));
table.writeUInt32LE(0,8);table.writeUInt32LE(crc(table),8);
assert(result.subarray(0,data.length).equals(data));
for(const e of entries)if(e!==binEntry&&e!==dictEntry)assert(table.subarray(e,e+24).equals(dfs.subarray(e,e+24)));
fs.mkdirSync(out,{recursive:true});fs.writeFileSync(path.join(out,'LEVEL.000'),result);fs.writeFileSync(path.join(out,'LEVEL.DFS'),table);
fs.writeFileSync(path.join(out,'manifest.json'),JSON.stringify({original:{'LEVEL.000':hash(data),'LEVEL.DFS':hash(dfs)},patched:{'LEVEL.000':hash(result),'LEVEL.DFS':hash(table)},pressAction:8,checkpoint:'EX04_EXC2_CHECKPT3',retiredTrigger:'AE5A81DC24FE2800',stageGuid,spawn,faceYaw},null,2));
console.log('Staged CAVES gate checkpoint with tunnel, walkway and terminal moves.');
console.log('Patched data/DFS hashes:',hash(result),hash(table));
