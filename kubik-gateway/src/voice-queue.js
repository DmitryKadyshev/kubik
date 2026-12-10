import { randomUUID } from 'node:crypto';

// Bounded, ephemeral commands. A claim token prevents two clients answering one turn.
export class VoiceQueue {
  #items = new Map();
  constructor({limit=32, ttl=120000}={}) { this.limit=limit; this.ttl=ttl; }
  dispatch(turn) {
    this.sweep();
    if(turn.signal?.aborted || turn.isCurrent?.()===false)throw new Error('voice turn superseded');
    if (this.#items.size>=this.limit) throw new Error('voice queue full');
    return new Promise((resolve,reject)=>{
      const id=randomUUID();
      const entry={id,turn,createdAt:Date.now(),resolve,reject,claim:null};
      this.#items.set(id,entry);
      entry.abort=()=>this.finish(entry,null,new Error('voice turn aborted'));
      turn.signal?.addEventListener('abort',entry.abort,{once:true});
      entry.timer=setTimeout(()=>this.finish(entry,null,new Error('voice command expired')),this.ttl);
      entry.timer.unref?.();
    });
  }
  finish(e,value,error) {
    if(!this.#items.delete(e.id))return;
    clearTimeout(e.timer);
    e.turn.signal?.removeEventListener('abort',e.abort);
    if(error)e.reject(error);else e.resolve(value);
  }
  sweep() {
    for(const e of this.#items.values())if(e.turn.isCurrent?.()===false)this.finish(e,null,new Error('voice turn superseded'));
  }
  claim(device) {
    this.sweep();
    for(const e of this.#items.values()){
      if(e.claim || (device && e.turn.device.id!==device))continue;
      e.claim=randomUUID();
      return {id:e.id,device:e.turn.device.id,transcript:e.turn.transcript,claim:e.claim,createdAt:e.createdAt};
    }
    return null;
  }
  reply(id,claim,text) {
    this.sweep();
    const e=this.#items.get(id);
    if(!e || !e.claim || e.claim!==claim)throw new Error('unknown, expired or unowned voice command');
    if(typeof text!=='string'||!text.trim()||Buffer.byteLength(text)>4096)throw new Error('invalid reply');
    this.finish(e,text);
    return {accepted:true};
  }
  close(){for(const e of this.#items.values())this.finish(e,null,new Error('gateway stopping'));}
}
