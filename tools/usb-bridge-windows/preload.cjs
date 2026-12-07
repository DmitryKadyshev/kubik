const {contextBridge,ipcRenderer}=require('electron');
contextBridge.exposeInMainWorld('kubik',{
load:()=>ipcRenderer.invoke('bridge:load'),ports:()=>ipcRenderer.invoke('bridge:ports'),save:c=>ipcRenderer.invoke('bridge:save',c),
status:()=>ipcRenderer.invoke('bridge:status'),device:c=>ipcRenderer.invoke('bridge:device',c),
start:()=>ipcRenderer.invoke('bridge:start'),stop:()=>ipcRenderer.invoke('bridge:stop'),logs:()=>ipcRenderer.invoke('bridge:logs'),
onLog:fn=>ipcRenderer.on('bridge:log',(_event,line)=>fn(line))
});
