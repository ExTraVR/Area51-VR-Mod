// Run from the mod root with node tests/check-boarding.mjs [level directory].
import fs from 'node:fs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
function decode(dir,label){
    const file='build/boarding-'+label+'-check.txt';
    execFileSync(process.execPath,['cmake/decode-level.mjs',dir,file]);
    return fs.readFileSync(file,'utf8').trimEnd().split(/(?=^@\d+ )/m).map(s=>{
        const [header,...lines]=s.split('\n'), o={guid:header.split(' ')[1]};
        for(const l of lines){
            if(!l.trim())continue;
            const at=l.indexOf('='), v=l.slice(at+1);
            o[l.slice(2,at)]=v.startsWith('"')?JSON.parse(v):v;
        }
        return o;
    });
}
const before=decode('build/rollback-boarding-scientist-v0981b','before');
const after=decode(process.argv[2]||'build/v0981d-boarding-level','after');
const restore=after.find(o=>o.guid==='F2A1957400020004');
function actions(o){
    return Array.from({length:Number(o['Trigger Object\\NumIfActions'])},(_,i)=>{
        const a={type:o['Trigger Object\\AIfType['+i+']']};
        const prefix='Do\\Action['+i+']\\';
        for(const k in o) if(k.startsWith(prefix))a[k.slice(prefix.length)]=o[k];
        return a;
    });
}
assert.equal(after.length,before.length);
for(let i=0;i<before.length;i++){
    if(before[i].guid!==restore.guid)assert.deepEqual(after[i],before[i]);
}
const oldActions=actions(before.find(o=>o.guid===restore.guid));
const restored=actions(restore);
assert.deepEqual(restored.slice(0,oldActions.length),oldActions);
assert.equal(restored.length,oldActions.length+8);
const extra=restored.slice(oldActions.length);
assert.equal(extra[0].Variable,'Globals\\ScientistTree');
assert.equal(extra[0]['Int Op'],'1');
assert.deepEqual(extra.slice(1,5).map(a=>a['Object Guid']),[347,349,348,350].map(i=>after[i].guid));
assert(extra.slice(1,5).every(a=>a.type==='1'));
assert.deepEqual(extra[5],{...actions(after[463])[0],Marker:after[351].guid});
assert.equal(extra[5].Marker,actions(after[350])[14]['Destination Guid']);
assert.deepEqual(extra[6],actions(after[298])[0]);
assert.deepEqual(extra[7],actions(after[400])[1]);
assert.equal(extra[7]['Object Guid'],after[332].guid);
// State 1 enables the follow-up request without replaying the introduction.
assert.equal(actions(after[348])[1]['Object Guid'],after[350].guid);
assert.equal(actions(after[350])[13]['Object Guid'],after[298].guid);
assert.equal(actions(after[298])[2]['Int Op'],'1');
assert.equal(after[1007]['If\\Condition[0]\\Check Int'],'1');
assert.equal(actions(after[1007])[0]['Object Guid'],after[301].guid);
assert.equal(after[332]['If\\Condition[0]\\Object Guid'],after[300].guid);
assert.equal(after[332]['If\\Condition[0]\\Check Bool'],'0');
assert.equal(actions(after[301])[4].SoundName,'SCIENTIST1_EXC_07B');
assert(!extra.some(a=>[348,350].some(i=>a['Object Guid']===after[i].guid)&&a.Operation==='Activate'));
console.log('PASS: scientist resumes after the first conversation, at its final marker, with original follow-up dialogue and escort.');
console.log('PASS: prior restore, bridge, enemies, scientist dialogue, normal checkpoints and every other object preserved.');
