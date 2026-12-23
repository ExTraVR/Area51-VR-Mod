// Local, hash-locked patch of the owner's BOARDING level (Excavation 3).
// No game assets are distributed: input is the installed retail archive,
// output stays in build. Same archive format and append-only method as
// patch-caves.mjs.
//
// Scientist at the cleared checkpoint: focus #335 runs "Go To Door" #301
// only on X. #301 proceeds when Checkpoint Enemies #300 and both tunnel
// groups are dead and "Leaper 3" no longer exists. That leaper is spawned
// by "Second Leaper" #362 on the walk to the scientist, which only clears
// it (and the tunnel spawns) 30 s later. Shorten that to 10 s, and add a
// repeating player trigger around his standing area #411 that runs #301
// as soon as the player is near, while Globals\ScientistTree is 1.
//
// Dynamite: "(TEMP) Focus Object C4" #623 opens the case (C4 Count +1) but
// reacts only within 1.5 m. Widen that to 2.5 m. The wall (#625 -> #628)
// and the bullet trigger on the placed dynamite (#627) stay retail.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import assert from 'node:assert/strict';
const [dir,out]=process.argv.slice(2);
assert(dir && out,'usage: node patch-boarding.mjs <retail BOARDING> <staging dir>');
const hash=b=>crypto.createHash('sha256').update(b).digest('hex').toUpperCase();
const dfs=fs.readFileSync(path.join(dir,'LEVEL.DFS')), data=fs.readFileSync(path.join(dir,'LEVEL.000'));
assert.equal(hash(dfs),'27AAC17FD57CB0164AB14A32767E8B8A40868889692F3C0AF39448A4534203B5');
assert.equal(hash(data),'DC9C237BD7A1024C9FF58A66C3B400983831361054DCE183BC2E5ED89FA1DC54');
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
assert.equal(n,1007); assert.equal(u32(orig,2),dictOrig.length);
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

const byGuid=g=>{const i=objects.findIndex(o=>o.guid===BigInt('0x'+g));assert(i>=0,g);return objects[i];};
const caseFocus=byGuid('A91CA918957B5000'), pickup=byGuid('C4CD7F184645DC00');
const wall=byGuid('C4CD7D184680CC00'), placing=byGuid('C4CD77188B055800');
const second=byGuid('82D6085BED49F400'), goToDoor=byGuid('82D601DB25701000');
const area=byGuid('EC33CBDD92202800'), sciFocus=byGuid('82D6071B6E064400'), sciOpen=byGuid('82D601DB252C5000');
assert.deepEqual([caseFocus,pickup,wall,placing,second,goToDoor,area,sciFocus,sciOpen].map(o=>objects.indexOf(o)),[623,622,625,628,362,301,411,335,298]);
assert.equal(strVal(prop(caseFocus,'Pos\\DisplayTitle')),'EX04_DYNAMITE');
assert.equal(prop(caseFocus,'Pos\\TriggerGuid').v,bitsGuid('C4CD7F184645DC00'));
assert.equal(prop(caseFocus,'Pos\\InteractDist').v,bitsFloat(150));
assert.equal(prop(wall,'Pos\\TriggerGuid').v,bitsGuid('C4CD77188B055800'));
assert.equal(strVal(prop(second,'Base\\Name')),'Second Leaper');
assert.equal(prop(second,'Trigger Object\\AIfType[3]').v,bitsNum(101));
assert.equal(prop(second,'Do\\Action[3]\\Delay').v,bitsFloat(30));
assert.equal(prop(second,'Do\\Action[14]\\Object Var').v.toString('ascii').replace(/\0.*$/s,''),'100 Leaper Spawns\\Leaper 3');
assert.equal(strVal(prop(goToDoor,'Base\\Name')),'Go To Door');
assert.equal(prop(sciFocus,'Pos\\TriggerGuid').v,bitsGuid('82D601DB25701000'));
assert.equal(prop(sciFocus,'Pos\\SpatialGuid').v,bitsGuid('EC33CBDD92202800'));
assert.equal(strVal(prop(sciOpen,'Do\\Action[2]\\Variable')),'Globals\\ScientistTree');
assert.equal(prop(sciOpen,'Do\\Action[2]\\Int Op').v,bitsNum(1));
assert.equal(prop(goToDoor,'Do\\Action[2]\\Int Op').v,bitsNum(999));

