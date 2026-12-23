// Local, hash-locked patch of the owner's EXIT level ("The Last Exit",
// Ground Zero). No game assets are distributed: input is the installed
// retail archive, output stays in build. Same archive format and
// append-only method as patch-boarding.mjs.
//
// New checkpoint at the maglev drop-off: after the car ride across the
// mothership cave, before door #661 to the four working Grays. Retail
// returns a death there to the level start.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import assert from 'node:assert/strict';
const [dir,out]=process.argv.slice(2);
assert(dir && out,'usage: node patch-exit.mjs <retail EXIT> <staging dir>');
const hash=b=>crypto.createHash('sha256').update(b).digest('hex').toUpperCase();
const dfs=fs.readFileSync(path.join(dir,'LEVEL.DFS')), data=fs.readFileSync(path.join(dir,'LEVEL.000'));
assert.equal(hash(dfs),'3BB57DBBA82E12D8ACD400DFF12E56D6B80A0D171946DAFDC6C95630743A830D');
assert.equal(hash(data),'2DDBFD5F0F3C9F377D594C5FC3DED1E17F71F10A1AA6A54B53AD939CBB185008');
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
assert.equal(n,985); assert.equal(u32(orig,2),dictOrig.length);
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



const clone=ps=>ps.map(p=>({...p,v:Buffer.isBuffer(p.v)?Buffer.from(p.v):p.v}));
const vec=v=>[0,1,2].map(k=>{const b=Buffer.alloc(4);b.writeUInt32LE(parseInt(v.slice(32*k,32*k+32),2));return b.readFloatLE(0);});
const bitsVec=a=>a.map(bitsFloat).join('');
const count=o=>parseInt(prop(o,'Trigger Object\\NumIfActions').v,2);
const guidOf=i=>objects[i].guid.toString(16).toUpperCase().padStart(16,'0');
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
// Append action `index` of `source` to `target`; optionally retarget its Object Guid.
function append(target,source,index,guid){
 const k=count(target); addAction(target,source,index,k);
 if(guid) set(target,`Do\\Action[${k}]\\Object Guid`,bitsGuid(guid));
 return `Do\\Action[${k}]\\`;
}
const typeAt=(o,i)=>parseInt(prop(o,`Trigger Object\\AIfType[${i}]`).v,2);
const target=(o,i)=>prop(o,`Do\\Action[${i}]\\Object Guid`).v;

// ---- Retail facts this patch relies on (EXIT, "Ground Zero") -------------
// Track 2 (#553) carries the maglev car (#551 tracker, car mesh #558) from
// the cave station to the drop-off; its last key fires "Enter Station" #556
// (Can Jump, car Turn_Off, then "Stop in Station" #557 -> Idle_Off). The
// drop-off platform (markers #573/#574) leads to door #661 (scripts #662-#666,
// SETUP #666 sets its outside portals at load), then the four Grays
// (#979-#982) and the Black Ops room. Retail checkpoints: Checkpoint1 #580 /
// Restore #559 upstairs after the first battle, Check Point #340 / Restore2
// #342 in the Grays room (armed by "Alien Sheild 1" #336, much later). Before
// those, a death returns to the level start.
const names_={551:'',553:'Path - Track 2',556:'Enter Station',557:'Stop in Station',559:'Restore Checkpoint',342:'Restore Checkpoint2',
 340:'Check Point',580:'Checkpoint1',590:'CP Text',675:'Bring in Mag',552:'Pull in to station',536:'Activate Leave Station',555:'Switch Tracks',
 189:'TRG_maglev_pull_into_station_st',142:'TRG_SND_maglev_stop',593:'KillEmAllField',63:'TRG_mzk_3_balcony #1',
 146:'TRG_sound_1',148:'TRG_sound_3_reset',666:'SETUP'};
