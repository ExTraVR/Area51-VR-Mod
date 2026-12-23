// Local, hash-locked patch of the owner's HOTZONE level (the first Blue
// level). No game assets are distributed: input is the installed retail
// archive, output stays in build. Same archive format and append-only
// method as patch-exit.mjs.
//
// New checkpoint inside the generator room, facing the electric fields the
// player hops to reach the catwalk and the lever. Retail returns a death
// there to the bridges (CHECKPT1). No cutscene runs on the way in.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import assert from 'node:assert/strict';
const [dir,out]=process.argv.slice(2);
assert(dir && out,'usage: node patch-hotzone.mjs <retail HOTZONE> <staging dir>');
const hash=b=>crypto.createHash('sha256').update(b).digest('hex').toUpperCase();
const dfs=fs.readFileSync(path.join(dir,'LEVEL.DFS')), data=fs.readFileSync(path.join(dir,'LEVEL.000'));
assert.equal(hash(dfs),'20BDE544D69427DDBCD84CA00B8CFE5D2866E35071B59CF2D1A3AF3192A81746');
assert.equal(hash(data),'4B0275F80D41060A39E9ED5DF2A4AC1101CBC3E7EF33CA180EC633E7505CC3A1');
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
assert.equal(n,1116); assert.equal(u32(orig,2),dictOrig.length);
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
// Append action `index` of `source` to `target`; optionally retarget a guid field.
function append(target,source,index,guid,field='Object Guid'){
 const k=count(target); addAction(target,source,index,k);
 if(guid) set(target,`Do\\Action[${k}]\\${field}`,bitsGuid(guid));
 return `Do\\Action[${k}]\\`;
}
const typeAt=(o,i)=>parseInt(prop(o,`Trigger Object\\AIfType[${i}]`).v,2);
const target=(o,i,f='Object Guid')=>prop(o,`Do\\Action[${i}]\\${f}`).v;
const tg=i=>bitsGuid(guidOf(i));
const varAt=(o,i)=>strVal(prop(o,`Do\\Action[${i}]\\Object Var`));

// ---- Retail facts this patch relies on (HOTZONE, the first Blue level) ----
// The generator room sits behind door #6 (locked until McCann starts at the
// console: "Found Generator" #701 -> "McCan working on console" #947 -> #956
// sets #6 Closed). "021 Start Electric waves" #921 (SPATIAL, start active)
// just inside the door switches on the three moving electric fields
// (#918/#925 trackers, #919/#922/#942 damage fields) in the lane at z -5250.
// The player hops them to the ladder and catwalk, where "Turn Power Off" #908
// (armed by #947) leads to the reroute and the lever #906 -> "020 Turn Power
// On" #909, which removes the fields and starts McCann's death scene.
// Retail checkpoints: CHECKPT0 #202 (restore #131) and CHECKPT1 "Contact
// Bridges" #700 (restore "Checkpoint Cray" #130). A death in the generator
// room returns to the bridges.
const names_={130:'Trigger - Checkpoint Cray',202:'',700:'Trigger - Contact Bridges',744:'Trigger - Contact Bridges B',
 921:'021 Start Electric waves',947:'McCan working on console',956:'',1001:'TRG_mzk_CHECKPOINT_2_Cray',
 1002:'TRG_mzk_up the stairwell of doo',994:'TRG_mzk_resume_battle',655:'Trigger - McCann Strafe Run',
 666:'Move McCan Forward',759:'Move McCan Forward B',701:'Trigger - Found Generator',775:'Trigger - Found Generator',
 711:'Trigger - Reminder',908:'Trigger - Turn Power Off',751:'Trigger - McCann Reminder',122:'Trigger - Master Start B',
 160:'',909:'020 Turn Power On',995:'TRG_mzk_entering_generator - da'};
for(const [i,name] of Object.entries(names_)) assert.equal(strVal(prop(objects[i],'Base\\Name')),name,`#${i}`);
const cray=objects[130], cp0=objects[202], waves=objects[921], console_=objects[947], door=objects[956];
const music=objects[1001], stair=objects[1002], bridgesB=objects[744], forwardB=objects[759], text0=objects[160];
assert.equal(count(cray),18);
assert.deepEqual([1,2].map(i=>[typeAt(cray,i),target(cray,i)]),[[2,tg(160)],[2,tg(384)]]);
assert.deepEqual([3,4,16,17].map(i=>[typeAt(cray,i),target(cray,i)]),[[1,tg(700)],[1,tg(122)],[1,tg(164)],[1,tg(165)]]);
assert.deepEqual([5,6,7,8].map(i=>[typeAt(cray,i),varAt(cray,i),target(cray,i,'Marker')]),
 [[5,'Globals\\PlayerGuid',tg(743)],[5,'Globals\\Cripsy',tg(674)],[5,'Globals\\McCan',tg(676)],[5,'Globals\\Ramirez',tg(675)]]);