// 1. Easier reach at the dynamite case.
set(caseFocus,'Pos\\InteractDist',bitsFloat(250));
// 2. The ambush leaper and tunnel spawns are cleared 10 s after the walk-in.
set(second,'Do\\Action[3]\\Delay',bitsFloat(10));
// 3. The scientist asks as soon as the player is near.
const askGuid='F2A1957400020001';
assert(!objects.some(o=>o.guid===BigInt('0x'+askGuid)));
const ask={type:area.type,guid:BigInt('0x'+askGuid),props:area.props.map(p=>({...p,v:Buffer.isBuffer(p.v)?Buffer.from(p.v):p.v}))};
set(ask,'Base\\Name','VR scientist asks');
assert.equal(prop(ask,'Trigger Object\\Start Active').v,'0');
set(ask,'Trigger Object\\Start Active','1');
assert.equal(prop(ask,'Trigger Object\\Delay Time').v,bitsFloat(7));
set(ask,'Trigger Object\\Delay Time',bitsFloat(0));
assert.equal(strVal(prop(ask,'Trigger Object\\Behavior')),'ONCE');
set(ask,'Trigger Object\\Behavior','REPEATING');
assert.equal(strVal(prop(ask,'Spatial Trigger\\Activation Triggers')),'PLAYER');
for(const k of ['Cube Width','Cube Length']){
 assert.equal(prop(ask,'Spatial Trigger\\'+k).v,bitsFloat(250));
 set(ask,'Spatial Trigger\\'+k,bitsFloat(450));
}
assert.equal(prop(ask,'RootConditionData\\NumIfConditions').v,bitsNum(0));
assert.equal(prop(placing,'RootConditionData\\CIfType[0]').v,bitsNum(5));
const cut=ask.props.findIndex(p=>p.name==='RootConditionData\\NumIfConditions');
ask.props.splice(cut,0,{...prop(placing,'RootConditionData\\CIfType[0]')});
set(ask,'RootConditionData\\NumIfConditions',bitsNum(1));
const after=ask.props.findIndex(p=>p.name==='RootConditionData\\NumElseConditions')+1;
const cond=placing.props.filter(p=>p.name.startsWith('If\\Condition[0]\\')).map(p=>({...p,v:Buffer.isBuffer(p.v)?Buffer.from(p.v):p.v}));
ask.props.splice(after,0,...cond);
set(ask,'If\\Condition[0]\\Variable','Globals\\ScientistTree');
set(ask,'If\\Condition[0]\\Operation','=');
assert.equal(prop(ask,'If\\Condition[0]\\Check Int').v,bitsNum(1));
addAction(ask,second,2,0);
set(ask,'Do\\Action[0]\\Object Guid',bitsGuid('82D601DB25701000'));
addAction(ask,second,3,1);
set(ask,'Do\\Action[1]\\Delay',bitsFloat(12));
objects.push(ask);

