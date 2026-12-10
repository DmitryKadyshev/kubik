import test from 'node:test';
import assert from 'node:assert/strict';
import {VoiceQueue} from '../src/voice-queue.js';
test('exclusive claim and correlated reply',async()=>{
 const q=new VoiceQueue(),pending=q.dispatch({device:{id:'kubik-1'},transcript:'hello',isCurrent:()=>true});
 const item=q.claim();assert.equal(item.transcript,'hello');assert.equal(q.claim(),null);
 assert.throws(()=>q.reply(item.id,'wrong','bad'));
 q.reply(item.id,item.claim,'answer');assert.equal(await pending,'answer');
 assert.throws(()=>q.reply(item.id,item.claim,'again'));
});
test('superseded command cannot be answered',async()=>{
 const q=new VoiceQueue();let current=true;
 const pending=q.dispatch({device:{id:'kubik-1'},transcript:'hello',isCurrent:()=>current});
 const rejection=assert.rejects(pending,/superseded/);const item=q.claim();current=false;
 assert.throws(()=>q.reply(item.id,item.claim,'late'));await rejection;
});
