const parent = process.parentPort;
const opts = JSON.parse(process.argv[2] || '{}');
const log = (...args) => parent.postMessage({log:args.map(String).join(' ')});
console.log=console.error=log;
function fatal(error) {
  log('Fatal USB process error:',error?.stack || error);
  process.exit(1);
}
process.on('uncaughtException',fatal);
process.on('unhandledRejection',fatal);
parent.on('message',async event=>{
  const m=event.data;
  if(m?.type!=='ports')return;
  try {
    const {SerialPort}=require('serialport');
    const ports=(await SerialPort.list()).map(p=>({path:p.path,label:p.friendlyName||p.manufacturer||p.path,vendorId:p.vendorId}));
    parent.postMessage({id:m.id,ports});
  } catch(e){parent.postMessage({id:m.id,error:e.message});}
});
(async()=>{
  const {runBridge}=await import('./vendor/tools/usb-bridge/bridge.mjs');
  log('USB process started',process.pid,'Node',process.versions.node,'ABI',process.versions.modules);
  await runBridge(opts);
})().catch(fatal);
