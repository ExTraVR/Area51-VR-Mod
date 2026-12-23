// Read only the installed campaign and the six original archives kept by the
// level patchers. Produce numeric fixtures for the x86 scanner tests and an
// item-by-item comparison. The actual activation, LOS and award stay in A51.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const game='../Area 51 Game/AREA-51';
const root=game+'/LEVELS/CAMPAIGN';
function index(base) {
    const d=fs.readFileSync(base+'.DFS'), u=i=>d.readUInt32LE(i);
    assert.equal(u(24),1);
    const name=i=>{
        const start=u(44)+u(i);
        return d.toString('ascii',start,d.indexOf(0,start));
    };
    const entries=new Map();
    for(let i=0;i<u(20);++i) {
        const p=u(36)+24*i;
        entries.set((name(p)+name(p+4)+name(p+12)).toUpperCase(),[u(p+16),u(p+20)]);
    }
    return (key,limit=Infinity)=>{
        const entry=entries.get(key.toUpperCase());
        assert(entry,base+' missing '+key);
        const [off,size]=entry, data=Buffer.alloc(Math.min(limit,size));
        const fd=fs.openSync(base+'.000','r');
        try { assert.equal(fs.readSync(fd,data,0,data.length,off),data.length); }
        finally { fs.closeSync(fd); }
        return data;
    };
}

// Use the same level decoder as the checkpoint tests. Cross-check the type,
// slot and GUID independently in the retail 16-byte object records.
function level(dir) {
    const load=index(dir+'/LEVEL');
    const data=load('LEVEL_DATA.BIN_LEVEL'), dict=load('LEVEL_DATA.LEV_DICT').toString('ascii').split('\0');
    const out='build/scan-level-decoded.txt';
    execFileSync(process.execPath,['cmake/decode-level.mjs',dir,out]);
    const records=fs.readFileSync(out,'utf8').split(/(?=^@\d+ )/m);
    assert.equal(records.length,data.readUInt32LE(6));
    const all=new Map(), lore=[];
    for (const [i,record] of records.entries()) {
        const p=18+16*i, type=dict[data.readUInt16LE(p)];
        const id=data.readBigUInt64LE(p+8).toString(16).toUpperCase().padStart(16,'0');
        assert(record.startsWith('@'+i+' '+id+'\n'));
        all.set(id,{type,record});
        if (type!=='Lore Object') continue;
        const props={};
        for(const line of record.trimEnd().split('\n').slice(1)) {
            const k=line.indexOf('='), v=line.slice(k+1);
            props[line.slice(2,k)]=v.startsWith('"')?JSON.parse(v):v;
        }
        lore.push({id,props});
    }
    return {all,lore,records,load};
}

// x_math_m4_inline.hpp::SetRotation, LoreObject.cpp::GetLocalBBox.
// The visual FX uses the rotated world AABB, not a constant size or a HUD icon.
function bounds(props,resource) {
    const file=props['RenderInst\\File'];
    let box=props['LoreObject\\Size'].split(',').map(Number);
    if(file) {
        const geom=resource(file,52);
        assert.equal(geom.toString('ascii',0,4),'IneV');
        box=[20,24,28,36,40,44].map(i=>geom.readFloatLE(i));
    }
    const rot=props['Base\\Rotation'].split(',').map(Number);
    const [sx,sy,sz]=rot.map(Math.sin), [cx,cy,cz]=rot.map(Math.cos);
    const axes=[[cy*cz+sy*sx*sz,cx*sz,cy*sx*sz-sy*cz],
                [sy*sx*cz-sz*cy,cx*cz,sy*sz+sx*cz*cy],[cx*sy,-sx,cx*cy]];
    const pos=props['Base\\Position'].split(',').map(Number);
    const centre=pos.map((v,j)=>axes.reduce((sum,a,k)=>sum+a[j]*(box[k]+box[k+3])/2,v));
    const size=pos.map((_,j)=>axes.reduce((sum,a,k)=>sum+Math.abs(a[j])*(box[k+3]-box[k]),0));
    assert(size.every(v=>v>0 && v<5000) && centre.every(Number.isFinite));
    return {centre,size,file};
}

