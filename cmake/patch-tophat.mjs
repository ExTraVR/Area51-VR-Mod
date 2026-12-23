// Local, hash-locked patch of the owner's FLYNOBJS level. No game assets are
// distributed: input is the installed retail archive, output stays in build.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import assert from 'node:assert/strict';
const [dir,out]=process.argv.slice(2);
assert(dir && out,'usage: node patch-tophat.mjs <retail FLYNOBJS> <staging dir>');
const hash=b=>crypto.createHash('sha256').update(b).digest('hex').toUpperCase();
const dfs=fs.readFileSync(path.join(dir,'LEVEL.DFS')), data=fs.readFileSync(path.join(dir,'LEVEL.000'));
assert.equal(hash(dfs),'80A9A6FE1E9BF04E3048F442BCF64CE4ABB65EB2BDC52E4417C94CD5D0DE79B8');
assert.equal(hash(data),'92D1E310E3A8CF6E111249D4EA8D806D476C5AA0592C4482F64F1F07787486F8');
const u32=(b,p)=>b.readUInt32LE(p), u16=(b,p)=>b.readUInt16LE(p);
const idx=u32(dfs,36), strings=u32(dfs,44), end=strings+u32(dfs,28);
assert.equal(u32(dfs,40),0); // no per-sector CRC table on this retail PC archive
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
assert.equal(n,717); assert.equal(u32(orig,2),dictOrig.length);
assert.equal(bitBase+bs+1,orig.length); // exporter writes one trailing byte
const toBits=b=>Array.from(b,x=>x.toString(2).padStart(8,'0')).join('');
const bits=toBits(orig.subarray(bitBase)); let at=0;
const read=w=>{const r=bits.slice(at,at+w); assert.equal(r.length,w);at+=w;return r;};
const width=t=>({1:32,2:32,3:1,5:96,6:96,7:32,8:192,9:64,10:32})[t];
// Raw string bits are byte chunks with little-endian bit order across an
// unaligned start. Decode and re-encode at the actual new stream alignment.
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
const bitsFloat=x=>{const b=Buffer.alloc(4);b.writeFloatLE(x);return bitsNum(b.readUInt32LE());};
const prop=(o,name)=>{const p=o.props.find(p=>p.name===name);assert(p,`${o.guid.toString(16)} ${name}`);return p;};
const strVal=p=>p.v.toString('ascii').replace(/\0.*$/s,'');
const strLike=(p,s)=>Buffer.from(s+(p.v.at(-1)===0?'\0':''),'ascii');
function set(o,name,v){const p=prop(o,name);p.v=typeof v==='string'&&Buffer.isBuffer(p.v)?strLike(p,v):v;}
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
if(!round.bin.subarray(0,bitBase).equals(orig.subarray(0,bitBase))){let ds=[];for(let i=0;i<bitBase;i++)if(round.bin[i]!==orig[i]){ds.push([i,round.bin[i],orig[i]]);if(ds.length>=15)break;}console.log({rawUsed,bs,ds});} assert(round.bin.subarray(0,bitBase).equals(orig.subarray(0,bitBase)));
console.log(`Original ${n} objects and ${np} properties round-trip exactly (${rawUsed} bits).`);

