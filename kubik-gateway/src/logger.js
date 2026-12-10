// Never log arbitrary provider errors, transcripts, headers, pairing codes or tokens.
export function createLogger(write=line=>console.error(line)){
  return value=>{
    let record;
    if(typeof value==='object'&&value){
      record={event:String(value.event||'gateway.event')};
      for(const key of ['duration_ms','status','bytes','outcome','code'])if(typeof value[key]==='number'||(typeof value[key]==='string'&&/^[a-zA-Z0-9_.-]{1,48}$/.test(value[key])))record[key]=value[key];
    }else{
      const phase=/^kubik: ([a-z0-9_-]+) turn (\d+) phase ([a-zA-Z0-9_.-]+) \+(\d+)ms$/.exec(value);
      const latency=/^kubik: ([a-z0-9_-]+) turn (\d+) latency: speech-to-text (\d+) ms, agent (\d+) ms, text-to-speech (\d+) ms; .* (\d+) ms after the button$/.exec(value);
      if(phase)record={event:'voice.phase',device:phase[1],turn:Number(phase[2]),phase:phase[3],elapsed_ms:Number(phase[4])};
      else if(latency)record={event:'voice.latency',device:latency[1],turn:Number(latency[2]),stt_ms:+latency[3],agent_ms:+latency[4],tts_ms:+latency[5],total_ms:+latency[6]};
      else record={event:'sdk.event'};
    }
    write(JSON.stringify({ts:new Date().toISOString(),...record}));
  };
}
