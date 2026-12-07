const {parentPort, workerData} = require('node:worker_threads');
console.log = (...args) => parentPort.postMessage({log: args.map(String).join(' ')});
console.error = console.log;
(async () => {
  const {runBridge} = await import('./vendor/tools/usb-bridge/bridge.mjs');
  await runBridge(workerData);
})().catch(error => { console.error(error.message); process.exitCode = 1; });