assert.deepEqual([9,10,11].map(i=>[typeAt(cray,i),varAt(cray,i)]),[[51,'Globals\\Cripsy'],[51,'Globals\\McCan'],[51,'Globals\\Ramirez']]);
for(const i of [12,13,14]) assert.equal(typeAt(cray,i),51);
assert.equal(typeAt(cray,15),2); assert.equal(target(cray,15),tg(744));
assert.equal(count(waves),6); for(let i=0;i<6;i++) assert.equal(typeAt(waves,i),2);
assert.deepEqual([0,1,2,3,4,5].map(i=>target(waves,i)),[659,918,919,922,942,925].map(tg));
assert.equal(strVal(prop(waves,'Do\\Action[0]\\Operation')),'Deactivate');
assert.equal(strVal(prop(waves,'Trigger Object\\Type')),'SPATIAL'); assert.equal(prop(waves,'Trigger Object\\Start Active').v,'1');
assert.equal(count(console_),9);
assert.equal(typeAt(console_,0),51); assert.equal(varAt(console_,0),'Globals\\McCan');
assert.equal(typeAt(console_,2),21); assert.equal(target(console_,2,'Destination Guid'),tg(948));
assert.equal(typeAt(console_,3),2); assert.equal(target(console_,3),tg(908));
assert.equal(typeAt(console_,6),2); assert.equal(target(console_,6),tg(751));
assert.equal(typeAt(console_,7),24); assert.equal(prop(console_,'Do\\Action[7]\\Block').v,'0');
assert.equal(typeAt(door,1),3); assert.equal(target(door,1,'Door Guid'),tg(6)); assert.equal(strVal(prop(door,'Do\\Action[1]\\Target State')),'Closed');
assert.equal(count(music),11); for(let i=0;i<10;i++) assert.equal(typeAt(music,i),1);
assert.equal(typeAt(stair,0),8); assert.equal(strVal(prop(stair,'Do\\Action[0]\\Ambient Track')),'BLUE_AMB_COMBO_4');
assert.equal(typeAt(bridgesB,10),2); assert.equal(target(bridgesB,10),tg(658));
assert.equal(typeAt(forwardB,5),51); assert.equal(strVal(prop(forwardB,'Do\\Action[5]\\Property')),'Character\\Flags\\Never Play Reload Anim');
assert.equal(count(text0),2); assert.equal(strVal(prop(text0,'Do\\Action[0]\\Title Name')),'BLUE_1-1_CHECKPT1');
assert.equal(strVal(prop(text0,'Do\\Action[1]\\Title Name')),'BLUE_OBJ_LINK_UP');
assert.equal(count(cp0),1); assert.equal(typeAt(cp0,0),121); assert.equal(strVal(prop(cp0,'Spatial Trigger\\Type')),'AXIS_CUBE');
// Door #6 starts locked; the room floor is y 0 (door, consoles, McCann's spot #948).
assert.equal(strVal(prop(objects[6],'Door\\Initial State')),'LOCKED');

// ---- New objects --------------------------------------------------------
const markerGuid='F2A1958000040001', mcGuid='F2A1958000040002', saveGuid='F2A1958000040003', restoreGuid='F2A1958000040004', textGuid='F2A1958000040005';
for(const g of [markerGuid,mcGuid,saveGuid,restoreGuid,textGuid]) assert(!objects.some(o=>o.guid===BigInt('0x'+g)));
const zone=prop(waves,'Base\\ZoneInfo').v; assert.equal(parseInt(zone,2),22);
const markerOf=(guid,pos,yaw)=>{const m={type:objects[743].type,guid:BigInt('0x'+guid),props:clone(objects[743].props)};
 set(m,'Base\\Position',bitsVec(pos)); set(m,'Base\\Rotation',bitsVec([0,yaw,0])); set(m,'Base\\ZoneInfo',zone); objects.push(m); return m;};
// Respawn inside door #6, in the entrance aisle (x -1000, clear of the
// console rows from x -1300), facing the field lane about 12 m ahead (-Z).
// User, Dec 18: 4-5 ft in front of the first field, then 10 ft further back (14.5 ft, 442 cm).
// Field #922 is an axis cube at x -600 (width 100 cm along x, length 600 along z),
// so its near face is x -550. Stand 442 cm east of it at the lane's centre
// line z -5250, facing -X (yaw -pi/2: forward is (sin yaw, 0, cos yaw)).
markerOf(markerGuid,[-108,40,-5250],-Math.PI/2);
// McCann at his console spot (the Goto target #948 of #947).
markerOf(mcGuid,[-1325,0,-4050],Math.PI);