const clone=ps=>ps.map(p=>({...p,v:Buffer.isBuffer(p.v)?Buffer.from(p.v):p.v}));
// 4. v0.9.79: the dynamite case waits for the Black Ops ambush. "100 Activate
// PPL" #593 (walking between the bay doors) and its checkpoint copy #789
// spawn BlackOP 1 / BlackOp 2. They now also start "VR dynamite ready", a
// copy of "085 Activate Turret 1" #228 (SIMPLE, ONCE, polled) whose two
// conditions say both Black Ops no longer exist; it then activates #623.
const spawnA=byGuid('A91CA2588BAF7800'), spawnB=byGuid('82D602DBF2FAE800'), template=byGuid('82D6051B0A1FB800');
assert.deepEqual([spawnA,spawnB,template].map(o=>objects.indexOf(o)),[593,789,228]);
for(const s of [spawnA,spawnB]){
 assert.equal(strVal(prop(s,'Do\\Action[2]\\Storage Var')),'100 BlackOps\\BlackOP 1');
 assert.equal(strVal(prop(s,'Do\\Action[3]\\Storage Var')),'100 BlackOps\\BlackOp 2');
 assert.equal(prop(s,'Trigger Object\\NumIfActions').v,bitsNum(5));
}
assert.equal(prop(caseFocus,'FocusObject\\Active').v,'1');
set(caseFocus,'FocusObject\\Active','0');
const readyGuid='F2A1957400020002';
assert(!objects.some(o=>o.guid===BigInt('0x'+readyGuid)));
const ready={type:template.type,guid:BigInt('0x'+readyGuid),props:clone(template.props)};
set(ready,'Base\\Name','VR dynamite ready');
assert.equal(prop(ready,'Trigger Object\\Start Active').v,'0');
set(ready,'Trigger Object\\Update Rate',bitsFloat(0.5));
const varCond=goToDoor.props.filter(p=>p.name.startsWith('If\\Condition[3]\\'));
assert.equal(strVal(prop(goToDoor,'If\\Condition[3]\\Operation')),'Does NOT exist');
for(const [k,name] of [[0,'100 BlackOps\\BlackOP 1'],[1,'100 BlackOps\\BlackOp 2']]){
 const pre=`If\\Condition[${k}]\\`;
 const at=ready.props.findIndex(p=>p.name.startsWith(pre));
 ready.props=ready.props.filter(p=>!p.name.startsWith(pre));
 ready.props.splice(at,0,...clone(varCond).map(p=>({...p,name:pre+p.name.slice('If\\Condition[3]\\'.length)})));
 set(ready,pre+'Object Var',name);
 set(ready,pre+'OrderOptions\\Index',bitsNum(k));
 assert.equal(prop(ready,pre+'LogicFlag').v,bitsNum(1));   // AND
}
ready.props=ready.props.filter(p=>!p.name.startsWith('Do\\Action[1]\\') && p.name!=='Trigger Object\\AIfType[1]');
set(ready,'Trigger Object\\NumIfActions',bitsNum(1));
set(ready,'Do\\Action[0]\\Object Guid',bitsGuid('A91CA918957B5000'));
objects.push(ready);
for(const s of [spawnA,spawnB]){ addAction(s,template,0,5); set(s,'Do\\Action[5]\\Object Guid',bitsGuid(readyGuid)); }

// 5. Faster turret exit: "Conditional Exit" #318 polls every 0.5 s (was 1)
// and waits 1.5 s (was 5); "Exit Turret" #307 starts within 0.25 s (was 2).
// Worst case from the last kill to leaving the turret: about 2.75 s.
const condExit=byGuid('82D6041B2F362000'), exitTurret=byGuid('82D60C9B29075800');
assert.deepEqual([condExit,exitTurret].map(o=>objects.indexOf(o)),[318,307]);
assert.equal(prop(condExit,'Trigger Object\\Update Rate').v,bitsFloat(1));
assert.equal(prop(condExit,'Do\\Action[0]\\Delay').v,bitsFloat(5));
assert.equal(prop(condExit,'Do\\Action[2]\\Object Guid').v,bitsGuid('82D60C9B29075800'));
assert.equal(prop(exitTurret,'Trigger Object\\Update Rate').v,bitsFloat(2));
set(condExit,'Trigger Object\\Update Rate',bitsFloat(0.5));
set(condExit,'Do\\Action[0]\\Delay',bitsFloat(1.5));
set(exitTurret,'Trigger Object\\Update Rate',bitsFloat(0.25));