const clone=o=>({type:o.type,guid:o.guid,props:o.props.map(p=>({...p,v:Buffer.isBuffer(p.v)?Buffer.from(p.v):p.v}))});
// Build from a pristine retail level every time. #277 is the working
// CP2 restore. #552 is the *later* retail bridge restore, which must
// not be used as a template for a start in the saucer hangar.
const terminal=objects[346], cp=objects[543], cp2=objects[277];
const restoreGuid='E0AAC95CEB0BC000',legacyGuid='F2A1955600010001',markerGuid='F2A1955600010002';
assert.equal(terminal.guid,0x65F50D18B0CE2800n);
assert.equal(cp2.guid,0x94CA625BFC8A7000n);
assert.equal(objects[552].guid,BigInt('0x'+restoreGuid));
assert.equal(prop(cp,'Do\\Action[0]\\Restore Trigger').v,bitsGuid(restoreGuid));
assert.equal(strVal(prop(cp,'Do\\Action[0]\\Checkpoint Name')),'BLACK2-05_CP3');
assert.equal(strVal(prop(terminal,'Do\\Action[11]\\Set Enum')),'LO_Lazaar_saucer_000_HoverDown');
assert.equal(strVal(prop(terminal,'Do\\Action[10]\\Conditional[0]\\Property')),'AnimSurface\\IsAnimDone');
assert.equal(prop(cp,'Trigger Object\\AIfType[0]').v,bitsNum(121));
assert.equal(prop(cp2,'Trigger Object\\NumIfActions').v,bitsNum(17));
assert(!objects.some(o=>[BigInt('0x'+legacyGuid),BigInt('0x'+markerGuid)].includes(o.guid)));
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
// Move the one and only retail CP3 save to the end of TOPHAT. Keep
// the localized name, GUID and debug settings. No extra bridge autosave.
addAction(terminal,cp,0,13);
set(cp,'Trigger Object\\Start Active','0');
const stageGuid='F2A1956500010001', bayGuid='F2A1956500010002';
for(const id of [stageGuid,bayGuid]) assert(!objects.some(o=>o.guid===BigInt('0x'+id)));
assert.equal(objects[282].guid,0x94CA66DBFD180000n);
assert.equal(prop(objects[282],'Do\\Action[0]\\Door Guid').v,bitsGuid('19260D5CED9A4800'));
assert.equal(prop(objects[282],'Do\\Action[1]\\Delay').v,bitsFloat(4));
for(const i of [261,290,282,365]) {
 assert.equal(strVal(prop(objects[i],'Trigger Object\\Type')),'SPATIAL');
 assert.equal(strVal(prop(objects[i],'Spatial Trigger\\Activation Triggers')),'PLAYER');
 assert.equal(strVal(prop(objects[i],'Trigger Object\\Behavior')),'ONCE');
}
const marker=clone(objects[276]);
marker.guid=BigInt('0x'+markerGuid);
set(marker,'Base\\Name','VR TOPHAT checkpoint');
set(marker,'Base\\Position',[-6335,1820,-11835].map(bitsFloat).join(''));
set(marker,'Base\\Rotation',[0,Math.atan2(-6516.6035+6335,-11805.462+11835),0].map(bitsFloat).join(''));
set(marker,'Base\\ZoneInfo',bitsNum(19));

// CheckPointMgr runs the entire restore once, before rendering, then
// deletes the trigger. Keep all 17 CP2 actions in order, including the
// original zone initialization, native player variable, doors, music,
// objective and encounter setup. Only the displayed title is different.
const restore=clone(cp2);
restore.guid=BigInt('0x'+restoreGuid);
set(restore,'Base\\Name','VR Checkpoint 3');
set(restore,'Do\\Action[13]\\Title Name','BLACK2-05_CP3');
const count=target=>parseInt(prop(target,'Trigger Object\\NumIfActions').v,2);
function append(target,source,index) {
 const k=count(target);
 addAction(target,objects[source],index,k);
 return k;
}
function address(target,index,key,id) {
 set(target,'Do\\Action['+index+']\\'+key,bitsGuid(id.toString(16)));
}
function consume(target,i) {
 address(target,append(target,277,1),'Object Guid',objects[i].guid);
}
// The first build worked after walking through the bay but a cold menu
// load failed even with the very same files. Give the engine time to
// render CP2 and the bay in separate updates, under its usual startup fade.
// A delay in the respawn trigger itself would be lost when it is deleted.
const bay=clone(objects[276]);
bay.guid=BigInt('0x'+bayGuid);
set(bay,'Base\\Name','VR Hangar B approach');
set(bay,'Base\\Position',[-11850,1810,-9350].map(bitsFloat).join(''));
set(bay,'Base\\Rotation',[0,Math.PI/2,0].map(bitsFloat).join(''));
set(bay,'Base\\ZoneInfo',bitsNum(9));

// Start with the game's SIMPLE one-shot fade script. Keep action 0 (black)
// and action 1 (delay). Reuse its reveal after both zone-aware moves.
const stage=clone(objects[29]);
stage.guid=BigInt('0x'+stageGuid);
assert.equal(strVal(prop(stage,'Trigger Object\\Type')),'SIMPLE');
assert.equal(strVal(prop(stage,'Trigger Object\\Reset Style')),'DESTROY');
assert.equal(count(stage),3);
stage.props=stage.props.filter(p=>p.name!=='Trigger Object\\AIfType[2]'&&!p.name.startsWith('Do\\Action[2]\\'));
set(stage,'Trigger Object\\NumIfActions',bitsNum(2));
set(stage,'Base\\Name','VR Hangar B entry');
set(stage,'Base\\ZoneInfo',bitsNum(10));
set(stage,'Base\\Position',prop(cp2,'Base\\Position').v);
set(stage,'Trigger Object\\Start Active','0');
set(stage,'Do\\Action[1]\\Delay',bitsFloat(.75));

