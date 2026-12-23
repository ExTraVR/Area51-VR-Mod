// Run from the mod root. Read the installed maps and write only to build/.
import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const root=process.argv[2] || '../Area 51 Game/AREA-51/LEVELS/CAMPAIGN';
const output='build/scripted-scenes';
fs.mkdirSync(output,{recursive:true});
const maps=fs.readdirSync(root).filter(m=>fs.existsSync(path.join(root,m,'LEVEL.DFS')));
assert.equal(maps.length,19);
const source=fs.readFileSync('src/script_skip.hpp','utf8');
const entries=source.split('Scene scenes[]={')[1].split('\n};')[0].replace(/\/\/[^\n]*/g,'');
const scenes=[...entries.matchAll(/\{"(\w+)",0x(\w{16})ull,(?:0x(\w{16})ull|0),\s*\{(\{[^]*?\})\}(?:,\s*0x(\w{16})ull)?\}/g)];
assert.equal(scenes.length,16);
assert.equal(new Set(scenes.map(s=>s[2])).size,scenes.length);
let voices=0,delays=0,total=0;
for (const map of maps) {
    const file=path.join(output,map+'.txt');
    execFileSync(process.execPath,['cmake/decode-level.mjs',path.join(root,map),file]);
    const objects=fs.readFileSync(file,'utf8').split(/^@/m).slice(1).map(block=>{
        const [head,...lines]=block.trimEnd().split('\n');
        const [number,id]=head.split(' ');
        const fields={},actions=[];
        for (const line of lines) {
            const pos=line.indexOf('='),key=line.slice(2,pos),raw=line.slice(pos+1);
            fields[key]=raw.startsWith('"') ? JSON.parse(raw) : raw;
            const m=key.match(/^Do\\Action\[(\d+)\]\\(.*)$/);
            if (m) (actions[m[1]]??={type:+fields['Trigger Object\\AIfType['+m[1]+']']})[m[2]]=fields[key];
        }
        return {number,id,fields,actions};
    });
    const byId=new Map(objects.map(o=>[o.id,o]));
    const starts=objects.filter(o=>o.actions.some(a=>a.Property?.endsWith('\\CinemaOn') && a['Set Bool']==='1'));
    total+=starts.length;
    const targets=scenes.filter(s=>s[1]===map);
    console.log(map,'CinemaOn triggers',starts.map(o=>o.number).join(',')||'-',
                'new skip triggers',targets.map(s=>byId.get(s[2]).number).join(',')||'-');
    function once(id) {
        const obj=byId.get(id);
        assert.ok(obj,map+' missing '+id);
        assert.equal(obj.fields['Trigger Object\\Behavior'],'ONCE');
        assert.equal(obj.fields['Trigger Object\\Reset Style'],'DESTROY');
        return obj.actions;
    }
    for (const [,,id,camera,steps,prerequisite] of targets) {
        const actions=once(id);
        if (prerequisite) once(prerequisite);
        if (camera) {
            assert.ok(byId.has(camera));
            assert.ok(objects.some(o=>o.actions.some(a=>a.Property?.endsWith('\\CinemaCameraGuid') &&
                a['Source Guid']===camera)));
        }
        for (const step of steps.matchAll(/\{(\d+),"([^"]+)",Kind::(\w+)(?:,([^}]+))?\}/g)) {
            const [,index,name,kind,extra]=step,a=actions[+index];
            if (kind==='Delay') {
                ++delays;
                const [,duration,fade]=extra.split(',').map(x=>parseFloat(x));
                assert.equal(a.type,101);
                assert.equal(+a.Delay,duration);
                const next=actions[+index+1];
                if (fade) {
                    assert.equal(next.type,15);
                    assert.equal(+next.FadeTime,fade);
                    assert.equal(next.FadeColor,'0xff000000');
                    assert.equal(next.FadeAudio,'0');
                } else {
                    assert.equal(next.type,2);
                    assert.equal(next.Operation,'Activate');
                    assert.equal(next['Object Guid'],objects[574].id);
                    assert.equal(objects[574].id,'80CED7DC7F87BC00');
                }
                continue;
            }
            ++voices;
            assert.equal(a.type,23);
            assert.equal(a.SoundName,name);
            assert.equal(a.Block,'1');
            assert.equal(a['Interrupt AI'],kind==='Goal'?'1':'0');
            assert.equal(a.CharacterGCode,extra?'0':'1');
            if (extra) assert.equal(a['Character Guid'],extra.slice(2,-3));
            assert.equal(+a.PreDelay,0);
            assert.equal(+a.PostDelay,0);
        }
    }
    if (map==='DREAMLND') {
        for (const [tracker,p] of [[1037,1035],[1041,1039]]) {
            assert.ok(source.includes(objects[tracker].id) && source.includes(objects[p].id));
            assert.equal(objects[tracker].fields['Tracker\\PathGuid'],objects[p].id);
            assert.equal(objects[tracker].fields['Tracker\\PlayType'],'ONCE');
            assert.equal(objects[p].fields['Path\\Key[1]\\DeltaTime'],'3');
            assert.equal(objects[p].fields['Path\\Key[2]\\DeltaTime'],undefined);
        }
        assert.equal(objects[1042].fields['Path\\Key[2]\\ObjectGuid'],objects[1026].id);
    }
}
assert.equal(voices,19);
assert.equal(delays,4);
console.log('PASS:',maps.length,'maps,',total,'camera start triggers,',voices,'blocking lines and',delays,'camera waits.');