const CP_ID='VR_BLUE_CHECKPT_GENERATOR'; // "CHECKPOINT: Generator Room", supplied by the DLL's string hook
const text={type:text0.type,guid:BigInt('0x'+textGuid),props:clone(text0.props)};
set(text,'Base\\Name','VR generator CP Text');
set(text,'Base\\Position',bitsVec([-1000,200,-3800])); set(text,'Base\\ZoneInfo',zone);
set(text,'Do\\Action[0]\\Title Name',CP_ID);
objects.push(text);

// The save: a copy of CHECKPT0 #202 inside the entrance, past #921's
// volume. It is armed by #921 itself, so it can only fire once the player
// is in the room with the fields running.
const save={type:cp0.type,guid:BigInt('0x'+saveGuid),props:clone(cp0.props)};
set(save,'Base\\Name','VR generator checkpoint');
set(save,'Base\\Position',bitsVec([-1000,200,-3750])); set(save,'Base\\ZoneInfo',zone);
set(save,'Trigger Object\\Start Active','0');
set(save,'Spatial Trigger\\Cube Width',bitsFloat(400));
set(save,'Spatial Trigger\\Cube Height',bitsFloat(400));
set(save,'Spatial Trigger\\Cube Length',bitsFloat(300));
set(save,'Do\\Action[0]\\Checkpoint Name',CP_ID);
set(save,'Do\\Action[0]\\Restore Trigger',bitsGuid(restoreGuid));
objects.push(save);
append(waves,cray,1,saveGuid);   // t2 Activate

// The restore: CP1's own setup without the bridge replay, then everything
// between the bridges and the generator room, ending with McCann at the
// console and the fields running. No dialog, cinema or blocking action.
const restore={type:cray.type,guid:BigInt('0x'+restoreGuid),props:clone(cray.props)};
set(restore,'Base\\Name','VR generator restore');
set(restore,'Base\\Position',bitsVec([-1000,200,-3850])); set(restore,'Base\\ZoneInfo',zone);
keepActions(restore,[1,2,3,4,5,6,8,9,11,12,13,14,16,17,7]);
// 0: CP text (now our title + the same LINK_UP objective), 4: player, 14: McCann
set(restore,'Do\\Action[0]\\Object Guid',bitsGuid(textGuid));
set(restore,'Do\\Action[4]\\Marker',bitsGuid(markerGuid));
set(restore,'Do\\Action[14]\\Marker',bitsGuid(mcGuid));
// Music: retire every cue up to the bridges (#1001's list), the bridges'
// resume cue and the stairwell cue, and play the stairwell track.
for(let a=0;a<10;a++) append(restore,music,a);
for(const i of [994,1001,1002]) append(restore,cray,3,guidOf(i));
append(restore,stair,0);
// Bridges: the nav point #744 enables, then the scripted run to the
// generator (strafe run, its invisible walls, McCann's moves, the reminders,
// "Found Generator"), all spent.
append(restore,bridgesB,10);
for(const i of [700,744,655,713,714,758,666,759,711,701,775]) append(restore,cray,3,guidOf(i));
append(restore,forwardB,5);
// McCann at the console (#947 without the run, the speech and the head turn).
append(restore,console_,0);   // no sticky cover
append(restore,console_,7);   // idle loop, non-blocking
append(restore,console_,3);   // arm "Turn Power Off" #908
append(restore,console_,6);   // McCann's reminder
append(restore,door,1);       // door #6 unlocked (Closed), as #956 leaves it
append(restore,cray,3,guidOf(947)); append(restore,cray,3,guidOf(956));
// The fields, as #921 starts them; #921 and the save are spent.
for(let a=0;a<6;a++) append(restore,waves,a);
append(restore,cray,3,guidOf(921));
append(restore,cray,3,saveGuid);
objects.push(restore);
assert.equal(count(restore),15+10+3+1+1+11+1+5+2+6+2);
assert.equal(count(waves),7);

const patched=encode(objects,names);
assert.equal(objects.length,n+5);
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
fs.writeFileSync(path.join(out,'manifest.json'),JSON.stringify({original:{'LEVEL.000':hash(data),'LEVEL.DFS':hash(dfs)},patched:{'LEVEL.000':hash(result),'LEVEL.DFS':hash(table)},generatorSave:saveGuid,generatorRestore:restoreGuid,generatorMarker:markerGuid,mccannMarker:mcGuid,generatorText:textGuid,restoreActions:count(restore)},null,2));
console.log('Staged HOTZONE: checkpoint inside the generator room, facing the electric fields.');
console.log('Patched data/DFS hashes:',hash(result),hash(table));
