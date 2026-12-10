export function instrumentEngine(engine,log){
  return new Proxy(engine,{get(target,key){
    const value=Reflect.get(target,key,target);
    if(typeof value!=='function')return value;
    if(key!=='commit'&&key!=='speak')return value.bind(target);
    return async (...args)=>{
      const start=performance.now();let outcome='ok',first=false;
      if(key==='speak'){
        const options=args[1]??{};
        args[1]={...options,onAudio:pcm=>{
          if(!first){first=true;log({event:'tts.first_audio',duration_ms:Math.round(performance.now()-start)});}
          options.onAudio?.(pcm);
        }};
      }
      try{const result=await value.apply(target,args);if(result?.cancelled)outcome='cancelled';return result;}
      catch(e){outcome='error';throw e;}
      finally{log({event:key==='commit'?'stt.complete':'tts.complete',duration_ms:Math.round(performance.now()-start),outcome});}
    };
  }});
}
