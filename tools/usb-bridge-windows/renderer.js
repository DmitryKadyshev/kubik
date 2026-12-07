const $=id=>document.getElementById(id);
let busy=false, initialized=false, lastDevice=null, edited=false;
const keys=['port','server','route','autostart','hide','logging'];
function err(e){$('error').textContent=e?.message||String(e)}
function append(line){const log=$('log');log.textContent=(log.textContent+line+'\n').split('\n').slice(-501).join('\n');log.scrollTop=log.scrollHeight}
async function ports(selected=$('port').value){const list=await kubik.ports();$('port').replaceChildren(new Option('Автоматически',''));for(const p of list)$('port').add(new Option(p.path+' · '+p.label,p.path));if(selected&&!list.some(p=>p.path===selected))$('port').add(new Option(selected+' (не подключён)',selected));$('port').value=selected}
async function action(fn){if(busy)return;busy=true;$('error').textContent='';try{await fn()}catch(e){err(e)}finally{busy=false}}
async function status(){if(busy||!initialized)return;busy=true;try{const s=await kubik.status();const d=s.device;$('status').textContent=!s.running?'Остановлен':d?(d.online?'Online · '+d.via:'USB подключён · offline'):'Ожидание устройства';$('metrics').textContent=d?['Firmware: '+d.fw,'Wi-Fi: '+d.wifi_connected,'Radio: '+d.wifi_radio_started,'Uptime: '+Math.round(d.uptime_ms/1000)+' s','Heap: '+d.heap+' B','Battery: '+d.battery_pct+'%'].join('\n'):'Нет данных';$('preferred').disabled=!d||typeof d.usb_preferred!=='boolean';$('apply').disabled=!d;if(d&&!edited){$('preferred').checked=!!d.usb_preferred;for(const k of ['volume','ui_volume','brightness'])$(k).value=d[k]??'';}lastDevice=d;}catch(e){err(e)}finally{busy=false}}
for(const k of ['preferred','volume','ui_volume','brightness'])$(k).addEventListener('input',()=>edited=true);
$('refresh').onclick=()=>action(()=>ports());
$('save').onclick=()=>action(async()=>{const c={};for(const k of keys)c[k]=$(k).type==='checkbox'?$(k).checked:$(k).value;await kubik.save(c)});
$('stop').onclick=()=>action(()=>kubik.stop());
$('logs').onclick=()=>action(()=>kubik.logs());
$('apply').onclick=()=>action(async()=>{const c={};if(!$('preferred').disabled)c.usb_preferred=$('preferred').checked;for(const k of ['volume','ui_volume','brightness'])if($(k).value!=='')c[k]=Number($(k).value);await kubik.device(c);edited=false});
kubik.onLog(append);
(async()=>{const {config,lines}=await kubik.load();await ports(config.port);for(const k of keys){if($(k).type==='checkbox')$(k).checked=config[k];else $(k).value=config[k]}for(const l of lines)append(l);initialized=true;await status();setInterval(status,2500)})().catch(err);
