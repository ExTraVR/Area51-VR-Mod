// Read-only decoder for a retail campaign LEVEL (same format as patch-tophat.mjs).
// usage: node decode-level.mjs <level dir> <out.txt>
import fs from 'node:fs';
import path from 'node:path';
const [dir,outFile]=process.argv.slice(2);
const dfs=fs.readFileSync(path.join(dir,'LEVEL.DFS')), data=fs.readFileSync(path.join(dir,'LEVEL.000'));
const u32=(b,p)=>b.readUInt32LE(p), u16=(b,p)=>b.readUInt16LE(p);
const idx=u32(dfs,36), strings=u32(dfs,44);
const entries=Array.from({length:u32(dfs,20)},(_,i)=>idx+24*i);
const str=(b,p)=>b.toString('ascii',p,b.indexOf(0,p));
const find=ext=>entries.find(e=>str(dfs,strings+u32(dfs,e+12))===ext);
const readEntry=e=>data.subarray(u32(dfs,e+16),u32(dfs,e+16)+u32(dfs,e+20));
const orig=readEntry(find('.BIN_LEVEL')), dict=readEntry(find('.LEV_DICT'));
const names=dict.toString('ascii').split('\0');
const n=u32(orig,6), np=u32(orig,10), pBase=18+16*n, bitBase=pBase+np*4;
const bits=Array.from(orig.subarray(bitBase),x=>x.toString(2).padStart(8,'0')).join(''); let at=0;
const read=w=>{const r=bits.slice(at,at+w);at+=w;return r;};
const width=t=>({1:32,2:32,3:1,5:96,6:96,7:32,8:192,9:64,10:32})[t];
function readString(){const len=parseInt(read(8),2), bytes=Buffer.alloc(len);let b=0,nb=0,k=0;while(k<len){const w=Math.min(len*8-k*8-nb,8-at%8);b|=parseInt(read(w),2)<<nb;nb+=w;if(nb>=8){bytes[k++]=b&255;b>>=8;nb-=8;}}return bytes;}
const f=s=>{const b=Buffer.alloc(4);b.writeUInt32LE(parseInt(s,2)>>>0);return +b.readFloatLE().toFixed(3);};
const i32=s=>parseInt(s,2)|0;
function fmt(t,v){
  if(Buffer.isBuffer(v)) return JSON.stringify(v.toString('ascii').replace(/\0.*$/s,''));
  if(t===2) return String(i32(v));
  if(t===1) return String(f(v));
  if(t===3) return v;
  if(t===5||t===6) return [0,32,64].map(o=>f(v.slice(o,o+32))).join(',');
  if(t===8) return [0,32,64,96,128,160].map(o=>f(v.slice(o,o+32))).join(',');
  if(t===9){const lo=BigInt('0b'+v.slice(0,32)), hi=BigInt('0b'+v.slice(32));return ((hi<<32n)|lo).toString(16).toUpperCase().padStart(16,'0');}
  return '0x'+(parseInt(v,2)>>>0).toString(16);
}
const out=[];
for(let i=0;i<n;i++){
  const p=18+16*i, count=u16(orig,p+2), first=u32(orig,p+4), guid=orig.readBigUInt64LE(p+8);
  out.push(`@${i} ${guid.toString(16).toUpperCase().padStart(16,'0')}`);
  for(let j=0;j<count;j++){
    const q=pBase+4*(first+j), t=u16(orig,q), name=names[u16(orig,q+2)];
    const v=width(t)?read(width(t)):readString();
    out.push(`  ${name}=${fmt(t,v)}`);
  }
}
fs.writeFileSync(outFile,out.join('\n'));
console.log(`${n} objects, ${np} properties decoded to ${outFile}`);