const preload=index(game+'/PRELOAD');
const maps=[...preload('ENG_DISKMAPS.TXT').toString('ascii').matchAll(/^(\d+),\s*"campaign\\(\w+)"\s*,\s*"([^"]+)"/gmi)];
assert.equal(maps.length,19);
const vaults=[...preload('LORELIST.TXT').toString('ascii').matchAll(/^(\d+)\s*,\s*(\d+)\s*,\s*\d+\s*,\s*"[^"]+"\s*,\s*"([^"]+)"/gm)];
assert.equal(vaults.length,95);
assert.equal(preload('SCANNER_BOX.FXO',4).toString('ascii'),'FX02');
const originals={ASCEND1:'ascend1',BOARDING:'boarding',CAVES:'caves',EXIT:'exit',HOTZONE:'hotzone',FLYNOBJS:'tophat'};
const fixtures=[], rows=[];
let compared=0, dormant=0, spatial=0, awards=0, actions=0;
const zero='0000000000000000';
for(const [,mapId,folder,title] of maps) {
    const map=folder.toUpperCase(), dir=root+'/'+map;
    const {load,all,lore,records}=level(dir);
    assert(!load('LEVEL_DATA.TMPL_DCT').toString('ascii').split('\0').includes('Lore Object'));
    const tweaks=load('TWEAK_GENERAL.TXT').toString('ascii');
    assert.match(tweaks,/"Lore_Min_Detect_Distance"\s+"500"/i);
    assert.match(tweaks,/"Lore_Min_Detect_Angle"\s+"15"/i);
    if(originals[map]) {
        const old='build/rollback-'+originals[map]+'-original';
        if(fs.existsSync(old+'/LEVEL.DFS')) {
            const before=level(old);
            assert.deepEqual(lore,before.lore,map+' changed lore properties');
            compared+=lore.length;
        }
    }
    const vault=vaults.filter(v=>v[2]===mapId);
    assert.equal(vault.length,5);
    if(map==='UNDRGRND') {
        assert.equal(lore.length,0);
        assert(vault.every(v=>['outro','loredefault'].includes(v[3])));
        continue;
    }
    const resource=index(dir+'/RESOURCE');
    const slot=o=>Number(o.props['LoreObject\\LoreID']);
    lore.sort((a,b)=>slot(a)-slot(b));
    assert.deepEqual(lore.map(slot),map==='ILLUMIN'?[0,1,2,3,4,1002]:[0,1,2,3,4],map);
    for(const o of lore) {
        const {id,props:p}=o, n=slot(o), active=p['LoreObject\\Active']==='1';
        assert.equal(p['Base\\Collision\\Collision On'],'1');
        assert.equal(p['Base\\Collision\\Block Player LOS'],'1');
        assert(Number(p['LoreObject\\ViewDist'])>0);
        if(!active) {
            const found=records.some(r=>r.includes(id) && r.split('\n').some(line=>{
                if(!line.endsWith('\\Object Guid='+id)) return false;
                return r.includes(line.split('\\Object Guid=')[0]+'\\Operation="Activate"');
            }));
            assert(found,map+' missing activation for '+id);
            ++dormant;
        }
        const zone=p['LoreObject\\SpatialGuid'], action=p['LoreObject\\TriggerGuid'];
        if(zone!==zero) {
            assert.equal(all.get(zone)?.type,'TriggerEx');
            assert(all.get(zone).record.includes('Trigger Object\\Type="SPATIAL"'));
            ++spatial;
        }
        if(action!==zero) {assert(all.has(action)); ++actions;}
        if(n<1000) ++awards;
        const {centre,size,file}=bounds(p,resource);
        const original=Math.max(25,Math.min(500,size[1]));
        const fitted=n<1000?Math.min(original,Math.max(6,size[1]+2)):original;
        fixtures.push([map,n,...centre,...size,original,fitted].join(' '));
        rows.push([map,title,n,n<1000?vault[n][1]:'Non-collectible',id,file||'Authored volume',
                   active?'Active':'Script activation',zone===zero?'':zone,action===zero?'':action,
                   ...[...size,original,fitted].map(x=>x.toFixed(2))]);
    }
}
assert.equal(fixtures.length,91);
assert.equal(awards,90);
assert.equal(dormant,5);
assert.equal(spatial,2);
fs.writeFileSync('build/scan-targets.txt',fixtures.join('\n')+'\n');
const headers=['Map','Mission','Slot','Vault entry','Object GUID','Model or volume','Initial state','Standing trigger','On acquire',
               'Width cm','Height cm','Depth cm','Retail box height cm','VR box height cm'];
fs.writeFileSync('build/scan-targets.csv',[headers,...rows].map(r=>r.map(x=>'"'+String(x).replaceAll('"','""')+'"').join(',')).join('\r\n')+'\r\n');
console.log('PASS: 19 maps, 90 collectible slots, 1 non-lore target. Deep Underground has five placeholders and no placed or template lore.');
console.log('PASS: '+dormant+' scripted activations, '+spatial+' standing triggers, '+actions+' acquisition links. '+compared+' targets compared with saved original levels.');
