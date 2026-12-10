// Full wire path: existing protocol-v5 emulator, actual TLS host, real HttpEngine with mock provider.
import test from 'node:test';
import assert from 'node:assert/strict';
import {mkdtemp,rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {createServer} from 'node:net';
import {once} from 'node:events';
import {createAgentHost} from '../../openclaw-kubik/src/agent-sdk/host.js';
import {HttpEngine} from '../../openclaw-kubik/src/engines/http.js';
import {connectDevice,DEFAULT_DEVICE_KEY,tone,sleep} from '../../openclaw-kubik/test/helpers.js';
import {makeRouter} from '../src/router.js';
import {VoiceQueue} from '../src/voice-queue.js';
import {instrumentEngine} from '../src/metrics.js';

test('TLS pairing, reconnect, ADPCM voice → STT → MCP queue → TTS → playback',async t=>{
 const stateDir=await mkdtemp(join(tmpdir(),'kubik-foundation-'));
 const listener=createServer();listener.listen(0,'127.0.0.1');await once(listener,'listening');
 const port=listener.address().port;await new Promise(r=>listener.close(r));
 const queue=new VoiceQueue(),events=[],requests=[];
 const adapter=makeRouter({queue});
 const host=await createAgentHost({stateDir,adapter,env:{OPENAI_API_KEY:'test-only'},config:{version:2,listener:{host:'127.0.0.1',port},voice:{baseUrl:'https://mock.invalid/v1',language:'ru'},adapter:{id:adapter.id,setup:{}}},
 lanOptions:{host:'127.0.0.1',discoveryHost:'127.0.0.1',discoveryPort:0},serverOptions:{pairingPollMs:20,pairingTimeoutMs:3000},
 engineFactory:(voice,options)=>instrumentEngine(new HttpEngine(voice,{...options,fetchImpl:async(url,request)=>{
 requests.push(url);
 if(url.endsWith('/audio/transcriptions')){assert.ok(request.body.get('file').size>44);return Response.json({text:'Привет'});}
 if(url.endsWith('/audio/speech')){assert.match(JSON.parse(request.body).input,/Ответ/);return new Response(tone(150));}
 throw Error('unexpected provider endpoint');
 }}),x=>events.push(x))});
 let device;
 t.after(async()=>{device?.close();await host.close();await rm(stateDir,{recursive:true,force:true});});
 const url='wss://127.0.0.1:'+port+'/kubik/v1';
 device=await connectDevice(url,{bind:'seen'});
 const pair=await device.waitFor(e=>e.t==='pair');assert.ok(pair.code);assert.deepEqual(host.server.onlineDevices,[]);
 await assert.rejects(host.pairing.approve('INVALID!'));
 await host.pairing.approve(pair.code);await device.waitFor(e=>e.t==='welcome');await device.waitFor(e=>e.t==='state'&&e.s==='idle');
 const spki=device.peerSpki;device.close();await device.closed;
 device=await connectDevice(url,{bind:'seen'});assert.equal(device.peerSpki,spki);
 assert.ok(device.events.some(e=>e.t==='welcome'));assert.ok(!device.events.some(e=>e.t==='pair'));
 assert.deepEqual(host.server.onlineDevices,[DEFAULT_DEVICE_KEY.device]);
 device.send({t:'ptt',on:true,turn:1});device.sendAudio(1,tone(400));device.send({t:'ptt',on:false,turn:1});
 let command;for(let i=0;i<200&&!command;i++){command=queue.claim();if(!command)await sleep(20);}
 assert.ok(command);assert.equal(command.transcript,'Привет');queue.reply(command.id,command.claim,'Ответ.');
 const end=await device.waitFor(e=>e.t==='speak_end',10000);
 assert.ok(device.receivedMs(end.gen)>0);assert.equal(requests.length,2);
 assert.ok(events.some(e=>e.event==='stt.complete'));assert.ok(events.some(e=>e.event==='tts.first_audio'));
});