// 6. v0.9.81: a checkpoint the moment the manned turret room is cleared.
// "Checkpoint Enemies" #300 = Black Ops #480/#481 (turret gunners), snipers
// #490/#488 and #871. "085 Activate Checkpoint 4" #422 (entering the room)
// wakes them; it now also starts "VR turret room cleared", a copy of the
// scientist's clear check #332 (group has no living actors), which saves a
// checkpoint with the CHECKPT0 title. Its restore is a copy of retail
// Restore0 #826, which already respawns in this room (marker #377, zone 12):
// black, fade in, move to a new marker at the floor cover spot #440 in the
// room's centre facing the turrets, destroy the five enemies and #422, and
// set the "get the scientist" objective. The scientist's room is left as at
// level start, so his intro and clear check replay when you return.
// The retail Restore0 / Restore1 remove the new save trigger.
const vec=v=>[0,1,2].map(k=>{const b=Buffer.alloc(4);b.writeUInt32LE(parseInt(v.slice(32*k,32*k+32),2));return b.readFloatLE(0);});
const bitsVec=a=>a.map(bitsFloat).join('');
const restore0=byGuid('EC33C29D4E655C00'), restore1=byGuid('82D6081BF2EDE000'), clearCheck=byGuid('82D6071B6E0A3000');
const startTurrets=byGuid('82D60C9B28EB6C00'), wake=byGuid('EC33C4DD98E22800'), marker377=byGuid('EC33C29D4E63A800');
const cover=byGuid('EC33C6DE2C1CD000');
assert.deepEqual([restore0,restore1,clearCheck,startTurrets,wake,marker377,cover].map(o=>objects.indexOf(o)),[826,787,332,305,422,377,440]);
assert.equal(prop(clearCheck,'If\\Condition[0]\\Object Guid').v,bitsGuid('82D601DB2567C401'));
assert.equal(strVal(prop(clearCheck,'If\\Condition[0]\\Property')),'Group\\Has Living Actors');
assert.equal(prop(startTurrets,'Trigger Object\\AIfType[18]').v,bitsNum(121));
assert.equal(strVal(prop(startTurrets,'Do\\Action[18]\\Checkpoint Name')),'EX04_EXC3_CHECKPT0');
assert.equal(prop(wake,'Trigger Object\\NumIfActions').v,bitsNum(10));
assert.equal(prop(restore0,'Trigger Object\\NumIfActions').v,bitsNum(31));
assert.equal(prop(restore1,'Trigger Object\\NumIfActions').v,bitsNum(18));
assert.deepEqual(vec(prop(cover,'Base\\Position').v),[11720,-6100,16590]);
assert.equal(prop(cover,'Base\\ZoneInfo').v,prop(marker377,'Base\\ZoneInfo').v);
const enemies=['C4CD7B1A1D6D2401','A91CA69842A38401','A91CA69842A38C01','82D6095BF2B04C01','C4CD7D1A1D5AF801'];
enemies.forEach((g,k)=>assert.equal(prop(restore0,`Do\\Action[${6+k}]\\Object Guid`).v,bitsGuid(g)));
assert.equal(prop(restore0,'Do\\Action[4]\\Marker').v,bitsGuid('EC33C29D4E63A800'));
assert.equal(prop(restore0,'Do\\Action[23]\\Object Guid').v,bitsGuid('EC33C4DD98E22800'));
assert.equal(prop(restore0,'Trigger Object\\AIfType[23]').v,bitsNum(1));
assert.equal(prop(restore0,'Trigger Object\\AIfType[5]').v,bitsNum(9));

// Keep only the listed actions of a trigger, renumbered in that order.
function keepActions(o,keep){
 const typeOf=k=>prop(o,`Trigger Object\\AIfType[${k}]`);
 const types=keep.map(k=>({...typeOf(k)}));
 const acts=keep.map(k=>o.props.filter(p=>p.name.startsWith(`Do\\Action[${k}]\\`)));
 const at=o.props.findIndex(p=>p.name.startsWith('Trigger Object\\AIfType['));
 o.props=o.props.filter(p=>!p.name.startsWith('Trigger Object\\AIfType[') && !p.name.startsWith('Do\\Action['));
 o.props.splice(at,0,...types.map((t,i)=>({...t,name:`Trigger Object\\AIfType[${i}]`})));
 acts.forEach((list,i)=>{const pre=`Do\\Action[${keep[i]}]\\`;o.props.push(...list.map(p=>({...p,name:`Do\\Action[${i}]\\`+p.name.slice(pre.length)})));});
 set(o,'Trigger Object\\NumIfActions',bitsNum(keep.length));
}
const markerGuid='F2A1957400020003', restoreGuid='F2A1957400020004', saveGuid='F2A1957400020005';
for(const g of [markerGuid,restoreGuid,saveGuid]) assert(!objects.some(o=>o.guid===BigInt('0x'+g)));
const spawnAt=[11720,-6110,16590];
const marker={type:marker377.type,guid:BigInt('0x'+markerGuid),props:clone(marker377.props)};
set(marker,'Base\\Position',bitsVec(spawnAt));
assert(Math.abs(vec(prop(marker,'Base\\Rotation').v)[1]+Math.PI/2)<1e-5);   // facing -X, the turrets, as #377
objects.push(marker);

const restore={type:restore0.type,guid:BigInt('0x'+restoreGuid),props:clone(restore0.props)};
set(restore,'Base\\Name','VR turret room restore');
keepActions(restore,[2,3,4,5,6,7,8,9,10,23]);
set(restore,'Do\\Action[2]\\Marker',bitsGuid(markerGuid));
set(restore,'Do\\Action[3]\\Title Name','EX04_GET_SCIENTIST');
objects.push(restore);

