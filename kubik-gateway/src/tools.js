import { randomUUID } from 'node:crypto';
import { z } from 'zod';
const device=z.string().regex(/^[a-z0-9][a-z0-9_-]{0,63}$/);
const id=z.string().regex(/^[A-Za-z0-9_-]{1,32}$/);
const text=z.string().min(1).max(4096).refine(v=>Buffer.byteLength(v)<=4096&&!!v.trim());
export function registerTools(mcp,host,queue) {
  function tool(name,description,schema,fn){
    mcp.registerTool(name,{description,inputSchema:schema},async args=>{
      try{return {content:[{type:'text',text:JSON.stringify(await fn(args))}]};}
      catch(e){const safe=['device offline or not authorized','device disconnected','maximum 1000 UTF-8 bytes','unknown, expired or unowned voice command','invalid reply'];return {isError:true,content:[{type:'text',text:safe.includes(e.message)?e.message:'operation failed'}]};}
    });
  }
  async function session(device){
    const s=host.server.getSession(device);
    if(!s||s.closed||!await s.authorize()||host.server.getSession(device)!==s)throw new Error('device offline or not authorized');
    return s;
  }
  async function send(device,packet){
    const s=await session(device);
    if(!s.send(packet))throw new Error('device disconnected');
    return {status:'sent',id:packet.id??null}; // not a device acknowledgement
  }
  tool('kubik_list_devices','List authenticated online Kubik devices',{},async()=>{const result=[];for(const id of host.server.onlineDevices){try{await session(id);result.push(id);}catch{}}return result;});
  tool('kubik_get_status','Read online device identity and reported volume',{device},async a=>{
    const s=await session(a.device);return {id:s.device.id,name:s.device.name,firmware:s.device.fw,volume:s.volume,online:true,mascotLast:s.mascotLast??null};
  });
  tool('kubik_animate','Send a temporary Mascot animation; requires compatible firmware',{
    device,id:id.optional(),emotion:z.enum(['neutral','happy','joy','love','sad','angry','surprised','confused','sleepy','thinking','wink','shy','proud','dizzy']).optional(),
    animation:z.enum(['wink','yawn','look','roll','sneeze','hiccup','puff','smile']).optional(),
    gaze:z.enum(['center','left','right','up','down']).optional(),sound:z.enum(['none','success','error','notify']).optional(),
    text:z.string().refine(v=>Buffer.byteLength(v)<=96).optional(),progress:z.number().int().min(0).max(100).optional(),
    duration_ms:z.number().int().min(250).max(60000).optional(),policy:z.enum(['queue','immediate','drop_if_busy']).optional()
  },({device,id,...fields})=>send(device,{t:'mascot.animate',id:id??randomUUID().replaceAll('-',''),...fields}));
  tool('kubik_cancel','Cancel a Mascot animation by id',{device,id},a=>send(a.device,{t:'mascot.cancel',id:a.id}));
  tool('kubik_show_text','Display a silent text card',{device,text},a=>{
    if(Buffer.byteLength(a.text)>1000)throw new Error('maximum 1000 UTF-8 bytes');
    return send(a.device,{t:'text',kind:'notify',text:a.text});
  });
  tool('kubik_speak','Speak text using host TTS; may queue until device reconnects',{device,text},a=>host.events.notify(a.device,a.text));
  tool('kubik_get_voice_command','Claim next pending recognized voice command; reply with its claim token',{device:device.optional()},a=>queue.claim(a.device));
  tool('kubik_reply','Answer a claimed voice command; gateway performs TTS',{id:z.string().uuid(),claim:z.string().uuid(),text},a=>queue.reply(a.id,a.claim,a.text));
}
