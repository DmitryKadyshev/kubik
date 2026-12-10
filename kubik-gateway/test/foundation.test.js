import test from 'node:test';
import assert from 'node:assert/strict';
import {createLogger} from '../src/logger.js';
import {instrumentEngine} from '../src/metrics.js';
import {registerTools} from '../src/tools.js';
import {VoiceQueue} from '../src/voice-queue.js';

test('MCP tool registration, authorization, validation and safe errors',async()=>{
 const tools=new Map(),packets=[];
 const session={device:{id:'kubik-test',name:'test'},authorize:async()=>true,send:p=>(packets.push(p),true)};
 const host={server:{getSession:id=>id==='kubik-test'?session:null,onlineDevices:['kubik-test','offline']},events:{notify:async()=>({ok:true})}};
 const queue=new VoiceQueue();
 registerTools({registerTool:(name,meta,fn)=>tools.set(name,{meta,fn})},host,queue);
 assert.equal(tools.size,8);
 async function call(name,args){const t=tools.get(name);for(const [k,s] of Object.entries(t.meta.inputSchema))s.parse(args[k]);return t.fn(args);}
 const result=await call('kubik_animate',{device:'kubik-test',emotion:'happy'});
 assert.equal(JSON.parse(result.content[0].text).status,'sent');
 assert.equal(packets[0].t,'mascot.animate');
 assert.equal((await call('kubik_animate',{device:'offline',emotion:'happy'})).isError,true);
 await assert.rejects(call('kubik_animate',{device:'kubik-test',duration_ms:100000}));
 assert.deepEqual(JSON.parse((await call('kubik_list_devices',{})).content[0].text),['kubik-test']);
 session.authorize=async()=>{throw Error('SECRET');};
 assert.equal((await call('kubik_get_status',{device:'kubik-test'})).content[0].text,'operation failed');
});
test('queue abort releases ownership',async()=>{
 const queue=new VoiceQueue(),c=new AbortController();
 const pending=queue.dispatch({device:{id:'kubik-test'},transcript:'test',signal:c.signal});
 const rejection=assert.rejects(pending,/aborted/);
 const item=queue.claim();c.abort();await rejection;
 assert.throws(()=>queue.reply(item.id,item.claim,'late'));
});
test('structured timing excludes secret contents',async()=>{
 const lines=[],log=createLogger(s=>lines.push(JSON.parse(s)));
 log('secret token and transcript');log('kubik: kubik-test turn 1 phase stt +42ms');
 const engine=instrumentEngine({async commit(){return 'SECRET';},async speak(t,o){o.onAudio(Buffer.alloc(2));return {cancelled:false};}},log);
 assert.equal(await engine.commit(),'SECRET');await engine.speak('SECRET',{onAudio(){}});
 assert.equal(lines[1].elapsed_ms,42);assert.ok(lines.some(x=>x.event==='tts.first_audio'));
 assert.ok(!JSON.stringify(lines).includes('SECRET'));assert.ok(!JSON.stringify(lines).includes('secret token'));
});
