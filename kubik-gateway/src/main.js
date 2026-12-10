import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import { timingSafeEqual } from 'node:crypto';
import { createLogger } from './logger.js';
import { instrumentEngine } from './metrics.js';
import { HttpEngine } from '../../openclaw-kubik/src/engines/http.js';
const log=createLogger();
import { McpServer } from '@modelcontextprotocol/sdk/server/mcp.js';
import { StreamableHTTPServerTransport } from '@modelcontextprotocol/sdk/server/streamableHttp.js';
import { createAgentHost } from '../../openclaw-kubik/src/agent-sdk/host.js';
import { createFilePairingStore } from '../../openclaw-kubik/src/agent-sdk/pairing-store.js';
import { VoiceQueue } from './voice-queue.js';
import { makeRouter } from './router.js';
import { registerTools } from './tools.js';
const stateDir=process.env.KUBIK_STATE_DIR||'/data';
const command=process.argv[2]||'serve';
if(command==='pair-list'||command==='approve'){
  const store=await createFilePairingStore(stateDir).ready();
  const result=command==='approve'?await store.approve(process.argv[3]):await store.list();
  console.log(JSON.stringify(command==='approve'?{deviceId:result.deviceId,name:result.name}:{approved:result.approved.map(e=>e.split(':')[0]),pending:result.pending.map(({entry,...p})=>({...p,deviceId:entry.split(':')[0]}))},null,2));
}else if(command==='serve'){
  const config=JSON.parse(await readFile(process.env.KUBIK_CONFIG||'/config/gateway.json','utf8'));
  const token=process.env.KUBIK_MCP_TOKEN||'';
  if(Buffer.byteLength(token)<32)throw new Error('KUBIK_MCP_TOKEN must be at least 32 bytes');
  const queue=new VoiceQueue();
  const adapter=makeRouter({queue,agents:config.agents,routes:config.routes,defaultAgent:config.defaultAgent,log});
  const host=await createAgentHost({stateDir,adapter,config:{version:2,listener:config.listener,voice:config.voice,adapter:{id:adapter.id,setup:{}}},log,engineFactory:(voice,options)=>instrumentEngine(new HttpEngine(voice,options),log)});
  let active=0;
  const http=createServer(async(req,res)=>{
    const origin=req.headers.origin;
    const auth=Buffer.from(req.headers.authorization||''),expected=Buffer.from('Bearer '+token);
    if(origin || auth.length!==expected.length || !timingSafeEqual(auth,expected)){res.writeHead(403).end();return;}
    if(req.url!=='/mcp'){res.writeHead(404).end();return;}
    if(req.method==='POST' && !/^application\/json(?:\s*;|$)/i.test(req.headers['content-type']||'')){res.writeHead(415).end();return;}
    if(req.method!=='POST'){res.writeHead(405,{'Allow':'POST'}).end();return;}
    if(active>=16){res.writeHead(429).end();return;}
    active++;
    const started=performance.now();
    let mcp, transport;
    try{
      const chunks=[];let size=0;
      for await(const chunk of req){size+=chunk.length;if(size>65536){res.writeHead(413,{'Connection':'close'}).end();return;}chunks.push(chunk);}
      const body=JSON.parse(Buffer.concat(chunks).toString('utf8'));
      mcp=new McpServer({name:'kubik-gateway',version:'0.1.0'});
      registerTools(mcp,host,queue);
      transport=new StreamableHTTPServerTransport({sessionIdGenerator:undefined,enableJsonResponse:true});
      await mcp.connect(transport);
      await transport.handleRequest(req,res,body);
    }catch(e){if(!res.headersSent)res.writeHead(400);if(!res.writableEnded)res.end();}
    finally{await mcp?.close().catch(()=>{});active--;log({event:'mcp.request',status:res.statusCode,duration_ms:Math.round(performance.now()-started)});}
  });
  http.requestTimeout=30000;http.headersTimeout=10000;http.maxConnections=64;http.setTimeout(150000);
  http.on('error',async e=>{log({event:'mcp.listener_error',code:e.code??'unknown'});await host.close();process.exitCode=1;});
  http.listen(config.mcp?.port??8080,config.mcp?.host??'127.0.0.1',()=>log({event:'mcp.listening'}));
  let stopping=false;
  async function stop(){if(stopping)return;stopping=true;queue.close();http.close();await host.close();}
  process.once('SIGTERM',stop);process.once('SIGINT',stop);
}else throw new Error('commands: serve, pair-list, approve CODE');
