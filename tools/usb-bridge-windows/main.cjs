const {app, BrowserWindow, Tray, Menu, nativeImage, ipcMain, shell, utilityProcess, crashReporter} = require('electron');
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
let win, tray, worker, quitting = false, config, logFile, configFile, control, lines = [], generation = 0;
let retryTimer, failures=0, requestId=0;
const pending=new Map();
const defaults = {port:'', server:'', route:true, autostart:false, hide:true, logging:true};
function validate(value) {
  const c = {...defaults, ...value};
  if (typeof c.port !== 'string' || (c.port && !/^COM[1-9][0-9]*$/i.test(c.port))) throw Error('Invalid COM port');
  if (typeof c.server !== 'string' || c.server.length > 127 || (c.server && !/^(kubik|wss):\/\/[^\s]+$/.test(c.server))) throw Error('Use kubik://host:18790 or wss://host/path');
  for (const k of ['route','autostart','hide','logging']) if (typeof c[k] !== 'boolean') throw Error('Invalid setting');
  return Object.fromEntries(Object.keys(defaults).map(k=>[k,c[k]]));
}
function append(message) {
  const line = new Date().toISOString() + ' ' + String(message).slice(0,2000);
  lines.push(line); if(lines.length>500) lines.shift();
  if(logFile && (config?.logging || /fatal|crash|error|exited/i.test(line))) try {
    if(fs.existsSync(logFile) && fs.statSync(logFile).size>2*1024*1024) {fs.rmSync(logFile+'.1',{force:true});fs.renameSync(logFile,logFile+'.1');}
    fs.appendFileSync(logFile,line+'\n');
  } catch {}
  if(win && !win.isDestroyed() && !win.webContents.isDestroyed()) {try{win.webContents.send('bridge:log',line)}catch{}}
}
async function freePort() {
  const s=http.createServer();
  await new Promise((resolve,reject)=>{s.once('error',reject);s.listen(0,'127.0.0.1',resolve)});
  const port=s.address().port; await new Promise(r=>s.close(r));return port;
}
function rejectRequests(reason) {
  for(const entry of pending.values()){clearTimeout(entry.timer);entry.reject(Error(reason))}
  pending.clear();
}
async function stop() {
  generation++;clearTimeout(retryTimer);retryTimer=null;
  const old=worker;worker=null;control=null;rejectRequests('Bridge stopped');
  if(old) await new Promise(resolve=>{
    const timeout=setTimeout(resolve,3000);
    old.once('exit',()=>{clearTimeout(timeout);resolve()});
    if(!old.kill()){clearTimeout(timeout);resolve()}
  });
}
function scheduleRestart(token) {
  if(quitting||token!==generation)return;
  const delay=Math.min(30000,2000*2**Math.min(failures++,4));
  append('USB process restart in '+delay/1000+' s');
  retryTimer=setTimeout(()=>start(false).catch(e=>{append('Restart error: '+e.stack);scheduleRestart(generation)}),delay);
}
async function start(reset=true) {
  const expected=generation+1;
  await stop();if(expected!==generation||quitting)return;
  if(reset)failures=0;
  const token=generation;const port=await freePort();if(token!==generation||quitting)return;
  control=port;
  const w=utilityProcess.fork(path.join(__dirname,'bridge-worker.cjs'),[JSON.stringify({port:config.port||undefined,server:config.server||null,usbRoute:config.route,control:port,quiet:false})],{serviceName:'Kubik USB Bridge',stdio:'pipe'});
  worker=w;
  w.stdout?.on('data',data=>append('USB stdout: '+data));
  w.stderr?.on('data',data=>append('USB stderr: '+data));
  w.on('spawn',()=>append('USB process PID '+w.pid));
  w.on('message',m=>{
    if(worker!==w)return;
    if(m.log)append(m.log);
    if(m.id&&pending.has(m.id)){
      const entry=pending.get(m.id);pending.delete(m.id);clearTimeout(entry.timer);
      if(m.error)entry.reject(Error(m.error));else entry.resolve(m.ports);
    }
  });
  w.on('error',(...args)=>append('USB process error: '+args.map(String).join(' ')));
  w.on('exit',code=>{
    if(worker!==w)return;
    worker=null;control=null;rejectRequests('USB process exited');
    append('USB process exited ('+code+', 0x'+(Number(code)>>>0).toString(16)+')');
    scheduleRestart(token);
  });
  append('Bridge started');
}
function listPorts(){
  if(!worker)return Promise.resolve([]);
  return new Promise((resolve,reject)=>{
    const id=++requestId;
    const timer=setTimeout(()=>{pending.delete(id);reject(Error('COM enumeration timed out'))},4000);
    pending.set(id,{resolve,reject,timer});
    try{worker.postMessage({type:'ports',id})}catch(e){clearTimeout(timer);pending.delete(id);reject(e)}
  });
}
async function command(body) {
  if(!control||!worker)throw Error('Bridge is stopped');
  const r=await fetch('http://127.0.0.1:'+control+'/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body),signal:AbortSignal.timeout(4500)});
  const data=await r.json();if(!r.ok||data.ok===false)throw Error(data.error||'Device unavailable');return data;
}
function show(){win.show();win.focus();}
function trusted(event){if(event.sender!==win.webContents||event.senderFrame!==win.webContents.mainFrame)throw Error('Untrusted caller');}
if(!app.requestSingleInstanceLock()){app.quit();} else {
app.on('second-instance',()=>{if(win)show()});
app.whenReady().then(async()=>{
  configFile=path.join(app.getPath('userData'),'settings.json');logFile=path.join(app.getPath('userData'),'kubik.log');
  try{config=validate(JSON.parse(fs.readFileSync(configFile,'utf8')))}catch{config={...defaults}}
  try{crashReporter.start({uploadToServer:false});}catch(e){append('Crash reporter error: '+e.message)}
  append('Application '+app.getVersion()+' started; Electron '+process.versions.electron);
  app.on('child-process-gone',(_event,details)=>append('Child process gone: '+JSON.stringify(details)));
  win=new BrowserWindow({width:580,height:780,minWidth:480,minHeight:600,show:false,webPreferences:{preload:path.join(__dirname,'preload.cjs'),contextIsolation:true,nodeIntegration:false,sandbox:true}});
  win.webContents.setWindowOpenHandler(()=>({action:'deny'}));win.webContents.on('will-navigate',e=>e.preventDefault());
  win.on('close',e=>{if(!quitting){e.preventDefault();win.hide()}});
  const svg='<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><rect x="1" y="1" width="30" height="30" rx="8" fill="#227e70"/><circle cx="11" cy="14" r="3" fill="white"/><circle cx="21" cy="14" r="3" fill="white"/><path d="M10 21 Q16 27 22 21" fill="none" stroke="white" stroke-width="2"/></svg>';
  tray=new Tray(nativeImage.createFromDataURL('data:image/svg+xml;base64,'+Buffer.from(svg).toString('base64')));
  tray.setToolTip('Kubik Bridge');tray.on('double-click',show);
  tray.setContextMenu(Menu.buildFromTemplate([{label:'Open Kubik Bridge',click:show},{label:'Restart bridge',click:()=>start().catch(e=>append(e.message))},{label:'Stop bridge',click:()=>stop()},{label:'Open logs folder',click:()=>shell.openPath(path.dirname(logFile))},{type:'separator'},{label:'Exit',click:()=>app.quit()}]));
  const handle=(name,fn)=>ipcMain.handle(name,async(e,...args)=>{trusted(e);return fn(...args)});
  handle('bridge:load',()=>({config,lines,running:!!worker}));
  handle('bridge:ports',listPorts);
  handle('bridge:save',async value=>{config=validate(value);fs.writeFileSync(configFile,JSON.stringify(config,null,2));app.setLoginItemSettings({openAtLogin:config.autostart});await start();return config});
  handle('bridge:status',async()=>({running:!!worker,device:await command({cmd:'info'}).catch(()=>null)}));
  handle('bridge:device',async value=>{
    const body={cmd:'set'};
    if(typeof value.usb_preferred==='boolean')body.usb_preferred=value.usb_preferred;
    for(const [k,min,max] of [['volume',0,100],['ui_volume',0,100],['brightness',10,255]]) if(Number.isInteger(value[k])&&value[k]>=min&&value[k]<=max)body[k]=value[k];
    if(Object.keys(body).length===1)throw Error('No valid device setting');return command(body);
  });
  handle('bridge:stop',stop);handle('bridge:start',start);handle('bridge:logs',()=>shell.openPath(path.dirname(logFile)));
  await start().catch(e=>{append('Start error: '+e.stack);scheduleRestart(generation)});
  await win.loadFile('index.html');if(!config.hide||!app.getLoginItemSettings().wasOpenedAtLogin)show();
}).catch(e=>{append('Fatal UI startup error: '+e.stack);console.error(e);app.quit()});
app.on('before-quit',()=>{quitting=true;clearTimeout(retryTimer);worker?.kill()});
app.on('window-all-closed',()=>{});
}
