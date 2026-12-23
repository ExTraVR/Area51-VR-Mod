// Inspect the installed UK/US PC audio archives without extracting any sound.
// Input is the list of package and descriptor names from the level decoder.
const fs=require('node:fs'),assert=require('node:assert/strict');
const audio='../Area 51 Game/AREA-51/AUDIO/';
const u=(b,i)=>b.readUInt32LE(i), h=(b,i)=>b.readUInt16LE(i);
function s(b,i) {
    const end=b.indexOf(0,i);
    assert(i>=0 && end>=i && end-i<256,'Unterminated audio name');
    return b.toString('ascii',i,end).toUpperCase();
}
const packages=new Map();
for(const bank of ['HOT','AMBIENT','VOICE']) {
    const d=fs.readFileSync(audio+bank+'.DFS');
    for(let i=0;i<u(d,20);++i) {
        const p=u(d,36)+i*24;
        const name=[0,4,12].map(k=>s(d,u(d,44)+u(d,p+k))).join('');
        packages.set(name,{bank,start:u(d,p+16),size:u(d,p+20)});
    }
}
function load(name) {
    const {bank,start,size}=packages.get(name);
    const f=fs.openSync(audio+bank+'.000','r'), p=Buffer.alloc(size);
    try { assert.equal(fs.readSync(f,p,0,size,start),size); } finally { fs.closeSync(f); }
    assert.equal(s(p,0),'V1.8');
    assert.equal(s(p,16),'WINDOWS');
    return p;
}

function metadata(p) {
 const nd=u(p,192),ni=u(p,196),offset=272+u(p,204)+u(p,208)+u(p,212)+u(p,216);
 const table=offset+ni*8,desc=table+4*nd;
 let end=desc+u(p,200), rows=[];
 for(let t=0;t<3;t++){let n=u(p,232+t*4);rows.push({indices:end,n,count:u(p,220+t*4),size:u(p,256+t*4)});if(n)end+=2*(n+1)}
 for(let r of rows){r.first=end;end+=r.size*r.count}
 let ids={};
 for(let i=0;i<ni;++i){let q=offset+8*i, name=s(p,272+h(p,q)),id=h(p,q+2);ids[name]=desc+u(p,table+id*4);}
 return {rows,ids};
}

const cues=new Map();
for(const line of fs.readFileSync(0,'utf8').trim().split(/\r?\n/)) {
    const [bank,label]=line.toUpperCase().split('|');
    assert(bank && label);
    if(!cues.has(bank)) cues.set(bank,new Set());
    cues.get(bank).add(label);
}
let total=0;
for (const [bank,labels] of cues) {
    const p=load(bank), {rows,ids}=metadata(p);
    let samples=0;
    for(const row of rows) {
        for(let i=0;i<row.n;i++)
            assert(h(p,row.indices+2*i)<row.count,'Bad sample index');
        for(let i=0;i<row.count;i++) {
            const a=row.first+i*row.size, off=u(p,a+4), len=u(p,a+8), codec=u(p,a+20);
            const frames=u(p,a+24), rate=u(p,a+28);
            assert(len>64 && off+len<=p.length && frames>0 && rate>=4000 && rate<=96000,bank+' header '+i);
            assert(codec===1 || codec===2);
            // The original HOT.000 has a silent 111-frame entry among
            // the console beep variants. Only accept that exact sample.
            const pause=bank==='SFX_CONSOLES.AUDIOPKG' && i===7 && len===222 &&
                frames===111 && rate===11025 && codec===1;
            assert(p.subarray(off,off+len).some(x=>x!==0) || pause,bank+' empty audio '+i);
            samples++;
        }
    }
    for(const label of labels) {
        const d=ids[label];
        assert(Number.isInteger(d) && d+4<p.length,bank+' missing '+label);
        if(!label.startsWith('LAZAARSHIP_')) continue;
        const header=h(p,d);
        assert.equal(header>>14,0);
        const element=h(p,d+4+((header&8192)?h(p,d+4):0));
        const row=rows[element>>14], sample=element&8191;
        assert(sample<row.n);
        const a=row.first+row.size*h(p,row.indices+2*sample);
        const off=u(p,a+4),bytes=u(p,a+8),frames=u(p,a+24),rate=u(p,a+28);
        const start=u(p,a+32),end=u(p,a+36);
        assert.equal(u(p,a+20),1);
        assert.equal(frames*2,bytes);
        if(label.endsWith('_LOOP')) assert(start<end && end<=frames && end-start>rate);
        else assert(start===0xffffffff && end===0xffffffff);
        let peak=0,energy=0;
        for(let j=0;j<frames;++j){
            const v=p.readInt16LE(off+2*j);
            energy+=v*v;
            peak=Math.max(peak,Math.abs(v));
        }
        const rms=Math.sqrt(energy/frames);
        assert(peak>100 && rms>20);
        console.log(label,rate+' Hz, '+(frames/rate).toFixed(2)+' s, '+(start<end?'loop '+start+'..'+end:'one shot')+', RMS '+rms.toFixed(0));
    }
    total+=labels.size;
    console.log('PASS: '+bank+' / '+samples+' sample headers and payloads / '+[...labels].join(', '));
}
assert.equal(total,13);

