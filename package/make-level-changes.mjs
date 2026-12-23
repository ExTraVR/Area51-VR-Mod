// Writes package/VR_Levels/changes.dat for the players' level patcher. Run it again after any
// cmake/patch-*.mjs level changes and is installed:
//   node package/make-level-changes.mjs "../Area 51 Game/AREA-51/LEVELS/CAMPAIGN"
//
// No game data goes in. A value that exists anywhere in the original level is written as a
// reference to the player's own file; only values the mod made up are written out, and every
// one of them is listed on screen.
//
// Format (one record a line):
//   L name  original size, SHA-256 of .000 and .DFS, then the patched SHA-256 of .000 and .DFS
//   D name             a property name added to the end of the level's dictionary
//   K first count      original objects kept as they are
//   O type guid count  an object built from the property lines that follow:
//     R object first count   properties copied from an original object
//     V name object prop     one property's value under another name (dictionary index)
//     = name type value      a value of the mod's own: hex, or one bit for type 3, or "-" (empty)
//   E                  end of the level
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import assert from 'node:assert/strict';
import {fileURLToPath} from 'node:url';

const live=process.argv[2]; assert(live,'usage: node make-level-changes.mjs <installed CAMPAIGN folder>');
const here=path.dirname(fileURLToPath(import.meta.url)), build=path.join(here,'..','build');
const levels={ASCEND1:'rollback-ascend1-original',BOARDING:'rollback-boarding-original',CAVES:'rollback-caves-original',
 EXIT:'rollback-exit-original',FLYNOBJS:'rollback-tophat-original',HOTZONE:'rollback-hotzone-original'};
const hash=b=>crypto.createHash('sha256').update(b).digest('hex');
const width=t=>({1:32,2:32,3:1,5:96,6:96,7:32,8:192,9:64,10:32})[t];

function decode(dir){
 const dfs=fs.readFileSync(path.join(dir,'LEVEL.DFS')), data=fs.readFileSync(path.join(dir,'LEVEL.000'));
 const u32=(b,p)=>b.readUInt32LE(p), idx=u32(dfs,36), strings=u32(dfs,44);
 const str=p=>dfs.toString('ascii',p,dfs.indexOf(0,p));
 const entry=ext=>{for(let i=0;i<u32(dfs,20);i++){const e=idx+24*i;if(str(strings+u32(dfs,e+12))===ext)return data.subarray(u32(dfs,e+16),u32(dfs,e+16)+u32(dfs,e+20));}assert.fail(ext);};
 const bin=entry('.BIN_LEVEL'), names=entry('.LEV_DICT').toString('ascii').split('\0'); assert.equal(names.pop(),'');
 const n=u32(bin,6), np=u32(bin,10), pBase=18+16*n, bitBase=pBase+4*np; let at=0;
 const bit=()=>{const r=(bin[bitBase+(at>>3)]>>(7-(at&7)))&1;at++;return r;};
 const read=w=>{let s='';for(let i=0;i<w;i++)s+=bit();return s;};
 const readString=()=>{const len=parseInt(read(8),2),b=Buffer.alloc(len);let o=0;while(o<len*8){const w=Math.min(len*8-o,8-at%8),v=parseInt(read(w),2);for(let j=0;j<w;j++,o++)b[o>>3]|=((v>>j)&1)<<(o&7);}return b;};
 const hex=s=>s.length===1?s:s.match(/.{8}/g).map(x=>parseInt(x,2).toString(16).padStart(2,'0')).join('');
 const objects=[];
 for(let i=0;i<n;i++){const p=18+16*i,props=[];for(let j=0;j<bin.readUInt16LE(p+2);j++){const q=pBase+4*(u32(bin,p+4)+j),t=bin.readUInt16LE(q),w=width(t);props.push({name:bin.readUInt16LE(q+2),t,v:w?hex(read(w)):readString().toString('hex')||'-'});}
  objects.push({type:bin.readUInt16LE(p),guid:bin.readBigUInt64LE(p+8).toString(16).padStart(16,'0'),props});}
 return {names,objects,size:data.length,data:hash(data),dfs:hash(dfs)};
}

const lines=[];
for(const [name,folder] of Object.entries(levels)){
 const a=decode(path.join(build,folder)), b=decode(path.join(live,name));
 assert.notEqual(a.data,b.data,`${name} is not patched in the installed game`);
 lines.push(['L',name,a.size,a.data,a.dfs,b.data,b.dfs].join(' '));
 assert.deepEqual(b.names.slice(0,a.names.length),a.names);
 for(const d of b.names.slice(a.names.length)) lines.push('D '+d);
 const at=new Map(a.objects.map((o,i)=>[o.guid,i])), values=new Map();
 a.objects.forEach((o,i)=>o.props.forEach((p,j)=>{const k=p.t+':'+p.v;if(!values.has(k))values.set(k,[i,j]);}));
 const same=(p,i,j)=>{const q=a.objects[i]?.props[j];return !!q&&q.t===p.t&&q.v===p.v;};
 let keep=null, own=[];
 const flush=()=>{if(keep)lines.push(`K ${keep[0]} ${keep[1]}`);keep=null;};
 for(const o of b.objects){
  const i=at.get(o.guid), was=a.objects[i];
  if(was&&was.type===o.type&&was.props.length===o.props.length&&o.props.every((p,j)=>p.name===was.props[j].name&&same(p,i,j))){
   if(keep&&keep[0]+keep[1]===i)keep[1]++;else{flush();keep=[i,1];}
   continue;
  }
  flush(); lines.push(`O ${o.type} ${o.guid} ${o.props.length}`);
  let run=null, last=[i??-1,-1];
  const endRun=()=>{if(run)lines.push(`R ${run.join(' ')}`);run=null;};
  for(const p of o.props){
   const next=[last[0],last[1]+1];
   if(same(p,...next)&&a.objects[next[0]].props[next[1]].name===p.name){if(run)run[2]++;else run=[...next,1];last=next;continue;}
   endRun();
   const ref=same(p,...next)?next:values.get(p.t+':'+p.v);
   if(ref){lines.push(`V ${p.name} ${ref.join(' ')}`);last=ref;}
   else{lines.push(`= ${p.name} ${p.t} ${p.v}`);own.push(`${b.names[p.name].split('\\').pop()}=${width(p.t)?'0x'+p.v:JSON.stringify(Buffer.from(p.v==='-'?'':p.v,'hex').toString('ascii').replace(/\0$/,''))}`);}
  }
  endRun();
 }
 flush(); lines.push('E');
 console.log(`${name}: ${b.names.length-a.names.length} new names, ${own.length} values of our own: ${own.join(', ')}`);
}
const out=path.join(here,'VR_Levels','changes.dat');
fs.writeFileSync(out,lines.join('\n')+'\n');
console.log(`${out}: ${lines.length} lines, ${fs.statSync(out).size} bytes`);
