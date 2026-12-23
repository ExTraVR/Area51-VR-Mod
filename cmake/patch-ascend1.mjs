// Gray shield end sequence using native actions.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import assert from 'node:assert/strict';
const [dir,out]=process.argv.slice(2);
assert(dir && out,'usage: node patch-ascend1.mjs <retail ASCEND1> <staging dir>');
const hash=b=>crypto.createHash('sha256').update(b).digest('hex').toUpperCase();
const dfs=fs.readFileSync(path.join(dir,'LEVEL.DFS')), data=fs.readFileSync(path.join(dir,'LEVEL.000'));
assert.equal(hash(dfs),'4EE515F75F9DFB8AC38ECEA130BE2E6D1183540E685C93BDD337CC7C3044E9B3');
assert.equal(hash(data),'9AC627AF89E20D573A8C3EC4F59AB41812001DB891AE01238D3D719AEA32E34A');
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
assert.equal(n,1139); assert.equal(u32(orig,2),dictOrig.length);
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


const end=objects[611], setup=objects[550], recall=objects[704];
assert.equal(end.guid,0x4158949DBC1D6C00n);
assert.equal(setup.guid,0xA91CAF1A9618A400n);
assert.equal(prop(end,'Do\\Action[1]\\Cinema GUID').v,bitsGuid('415898DDBBED9400'));
assert.equal(prop(objects[619],'Cinema\\Marker[0]\\Marker Guid').v,bitsGuid(end.guid.toString(16)));
assert.equal(prop(setup,'Do\\Action[7]\\Object Guid').v,bitsGuid('A91CAF1A96241C01'));
assert.equal(prop(objects[619],'Cinema\\Character[1]\\End Marker Guid').v,bitsGuid(objects[615].guid.toString(16)));
const original={...end,props:end.props.map(p=>({...p}))};
end.props=end.props.filter(p=>!p.name.startsWith('Trigger Object\\AIfType[')&&!p.name.startsWith('Do\\Action['));
set(end,'Trigger Object\\NumIfActions',bitsNum(0));
const append=(source,index)=>{
 const k=parseInt(prop(end,'Trigger Object\\NumIfActions').v,2);
 addAction(end,source,index,k);return 'Do\\Action['+k+']\\';
};
// The end marker runs for both skips and full playback. Wait for the
// cinema to release its actors before placing and activating the Gray.
append(original,0);append(original,1);
// Let the native entrance initialize the actor before repairing its
// combat placement. A skip at 3 s precedes its 4.4 s activation.
// Remove only the trailing pauses, preserving its entrance timing.
for(const [index,seconds] of [[10,1],[12,1.5],[13,6]]){
 assert.equal(prop(setup,'Do\\Action['+index+']\\Delay').v,bitsFloat(seconds));
 set(setup,'Do\\Action['+index+']\\Delay',bitsFloat(.01));
}
const waitTemplate=objects[202];
assert.equal(prop(waitTemplate,'Trigger Object\\AIfType[8]').v,bitsNum(102));
assert.equal(strVal(prop(waitTemplate,'Do\\Action[8]\\Conditional[0]\\Operation')),'Does NOT exist');
assert.equal(strVal(prop(setup,'Trigger Object\\Reset Style')),'DESTROY');
const ready=append(waitTemplate,8);
set(end,ready+'Conditional[0]\\Object Guid',bitsGuid(setup.guid.toString(16)));
const moved=append(setup,7);
set(end,moved+'Marker',bitsGuid(objects[615].guid.toString(16)));
append(setup,8);append(setup,9);
for(const i of [15,16,17,14])append(setup,i);
for(let i=2;i<18;i++)append(original,i);
assert.equal(parseInt(prop(end,'Trigger Object\\NumIfActions').v,2),26);

