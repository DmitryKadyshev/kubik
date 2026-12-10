import test from 'node:test';
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {createServer} from 'node:net';
import {once} from 'node:events';
import {mkdtemp,writeFile,rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {Client} from '@modelcontextprotocol/sdk/client/index.js';
import {StreamableHTTPClientTransport} from '@modelcontextprotocol/sdk/client/streamableHttp.js';
async function port(){const s=createServer();s.listen(0,'127.0.0.1');await once(s,'listening');const p=s.address().port;await new Promise(r=>s.close(r));return p;}
test('real MCP HTTP initialization, listing, invocation and access controls',async t=>{
 const dir=await mkdtemp(join(tmpdir(),'kubik-mcp-'));
 const mcp=await port(),device=await port(),token='test-token-'.repeat(4);
 const config=join(dir,'gateway.json');
 await writeFile(config,JSON.stringify({listener:{host:'127.0.0.1',port:device},mcp:{host:'127.0.0.1',port:mcp},voice:{baseUrl:'https://mock.invalid/v1'},defaultAgent:'pull'}));
 const child=spawn(process.execPath,[new URL('../src/main.js',import.meta.url).pathname],{env:{...process.env,KUBIK_STATE_DIR:dir,KUBIK_CONFIG:config,KUBIK_MCP_TOKEN:token,OPENAI_API_KEY:'test-only'},stdio:['ignore','ignore','pipe']});
 let logs='';child.stderr.on('data',d=>logs+=d);
 const closed=once(child,'exit');
 t.after(async()=>{child.kill('SIGTERM');const timer=setTimeout(()=>child.kill('SIGKILL'),3000);await closed;clearTimeout(timer);await rm(dir,{recursive:true,force:true});});
 const url=new URL('http://127.0.0.1:'+mcp+'/mcp');
 for(let i=0;i<100&&!logs.includes('mcp.listening');i++){if(child.exitCode!==null)break;await new Promise(r=>setTimeout(r,50));}
 assert.ok(logs.includes('mcp.listening'),logs);
 const headers={Authorization:'Bearer '+token,'Content-Type':'application/json',Accept:'application/json, text/event-stream'};
 const post=(h,body)=>fetch(url,{method:'POST',headers:h,body});
 assert.equal((await post({'Content-Type':'application/json'},'{}')).status,403);
 assert.equal((await post({...headers,Origin:'https://evil.invalid'},'{}')).status,403);
 assert.equal((await post(headers,'{broken')).status,400);
 assert.equal((await post(headers,' '.repeat(65537))).status,413);
 const client=new Client({name:'foundation-test',version:'1'});
 const transport=new StreamableHTTPClientTransport(url,{requestInit:{headers}});
 try{
 await client.connect(transport);
 assert.equal((await client.listTools()).tools.length,8);
 const r=await client.callTool({name:'kubik_list_devices',arguments:{}});
 assert.deepEqual(JSON.parse(r.content[0].text),[]);
 const fail=await client.callTool({name:'kubik_get_status',arguments:{device:'kubik-offline'}});
 assert.equal(fail.isError,true);
 }finally{await client.close();}
 assert.ok(!logs.includes(token));assert.ok(!logs.includes('test-only'));
});