for(const [i,name] of Object.entries(names_)) assert.equal(strVal(prop(objects[i],'Base\\Name')),name,`#${i}`);
const restore1=objects[559], restore2=objects[342], cpSave=objects[340], cpMarker=objects[341], station=objects[573];
const enter=objects[556], cpText=objects[590], startDoor=objects[670], sound1=objects[146], sound3=objects[148], bring=objects[675];
// Restore1's maglev, field, wall, Black Ops and particle actions.
assert.equal(target(restore1,10),bitsGuid(guidOf(551)));
assert.equal(prop(restore1,'Do\\Action[10]\\Source Guid').v,bitsGuid(guidOf(553)));
{const b=Buffer.alloc(4);b.writeUInt32LE(parseInt(prop(restore1,'Do\\Action[11]\\Float Op').v,2));assert(Math.abs(b.readFloatLE(0)-25.981)<0.01);}
assert.equal(strVal(prop(restore1,'Do\\Action[12]\\Set Enum')),'A_Mglv_Car_000_Idle_Off');
assert.deepEqual([7,8,9].map(i=>target(restore1,i)),[923,927,924].map(i=>bitsGuid(guidOf(i))));
assert.deepEqual([29,30,31,32,33].map(i=>target(restore1,i)),[565,562,572,570,889].map(i=>bitsGuid(guidOf(i))));
assert.equal(strVal(prop(restore1,'Do\\Action[31]\\Operation')),'Activate');
assert.equal(strVal(prop(restore1,'Do\\Action[33]\\Operation')),'Deactivate');
assert.equal(typeAt(restore1,5),1); assert.equal(target(restore1,5),bitsGuid(guidOf(580)));
assert.equal(typeAt(restore1,6),5); assert.equal(typeAt(restore1,2),9); assert.equal(typeAt(restore1,1),51);
assert.equal(target(restore1,46),bitsGuid(guidOf(590)));
assert.equal(typeAt(restore2,3),1); assert.equal(target(restore2,3),bitsGuid(guidOf(340)));
assert.equal(count(restore1),48); assert.equal(count(restore2),31);
// The Grays stay at their terminals until Restore2.
for(const i of [979,980,981,982]) assert.equal(strVal(prop(objects[i],'SkinPropSurf\\PlayAnim')),'Gray_WorkOnComputer');
// Start-station door (#670 outbound) and its sound pair (#146, then #148).
assert.deepEqual([7,8].map(i=>target(startDoor,i)),[570,572].map(i=>bitsGuid(guidOf(i))));
assert.equal(strVal(prop(startDoor,'Do\\Action[5]\\Set Enum')),'GZ_CoreDoor_02_BckOpn');
assert.equal(target(startDoor,6),bitsGuid(guidOf(670)));
assert.equal(strVal(prop(startDoor,'Do\\Action[6]\\Operation')),'Deactivate');
assert.deepEqual([0,1,2,4,5].map(i=>target(sound1,i)),[144,286,255,85,188].map(i=>bitsGuid(guidOf(i))));
assert.deepEqual([0,1].map(i=>target(sound3,i)),[147,149].map(i=>bitsGuid(guidOf(i))));
assert.equal(typeAt(sound1,3),101);
assert.equal(typeAt(bring,0),2); assert.equal(strVal(prop(bring,'Do\\Action[0]\\Operation')),'Activate');
assert.equal(strVal(prop(enter,'Do\\Action[2]\\Operation')),'Activate'); assert.equal(count(enter),3);
assert.equal(strVal(prop(cpSave,'Spatial Trigger\\Type')),'AXIS_CUBE');
assert.equal(prop(cpSave,'Trigger Object\\Start Active').v,'0');
assert.equal(strVal(prop(cpSave,'Do\\Action[0]\\Checkpoint Name')),'GZ_CHECKPOINT_2');
assert.equal(strVal(prop(cpText,'Do\\Action[0]\\Title Name')),'GZ_CHECKPOINT_1');
assert(Math.abs(vec(prop(cpMarker,'Base\\Rotation').v)[1]+Math.PI/2)<1e-3);   // -X, as BOARDING #377

// ---- New objects --------------------------------------------------------
const markerGuid='F2A1957400030001', restoreGuid='F2A1957400030002', saveGuid='F2A1957400030003', textGuid='F2A1957400030004';
for(const g of [markerGuid,restoreGuid,saveGuid,textGuid]) assert(!objects.some(o=>o.guid===BigInt('0x'+g)));
const stationZone=prop(station,'Base\\ZoneInfo').v;
// Respawn on the drop-off platform, between the platform markers, facing door #661 (+X).
const marker={type:cpMarker.type,guid:BigInt('0x'+markerGuid),props:clone(cpMarker.props)};
set(marker,'Base\\Position',bitsVec([10650,25,0]));
set(marker,'Base\\Rotation',bitsVec([0,Math.PI/2,0]));
set(marker,'Base\\ZoneInfo',stationZone);
objects.push(marker);