const save={type:clearCheck.type,guid:BigInt('0x'+saveGuid),props:clone(clearCheck.props)};
set(save,'Base\\Name','VR turret room cleared');
assert.equal(prop(save,'Trigger Object\\Start Active').v,'0');
set(save,'Trigger Object\\Update Rate',bitsFloat(0.5));
keepActions(save,[]);
addAction(save,startTurrets,18,0);
set(save,'Do\\Action[0]\\Restore Trigger',bitsGuid(restoreGuid));
objects.push(save);
// The restore also removes the save trigger.
addAction(restore,restore0,6,10); set(restore,'Do\\Action[10]\\Object Guid',bitsGuid(saveGuid));
// Show the waypoint on the scientist, as his clear check #332 does.
addAction(restore,clearCheck,0,11);
assert.equal(prop(restore,'Do\\Action[11]\\Object Guid').v,bitsGuid('82D606DBC3EECC00'));
// 7. v0.9.81b: the bridge. Drawbridge #190 starts raised ("opened"); the
// green "Bridge Control" #191 runs "085 Extend Bridge" #192, which plays
// "closing" (extends it), lights button #13 and wakes the room. Our restore
// now extends the bridge the same way and retires the button, so you can
// cross back. Retail gives the bridge no sound, though the level's own
// SFX_Excavation_SL1_C package has DRAWBRIDGE_DEPLOY_START / _STOP: two new
// positional emitters (copies of the dynamite latch emitter #923) play them,
// and a small waiter (copy of #192's wait on IsAnimDone) stops the start
// sound and plays the stop sound when the bridge is down.
const bridge=byGuid('A91CA21891000000'), extend=byGuid('A91CA21891039800'), latch=byGuid('25AE5D5C00B54400');
assert.deepEqual([bridge,extend,latch].map(o=>objects.indexOf(o)),[190,192,923]);
assert.equal(strVal(prop(bridge,'AnimSurface\\PlayAnim')),'Ex_DrawBridge000_opened');
assert.equal(strVal(prop(extend,'Do\\Action[4]\\Set Enum')),'Ex_DrawBridge000_closing');
assert.equal(prop(extend,'Do\\Action[2]\\Object Guid').v,bitsGuid('A91CA2189102E000'));
assert.equal(strVal(prop(extend,'Do\\Action[2]\\Operation')),'Deactivate');
assert.equal(strVal(prop(extend,'Do\\Action[3]\\Set Enum')),'Ex_Gate_button_on');
assert.equal(prop(extend,'Trigger Object\\AIfType[5]').v,bitsNum(102));
assert.equal(strVal(prop(extend,'Do\\Action[5]\\Conditional[0]\\Property')),'AnimSurface\\IsAnimDone');
assert.equal(prop(extend,'Trigger Object\\NumIfActions').v,bitsNum(12));
assert.equal(strVal(prop(latch,'Simple Sound Emitter\\Audio Package External Resource')),'SFX_Excavation_SL1_C.audiopkg');
assert.equal(prop(latch,'Simple Sound Emitter\\Play 2D').v,'0');
const startSndGuid='F2A1957400020006', stopSndGuid='F2A1957400020007', waiterGuid='F2A1957400020008';
for(const g of [startSndGuid,stopSndGuid,waiterGuid]) assert(!objects.some(o=>o.guid===BigInt('0x'+g)));
function emitter(guid,label){
 const e={type:latch.type,guid:BigInt('0x'+guid),props:clone(latch.props)};
 set(e,'Base\\Name','VR '+label); set(e,'Simple Sound Emitter\\Label',label);
 set(e,'Base\\Position',bitsVec([10900,-6050,16600])); set(e,'Base\\ZoneInfo',prop(bridge,'Base\\ZoneInfo').v);
 objects.push(e); return e;
}
emitter(startSndGuid,'DRAWBRIDGE_DEPLOY_START'); emitter(stopSndGuid,'DRAWBRIDGE_DEPLOY_STOP');
const waiter={type:extend.type,guid:BigInt('0x'+waiterGuid),props:clone(extend.props)};
set(waiter,'Base\\Name','VR bridge sound stop'); set(waiter,'Trigger Object\\Update Rate',bitsFloat(0.1));
set(waiter,'Trigger Object\\Reset Style','DESTROY');
keepActions(waiter,[5]);
addAction(waiter,extend,1,1); set(waiter,'Do\\Action[1]\\Object Guid',bitsGuid(startSndGuid));   // Deactivate
addAction(waiter,extend,0,2); set(waiter,'Do\\Action[2]\\Object Guid',bitsGuid(stopSndGuid));    // Activate
assert.equal(strVal(prop(waiter,'Do\\Action[1]\\Operation')),'Deactivate');
assert.equal(strVal(prop(waiter,'Do\\Action[2]\\Operation')),'Activate');
objects.push(waiter);
// Start sound + waiter, run alongside the bridge animation (#192 and restore).
function bridgeSound(t){
 const k=parseInt(prop(t,'Trigger Object\\NumIfActions').v,2);
 addAction(t,extend,0,k); set(t,`Do\\Action[${k}]\\Object Guid`,bitsGuid(startSndGuid));
 addAction(t,extend,0,k+1); set(t,`Do\\Action[${k+1}]\\Object Guid`,bitsGuid(waiterGuid));
 return k;
}
// #192: start sound just before the bridge animation (action 4), waiter just after.
const k192=bridgeSound(extend);
keepActions(extend,[0,1,2,3,k192,4,k192+1,5,6,7,8,9,10,11]);
assert.equal(strVal(prop(extend,'Do\\Action[5]\\Set Enum')),'Ex_DrawBridge000_closing');
// Restore: retire the button, light it, extend the bridge, nav links, sound.
const kr=parseInt(prop(restore,'Trigger Object\\NumIfActions').v,2);
// #192's actions after the reorder: 1 nav off, 2 button off, 3 button lit, 5 bridge, 11/12 nav links.
[1,2,3,5,11,12].forEach((a,j)=>addAction(restore,extend,a,kr+j));
assert.equal(strVal(prop(restore,`Do\\Action[${kr+3}]\\Set Enum`)),'Ex_DrawBridge000_closing');
assert.equal(strVal(prop(restore,`Do\\Action[${kr+1}]\\Operation`)),'Deactivate');
bridgeSound(restore);

