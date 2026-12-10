import { readJsonBounded } from '../../openclaw-kubik/src/http-response.js';
import { defineAdapter } from '../../openclaw-kubik/src/agent-sdk/define.js';

// Operator-configured endpoint only; tool calls cannot change URLs or credentials.
export function makeRouter({queue, agents={}, routes={}, defaultAgent='pull', env=process.env, fetchImpl=fetch,log=()=>{}}) {
  const running=new Set();
  return defineAdapter({
    id:'kubik-gateway',label:'Kubik Gateway',setup:[],
    async connect(){
      for(const [name,a] of Object.entries(agents)){
        if(a.type!=='openai-compatible')throw new Error('unsupported adapter: '+name);
        const u=new URL(a.baseUrl);
        if(!['http:','https:'].includes(u.protocol)||u.username||u.password||u.search||u.hash)throw new Error('invalid agent URL');
        if(!a.model||!a.keyEnv||!env[a.keyEnv])throw new Error('missing agent model or credential: '+name);
      }
      for(const name of [defaultAgent,...Object.values(routes)])if(name!=='pull'&&!Object.hasOwn(agents,name))throw new Error('unknown agent route: '+name);
    },
    async reply(turn){
      const id=turn.device.id, name=Object.hasOwn(routes,id)?routes[id]:defaultAgent;
      const started=performance.now();
      if(name==='pull'){try{return await queue.dispatch(turn);}finally{log({event:'agent.pull',duration_ms:Math.round(performance.now()-started)});}}
      if(running.has(id))throw new Error('previous agent request still running');
      running.add(id);
      try{
        const a=agents[name];
        const response=await fetchImpl(a.baseUrl.replace(/\/$/,'')+'/chat/completions',{
          method:'POST',redirect:'error',headers:{Authorization:'Bearer '+env[a.keyEnv],'Content-Type':'application/json'},
          signal:AbortSignal.any([turn.signal,AbortSignal.timeout(120000)]),
          body:JSON.stringify({model:a.model,messages:[{role:'user',content:turn.transcript}],stream:false,user:id})
        });
        if(!response.ok){await response.body?.cancel();throw new Error('agent HTTP '+response.status);}
        const result=await readJsonBounded(response,256*1024,'agent response');
        const text=result?.choices?.[0]?.message?.content;
        if(typeof text!=='string'||!text.trim()||text.length>8192)throw new Error('invalid agent reply');
        return text;
      }finally{running.delete(id);log({event:'agent.http',duration_ms:Math.round(performance.now()-started)});}
    },
    async close(){queue.close();}
  });
}