// Open the actual portal first. Retire the original startup fade and
// approach volumes on CP3 only. Backtracking cannot dispatch them twice.
append(restore,282,0);
for(const i of [14,29,261,290,282,365]) consume(restore,i);
append(restore,29,0);
address(restore,append(restore,277,0),'Object Guid',stage.guid);

address(stage,append(stage,277,12),'Marker',bay.guid);
append(stage,29,1);
set(stage,'Do\\Action[3]\\Delay',bitsFloat(.65));
const arrival=append(stage,277,12);
address(stage,arrival,'Marker',marker.guid);
append(stage,29,2);
set(stage,'Do\\Action[5]\\FadeTime',bitsFloat(.35));
// The two moves and reveal are independent of any combat or NPC action.
// No drop, release cue, intercom, checkpoint save or synthetic light.
for(const k of [0,2,3,4,8,9,11,12]) append(stage,346,k);
consume(stage,354);
consume(stage,346);

// Run the bay's original wake and attack orders once the NPCs have ticked.
// The four-second door wait belongs to the walk in, not a completed save.
// Restore the two earlier approach volumes as well. #301 starts in HOLD,
// so wake him explicitly before his authored walk to #285.
for(const k of [2,3,4,5,6,7,8]) append(stage,282,k);
for(const k of [0,1]) append(stage,261,k);
address(stage,append(stage,277,0),'Object Guid',objects[301].guid);
append(stage,261,2);
append(stage,290,0);
append(stage,365,0);
const legacy=clone(restore);
legacy.guid=BigInt('0x'+legacyGuid);
objects[552]=restore; // retail CP3 saves
objects.push(legacy,marker,stage,bay); // old TOPHAT saves take the same path
const patched=encode(objects,names);
assert.equal(objects.length,n+4);
assert.equal(count(restore),26);
assert.equal(count(stage),29);
assert.equal(parseInt(prop(terminal,'Trigger Object\\NumIfActions').v,2),14);
// No original archive bytes are replaced. Append only two rebuilt entries
// and update the DFS table; all other offsets and bytes remain identical.
const align=(x,a=2048)=>Math.ceil(x/a)*a;
const binAt=align(data.length), dictAt=align(binAt+patched.bin.length), total=align(dictAt+patched.dictionary.length);
const result=Buffer.alloc(total);data.copy(result);patched.bin.copy(result,binAt);patched.dictionary.copy(result,dictAt);
const table=Buffer.from(dfs);
for(const [e,start,len] of [[binEntry,binAt,patched.bin.length],[dictEntry,dictAt,patched.dictionary.length]]){table.writeUInt32LE(start,e+16);table.writeUInt32LE(len,e+20);}
assert.equal(u32(table,48),data.length);table.writeUInt32LE(total,48); // one sub-file end offset
function crc(b){let c=0;for(const v of b){c^=v<<8;for(let j=0;j<8;j++)c=((c<<1)^((c&0x8000)?0x1021:0))&0xffff;}return c;}
const originalCrc=Buffer.from(dfs);originalCrc.writeUInt32LE(0,8);assert.equal(crc(originalCrc),u32(dfs,8));
table.writeUInt32LE(0,8);table.writeUInt32LE(crc(table),8);
assert(result.subarray(0,data.length).equals(data));
for(const e of entries)if(e!==binEntry&&e!==dictEntry)assert(table.subarray(e,e+24).equals(dfs.subarray(e,e+24)));
fs.mkdirSync(out,{recursive:true});fs.writeFileSync(path.join(out,'LEVEL.000'),result);fs.writeFileSync(path.join(out,'LEVEL.DFS'),table);
fs.writeFileSync(path.join(out,'manifest.json'),JSON.stringify({original:{'LEVEL.000':hash(data),'LEVEL.DFS':hash(dfs)},patched:{'LEVEL.000':hash(result),'LEVEL.DFS':hash(table)},restoreGuid,legacyGuid,markerGuid,checkpointAction:13,restoreActions:count(restore),stageGuid,bayGuid,stageActions:count(stage),arrival,originalObjects:n,patchedObjects:objects.length},null,2));
console.log('Staged CP2, bay entry and terminal arrival for Checkpoint 3 and existing TOPHAT saves.');
console.log('Patched data/DFS hashes:',hash(result),hash(table));