// The room-clear save follows the first conversation. Restore the
// scientist at its final booth marker and state 1, ready for #301's
// original follow-up dialogue and escort when the player returns.
function restoreAction(source,index){
 const k=parseInt(prop(restore,'Trigger Object\\NumIfActions').v,2);
 addAction(restore,source,index,k);
 return 'Do\\Action['+k+']\\';
}
const tree=restoreAction(sciOpen,2);
assert.equal(prop(restore,tree+'Int Op').v,bitsNum(1));
for(const i of [347,349,348,350]){
 const a=restoreAction(restore0,6);
 set(restore,a+'Object Guid',bitsGuid(objects[i].guid.toString(16)));
}
const scientistMove=restoreAction(objects[463],0);
assert.equal(prop(objects[350],'Do\\Action[14]\\Destination Guid').v,bitsGuid(objects[351].guid.toString(16)));
set(restore,scientistMove+'Marker',bitsGuid(objects[351].guid.toString(16)));
restoreAction(sciOpen,0); // the door state at the end of the conversation
// #400 normally arms the clear check on the outbound walk. The player
// now starts past it, so restore that link explicitly.
assert.equal(prop(objects[400],'Do\\Action[1]\\Object Guid').v,bitsGuid(clearCheck.guid.toString(16)));
restoreAction(objects[400],1);

addAction(wake,startTurrets,9,10);
assert.equal(strVal(prop(wake,'Do\\Action[10]\\Operation')),'Activate');
set(wake,'Do\\Action[10]\\Object Guid',bitsGuid(saveGuid));
for(const [r,k] of [[restore0,31],[restore1,18]]){ addAction(r,restore0,6,k); set(r,`Do\\Action[${k}]\\Object Guid`,bitsGuid(saveGuid)); }

const patched=encode(objects,names);
assert.equal(objects.length,n+8);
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

fs.writeFileSync(path.join(out,'manifest.json'),JSON.stringify({original:{'LEVEL.000':hash(data),'LEVEL.DFS':hash(dfs)},patched:{'LEVEL.000':hash(result),'LEVEL.DFS':hash(table)},askGuid,readyGuid,turretSave:saveGuid,turretRestore:restoreGuid,turretMarker:markerGuid,bridgeStartSound:startSndGuid,bridgeStopSound:stopSndGuid,bridgeSoundStop:waiterGuid},null,2));
console.log('Staged BOARDING: scientist asks when near, 10 s ambush clear, dynamite case after the Black Ops, 3 s turret exit.');
console.log('Patched data/DFS hashes:',hash(result),hash(table));