const text={type:cpText.type,guid:BigInt('0x'+textGuid),props:clone(cpText.props)};
set(text,'Base\\Name','VR station CP Text');
set(text,'Base\\Position',bitsVec([10650,100,0])); set(text,'Base\\ZoneInfo',stationZone);
objects.push(text);

// The save: a copy of Check Point #340 across the drop-off platform (x 10300-10950,
// z -1000..1000), short of door #661's scripts (#664 starts at x 10975). It is
// armed only when the car reaches the station ("Enter Station" #556).
const save={type:cpSave.type,guid:BigInt('0x'+saveGuid),props:clone(cpSave.props)};
set(save,'Base\\Name','VR station checkpoint');
set(save,'Base\\Position',bitsVec([10625,400,0])); set(save,'Base\\ZoneInfo',stationZone);
set(save,'Spatial Trigger\\Cube Width',bitsFloat(650));
set(save,'Spatial Trigger\\Cube Height',bitsFloat(800));
set(save,'Spatial Trigger\\Cube Length',bitsFloat(2000));
set(save,'Do\\Action[0]\\Checkpoint Name','GZ_CHECKPOINT_1');
set(save,'Do\\Action[0]\\Restore Trigger',bitsGuid(restoreGuid));
append(save,bring,0,textGuid);
objects.push(save);
append(enter,bring,0,saveGuid);

// The restore: the drop-off moment rebuilt from retail actions.
const restore={type:restore1.type,guid:BigInt('0x'+restoreGuid),props:clone(restore1.props)};
set(restore,'Base\\Name','VR station restore');
set(restore,'Base\\Position',bitsVec([10650,100,100])); set(restore,'Base\\ZoneInfo',stationZone);
keepActions(restore,[1,2,6,7,8,9,10,11,12,29,30,31,32,33,46]);
set(restore,'Do\\Action[1]\\Title Name','GZ_FIND_CORE');      // the objective on the ride (#864 at the level start)
set(restore,'Do\\Action[2]\\Marker',bitsGuid(markerGuid));
set(restore,'Do\\Action[14]\\Object Guid',bitsGuid(textGuid));
// Consumed on the way: the save itself, the ride's one-shot scripts, the
// start area's kill field and objective, and the start music cues.
for(const i of [675,552,536,555,556,557,189,142,593,864]) append(restore,restore1,5,guidOf(i));
// Cave music as the start-station balcony cue #63 leaves it.
const music=objects[63]; assert.equal(typeAt(music,2),8); assert.equal(strVal(prop(music,'Do\\Action[2]\\Ambient Track')),'GROUNDZERO_AMB_03_V_1');
append(restore,music,2);
append(restore,restore1,5,saveGuid);
// Start-station door as left by the outbound script #670 (portals, door
// open, #670 spent; #668 stays armed for the way back).
for(const a of [3,4,5,6]) append(restore,startDoor,a);
// Its sound pair: #146 (cave tone and stream on, satellites, hallway hum
// off), then #148 (arms the return pair #147/#149). Both spent.
for(const a of [0,1,2,4,5]) append(restore,sound1,a);
append(restore,startDoor,6,guidOf(146));
for(const a of [0,1]) append(restore,sound3,a);
append(restore,startDoor,6,guidOf(148));
objects.push(restore);
// Later retail restores remove the new save, so walking back never
// replaces a newer checkpoint with this one.
append(restore1,restore1,5,saveGuid);
append(restore2,restore2,3,saveGuid);
assert.equal(count(restore),15+10+1+1+4+5+1+2+1);

const patched=encode(objects,names);
assert.equal(objects.length,n+4);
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

fs.writeFileSync(path.join(out,'manifest.json'),JSON.stringify({original:{'LEVEL.000':hash(data),'LEVEL.DFS':hash(dfs)},patched:{'LEVEL.000':hash(result),'LEVEL.DFS':hash(table)},stationSave:saveGuid,stationRestore:restoreGuid,stationMarker:markerGuid,stationText:textGuid},null,2));
console.log('Staged EXIT: checkpoint at the maglev drop-off before the Grays door.');
console.log('Patched data/DFS hashes:',hash(result),hash(table));