// Meson room. The weapon terminal (#674) opens the central tank (#676) and
// the two far tanks (#688/#685). Each containment lock (#660/#661) opens
// one side tank (#679/#682). Three waves remain: the central tank on the
// weapon terminal and one wave per containment lock. All of them use the
// smallest splitting-free stage (Scatter only splits Stage > 1). The far
// tanks the weapon terminal also opens are emptied.
const weaponUnlock=objects[674];
assert.equal(weaponUnlock.guid,0xA91CA75B24BEDC00n);
assert.equal(prop(weaponUnlock,'Do\\Action[9]\\Object Guid').v,bitsGuid(objects[676].guid.toString(16)));
const central=[711,712,713];
const sideWaves=[[679,680,[718,719,720,721,722]],[682,683,[714,715,716,717]]];
const extra=[705,706,707,708,709,710];
const waves=[[676,677,central],...sideWaves];
for(const [trigger,group,members] of waves){
 // Each release trigger sets IsIdle/IsInvulnerable on exactly this group.
 for(const a of [1,2])assert.equal(prop(objects[trigger],'Do\\Action['+a+']\\Object Guid').v,bitsGuid(objects[group].guid.toString(16)));
 const children=objects[group].props.filter(p=>/^Group\\Child \[\d+\].*\\Object Guid$/.test(p.name)).map(p=>p.v).sort();
 assert.deepEqual(children,members.map(i=>bitsGuid(objects[i].guid.toString(16))).sort());
}
for(const i of [...waves.flatMap(w=>w[2]),...extra]){
 assert.equal(prop(objects[i],'Glob\\IsInvulnerable').v,'1');
 assert.equal(prop(objects[i],'Glob\\IsIdle').v,'1');
}
for(const i of waves.flatMap(w=>w[2]))set(objects[i],'Glob\\Stage',bitsNum(1));
// Remove the far tanks' inhabitants when unlocking the cannon, before the
// release scripts run. Preserve the tank groups and original lock logic.
const oldUnlock={...weaponUnlock,props:weaponUnlock.props.map(p=>({...p}))};
weaponUnlock.props=weaponUnlock.props.filter(p=>!p.name.startsWith('Trigger Object\\AIfType[')&&!p.name.startsWith('Do\\Action['));
set(weaponUnlock,'Trigger Object\\NumIfActions',bitsNum(0));
for(const [k,i] of extra.entries()){
 addAction(weaponUnlock,recall,18,k);
 set(weaponUnlock,'Do\\Action['+k+']\\Object Guid',bitsGuid(objects[i].guid.toString(16)));
}
for(let i=0;i<14;i++)addAction(weaponUnlock,oldUnlock,i,extra.length+i);
// Each release keeps its glass break (action 0), then wakes, unlocks and
// activates every member directly, so the wave starts even after a
// checkpoint restore skipped the room's activation cube (#690).
for(const [index,,members] of waves){
 const release=objects[index];
 const oldRelease={...release,props:release.props.map(p=>({...p}))};
 release.props=release.props.filter(p=>!/^Trigger Object\\AIfType\[[12]\]$/.test(p.name)&&!/^Do\\Action\[[12]\]\\/.test(p.name));
 set(release,'Trigger Object\\NumIfActions',bitsNum(1));
 for(const [k,i] of members.entries()){
  const guid=bitsGuid(objects[i].guid.toString(16));
  for(const [j,source,action] of [[0,oldRelease,1],[1,oldRelease,2],[2,objects[690],1]]){
   const at=1+3*k+j;
   addAction(release,source,action,at);
   set(release,'Do\\Action['+at+']\\Object Guid',guid);
  }
 }
}
// v0.9.87, user: the light left at the Meson case should stay on. The case
// light #671 flickers (RANDOM) and "Gun Acquired" #673 destroys it and its
// halo #672 once the pickup #727 is gone. Make the light steady and point
// those two destroy actions at the case marker #700, which the weapon
// terminal (#674 retail action 1) already destroyed (destroying a missing object
// does nothing), so the light and halo stay.
const caseLight=objects[671], halo=objects[672], acquired=objects[673], caseMarker=objects[700];
assert.equal(caseLight.guid,0xA91CA41ABF1F0C00n);
assert.equal(halo.guid,0xA91CA41ABF1F0C01n);
assert.equal(acquired.guid,0xA91CA41ABF1F4800n);
assert.equal(caseMarker.guid,0xA91CAADB52EC0C00n);
assert.equal(strVal(prop(caseLight,'Light\\Type')),'RANDOM');
set(caseLight,'Light\\Type','CONSTANT');
assert.equal(prop(acquired,'Do\\Action[0]\\Object Guid').v,bitsGuid(halo.guid.toString(16)));
assert.equal(prop(acquired,'Do\\Action[1]\\Object Guid').v,bitsGuid(caseLight.guid.toString(16)));
assert.equal(prop(acquired,'Trigger Object\\AIfType[0]').v,bitsNum(1));
assert.equal(prop(acquired,'Trigger Object\\AIfType[1]').v,bitsNum(1));
assert.equal(prop(oldUnlock,'Do\\Action[1]\\Object Guid').v,bitsGuid(caseMarker.guid.toString(16)));
for(const a of [0,1])set(acquired,'Do\\Action['+a+']\\Object Guid',bitsGuid(caseMarker.guid.toString(16)));
const patched=encode(objects,names);
assert.equal(objects.length,n);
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

fs.writeFileSync(path.join(out,'manifest.json'),JSON.stringify({patched:{'LEVEL.000':hash(result),'LEVEL.DFS':hash(table)}},null,2));
console.log(hash(result),hash(table));
