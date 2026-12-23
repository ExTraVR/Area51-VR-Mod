// Run from the mod root with node tests/check-boarding.mjs [level directory].
import fs from 'node:fs';
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
function decode(dir,label){
    const file='build/ascend1-'+label+'-check.txt';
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

const before=decode('build/rollback-ascend1-original','before');
const after=decode(process.argv[2]||'build/v0987-ascend1-level','after');
function actions(o){
 return Array.from({length:Number(o['Trigger Object\\NumIfActions'])},(_,i)=>{
  const a={type:o['Trigger Object\\AIfType['+i+']']},prefix='Do\\Action['+i+']\\';
  for(const k in o)if(k.startsWith(prefix))a[k.slice(prefix.length)]=o[k];
  return a;
 });
}
assert.equal(after.length,before.length);
for(let i=0;i<before.length;i++)if(![611,550,671,673,674,676,679,682,711,712,713,714,715,716,717,718,719,720,721,722].includes(i))assert.deepEqual(after[i],before[i]);
const old=actions(before[611]), end=actions(after[611]), setup=actions(before[550]);
assert.deepEqual(end.slice(0,2),old.slice(0,2));
assert.deepEqual(end.slice(10),old.slice(2));
assert.deepEqual(end[2],{...actions(before[202])[8],'Conditional[0]\\Object Guid':before[550].guid});
assert.equal(end[2].type,'102');
assert.equal(end[2]['Conditional[0]\\Operation'],'Does NOT exist');
const accelerated=actions(after[550]);
for(let i=0;i<setup.length;i++){
 assert.deepEqual(accelerated[i],[10,12,13].includes(i)?{...setup[i],Delay:'0.01'}:setup[i]);
}
assert.deepEqual(end[3],{...setup[7],Marker:before[615].guid});
assert.deepEqual(end.slice(4,6),setup.slice(8,10));
assert.deepEqual(end.slice(6,10),[15,16,17,14].map(i=>setup[i]));
assert.equal(end[1]['Blocking Marker'],'End of cinema!');
assert.equal(end[3]['Object Guid'],before[624].guid);
assert.equal(end[4].Operation,'Activate');
assert.equal(end[5]['Set Bool'],'0');
assert.equal(end[15]['Object Guid'],before[631].guid);
assert.equal(before[619]['Cinema\\Marker[0]\\Marker Guid'],after[611].guid);
// Every reload constructs its own entrance. Include earliest accepted
// holds, the two recorded skip times, and alternate full playback.
const readyAt=accelerated.filter(a=>a.type==='101').reduce((s,a)=>s+Number(a.Delay),0);
assert(Math.abs(readyAt-4.43)<.001);
for(let attempt=0;attempt<100;attempt++)
for(const skip of [1.2,3.378,4.3,4.5,6,10.688,13,24.5,25.2]){
 let pending=skip<readyAt,visible=skip>=4.4,location=visible?'entrance':'offstage',shield=false,wait=false;
 let nativeFinished=!pending,readyTime=skip;
 for(const a of end){
  if(a.type==='102'&&a['Conditional[0]\\Object Guid']===before[550].guid){
   // The native wait must withhold the handoff until the actor is awake.
   readyTime=Math.max(skip,readyAt);
   pending=false;nativeFinished=true;visible=true;location='entrance';
  }
  if(a.Marker===before[615].guid)location='arena';
  if(a.type==='2'&&a['Object Guid']===before[624].guid)visible=true;
  if(a.type==='2'&&a['Object Guid']===before[548].guid)wait=true;
  if(a.type==='2'&&a['Object Guid']===before[631].guid){
   assert(nativeFinished&&!pending&&visible&&location==='arena'&&wait);shield=true;
  }
 }
 assert(shield&&readyTime>=readyAt);
}
console.log('PASS: 100 reload cycles, early and late skips and full playback wait for native Gray initialization before combat.');
// Far tanks (#688/#685 groups) are emptied by the weapon terminal; the
// central tank and both containment-lock tanks keep their blobs.
const extras=[705,706,707,708,709,710];
const unlock=actions(after[674]);
assert.deepEqual(unlock.slice(0,6).map(a=>a['Object Guid']),extras.map(i=>before[i].guid));
assert(unlock.slice(0,6).every(a=>a.type==='1'));
assert.deepEqual(unlock.slice(6),actions(before[674]));
const waves=[[676,[711,712,713]],[679,[718,719,720,721,722]],[682,[714,715,716,717]]];
const kept=new Set(waves.flatMap(w=>w[1]));
for(let i=705;i<=722;i++)if(!kept.has(i)&&!extras.includes(i))assert.fail('glob '+i+' unaccounted');
for(const [index,members] of waves){
 const release=actions(after[index]), old=actions(before[index]);
 assert.deepEqual(release[0],old[0]); // the tank glass still breaks
 assert.equal(release.length,1+3*members.length);
 for(const [k,i] of members.entries()){
  // Retail stage 1 never splits, lives 300 s and does not age while idle.
  assert.deepEqual(after[i],{...before[i],'Glob\\Stage':'1'});
  const trio=release.slice(1+3*k,4+3*k);
  assert(trio.every(a=>a['Object Guid']===before[i].guid));
  assert.deepEqual(trio.map(a=>a.type),['51','51','2']);
  assert.deepEqual(trio.slice(0,2).map(a=>a.Property),['Glob\\IsIdle','Glob\\IsInvulnerable']);
  assert.deepEqual(trio.slice(0,2).map(a=>a['Set Bool']),['0','0']);
  assert.equal(trio[2].Operation,'Activate');
 }
}
// Containment locks #660/#661 still run their side releases (action 4).
assert.equal(actions(after[660])[4]['Object Guid'],before[679].guid);
assert.equal(actions(after[661])[4]['Object Guid'],before[682].guid);
assert.deepEqual(after[664],before[664]); // Both containment controls unlock the exit.
console.log('PASS: three non-splitting waves (central tank + one per containment lock), far tanks emptied, original door unlock preserved.');
// v0.9.87: the Meson case light stays on. It is steady, and "Gun Acquired"
// now destroys only the case marker the weapon terminal already removed.
assert.deepEqual(after[671],{...before[671],'Light\\Type':'CONSTANT'});
assert.equal(before[671]['Light\\Type'],'RANDOM');
const acquiredOld=actions(before[673]), acquiredNew=actions(after[673]);
assert.deepEqual(acquiredOld.map(a=>a['Object Guid']),[before[672].guid,before[671].guid]);
assert.deepEqual(acquiredNew,acquiredOld.map(a=>({...a,'Object Guid':before[700].guid})));
assert.equal(actions(before[674])[1]['Object Guid'],before[700].guid);
assert.equal(actions(before[674])[1].type,'1');
const {['Do\\Action[0]\\Object Guid']:_a,['Do\\Action[1]\\Object Guid']:_b,...restNew}=after[673];
const {['Do\\Action[0]\\Object Guid']:_c,['Do\\Action[1]\\Object Guid']:_d,...restOld}=before[673];
assert.deepEqual(restNew,restOld);
console.log('PASS: Meson case light steady and kept with its halo after the cannon is taken.');