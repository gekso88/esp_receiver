#pragma once

const char WEB_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="ru"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP-receiver · Шлюз - Приёмник</title>
<style>
:root{font-family:system-ui,-apple-system,Segoe UI,sans-serif;color:#1c3441;background:#f1f6f8}*{box-sizing:border-box}
body{margin:0}main{max-width:1040px;margin:auto;padding:28px 18px 50px}header{display:flex;justify-content:space-between;align-items:center;gap:15px;flex-wrap:wrap;margin-bottom:24px}
h1{font-size:28px;margin:0}h2{font-size:20px;margin:0 0 18px}p{line-height:1.5}.sub{color:#63808c;margin:5px 0 0}
.grid{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:16px}.card{background:white;border:1px solid #dce8ed;border-radius:17px;padding:22px;box-shadow:0 5px 20px #1746570a;margin-bottom:16px}
.label{font-size:12px;text-transform:uppercase;letter-spacing:.08em;color:#66828e}.value{font-size:20px;font-weight:700;margin:9px 0}.detail{font-size:13px;color:#607985;line-height:1.5}
.pill{border-radius:30px;padding:9px 14px;background:#e9eff1;color:#4d6874;font-size:13px}.pill.ok{background:#ddf5ea;color:#167a56}.pill.bad{background:#fff0dc;color:#9e6314}
.sensor-list{list-style:none;margin:0;padding:0}.row{display:grid;grid-template-columns:minmax(0,1fr) auto auto;align-items:center;gap:12px;border-top:1px solid #e6edef;padding:14px 0}.row:first-child{border-top:0}
.sensor-title{font-weight:700;font-size:17px;overflow-wrap:anywhere}.sensor-indicators{display:flex;align-items:center;justify-content:flex-end;flex-wrap:wrap;gap:6px 12px}.sensor-status{display:flex;align-items:center;gap:6px;font-size:13px;color:#536d78}.sensor-status::before{content:"";width:8px;height:8px;border-radius:50%;background:currentColor}.sensor-status.online{color:#176849}.sensor-status.offline{color:#a71828;font-weight:700}
.sensor-meta,.sensor-last{font-size:13px;font-weight:400;color:#607985;margin-top:4px}
.battery{display:inline-flex;align-items:center;gap:7px;min-width:68px;color:#176849;font-size:13px;font-weight:700}.battery.low{color:#805600}.battery.critical{color:#a71828}.battery.unknown{color:#536d78}
.battery-case{position:relative;display:block;width:24px;height:13px;padding:2px;border:1.5px solid currentColor;border-radius:3px}.battery-case::after{content:"";position:absolute;right:-4px;top:3px;width:2px;height:4px;background:currentColor;border-radius:1px}
.battery-fill{display:block;width:var(--charge);height:100%;border-radius:1px;background:currentColor}
.icon-button{display:grid;place-items:center;width:40px;height:40px;padding:0;border-radius:9px;background:#e6eff3;color:#215268}.icon-button svg{width:19px;height:19px}
dialog{width:min(420px,calc(100% - 24px));border:1px solid #dce8ed;border-radius:16px;padding:22px;color:#1c3441}dialog::backdrop{background:#172f3d77}dialog .switch{margin-top:16px}dialog .message{margin-bottom:0}
.water-alert{grid-column:1/-1;display:flex;align-items:center;gap:9px;padding:8px 10px;border:1px solid #e77b80;border-radius:8px;background:#fff0f0;color:#a71828}
.water-alert svg{width:18px;height:18px;flex:none;animation:water-blink 1s ease-in-out infinite alternate}.water-alert strong{overflow-wrap:anywhere}
#sensor-form .field+.field{margin-top:12px}
@keyframes water-blink{to{opacity:.3}}@media(prefers-reduced-motion:reduce){.water-alert svg{animation:none}}
.switch{display:flex;align-items:center;gap:9px;white-space:nowrap;font-size:13px}input[type=checkbox]{width:19px;height:19px;accent-color:#087cb2}
.form{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:17px}label.field{display:block;font-size:13px;font-weight:600}.field input{display:block;margin-top:7px;width:100%;padding:11px 12px;border:1px solid #bfced5;border-radius:9px;font:inherit;font-weight:400}
button{border:0;border-radius:9px;padding:12px 18px;background:#087db3;color:white;font:inherit;font-weight:600;cursor:pointer}button.secondary{background:#e6eff3;color:#215268}button:disabled{opacity:.5;cursor:wait}.actions{display:flex;gap:12px;align-items:center;flex-wrap:wrap;margin-top:20px}
.note{color:#607985;font-size:13px}.message{font-size:13px;min-height:20px}.error{color:#b33f31}.topic{font-family:ui-monospace,monospace;overflow-wrap:anywhere}
.wifi-row{display:flex;justify-content:space-between;align-items:center;gap:8px 14px;flex-wrap:wrap;padding:10px 0;border-bottom:1px solid #e6edef}.wifi-row strong{overflow-wrap:anywhere}.wifi-actions{display:flex;gap:8px;flex-wrap:wrap}.wifi-actions button{padding:6px 10px;font-size:13px}
@media(max-width:700px){.grid,.form{grid-template-columns:1fr}main{padding:20px 12px}h1{font-size:23px}.card{padding:18px}}
</style></head><body><main>
<header><div><h1>ESP-receiver · Шлюз -  Приёмник</h1><p class="sub">Радиодатчики воды · Wemos D1 mini</p></div><div id="overall" class="pill">Подключение…</div></header>
<template id="water-alert-template"><div class="water-alert">
 <svg aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linejoin="round"><path d="M12 3 2 20h20L12 3Z"/><path d="M12 9v5m0 2v2"/></svg>
 <svg aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M12 2c-3 4-7 8-7 13a7 7 0 0 0 14 0c0-5-4-9-7-13Z"/></svg>
 <strong></strong>
</div></template>
<div class="grid">
 <section class="card"><div class="label">Wi-Fi</div><div id="wifi" class="value">—</div><div id="wifi-detail" class="detail">—</div></section>
 <section class="card"><div class="label">Радиоканал · D5</div><div id="radio" class="value">Лимит датчиков: 20 шт.</div></section>
 <section class="card"><div class="label">MQTT</div><div id="mqtt" class="value">—</div><div id="mqtt-detail" class="detail">—</div></section>
</div>
<section class="card"><h2>Датчики</h2><p id="sensors-empty" class="note">Ожидаем данные…</p><ul id="sensors" class="sensor-list"></ul></section>
<dialog id="sensor-dialog" aria-labelledby="sensor-dialog-title">
 <form id="sensor-form">
  <h2 id="sensor-dialog-title">Настройки датчика</h2>
  <label class="field">Имя в интерфейсе <input id="sensor-display-name" maxlength="36" placeholder="Например, Подвал" autocomplete="off"></label>
  <label class="field">Имя в MQTT <input id="sensor-name" maxlength="24" placeholder="Например, basement" autocomplete="off"></label>
  <label class="field">Текст оповещения <input id="sensor-alert-text" maxlength="52" placeholder="Обнаружена вода" autocomplete="off"></label>
  <label class="switch"><input id="sensor-mqtt" type="checkbox">Отправлять состояние в MQTT</label>
  <div class="actions"><button type="submit">Сохранить</button><button type="button" id="sensor-cancel" class="secondary">Отмена</button></div>
  <p id="sensor-message" class="message error" role="status"></p>
 </form>
</dialog>
<section class="card"><h2>Настройки MQTT</h2><form id="settings-form"><div class="form">
 <label class="switch"><input id="mqtt-enabled" type="checkbox">Отправлять события на MQTT-сервер</label><span></span>
 <label class="field">Адрес брокера<input id="mqtt-host" maxlength="64" placeholder="192.168.1.10" autocomplete="off"></label>
 <label class="field">Порт<input id="mqtt-port" type="number" min="1" max="65535" value="1883" required></label>
 <label class="field">Пользователь<input id="mqtt-user" maxlength="64" autocomplete="off"></label>
 <label class="field">Новый пароль<input id="mqtt-password" type="password" maxlength="128" placeholder="Пусто — оставить прежний" autocomplete="new-password"></label>
 <label class="switch"><input id="clear-password" type="checkbox">Удалить сохранённый пароль</label>
 </div><div class="actions"><button type="submit">Сохранить MQTT</button><span id="save-message" class="message" role="status"></span></div></form>
 <p class="note">Топик: <span id="topic" class="topic">—</span>/sensor/&lt;ID&gt;/state · Имя в поле <code>sensor_name</code></p>
</section>
<section class="card"><h2>Сети Wi-Fi</h2>
 <p id="wifi-limit" class="note"></p><ul id="wifi-networks" class="sensor-list"></ul>
 <form id="wifi-form"><div class="form">
  <label class="field">Имя сети (SSID)<input id="wifi-ssid" maxlength="32" required autocomplete="off"></label>
  <label class="field">Пароль Wi-Fi<input id="wifi-password" type="password" maxlength="64" autocomplete="new-password" placeholder="Пусто для открытой сети"></label>
 </div><div class="actions"><button type="submit">Сохранить сеть</button><span id="wifi-message" class="message" role="status"></span></div></form>
 <p class="note">Чтобы изменить пароль, сохраните то же имя сети с новым паролем. Сброс удаляет все сети и открывает портал <b>Wemos-Receiver</b> по адресу <b>192.168.4.1</b>.</p>
 <div class="actions"><button id="wifi-reset" class="secondary" type="button">Сбросить все сети Wi-Fi</button></div>
 <p id="device-detail" class="note">—</p></section>
</main><script>
const $=id=>document.getElementById(id);
function age(ms){if(ms<0)return 'не было';let s=Math.floor(ms/1000);if(s<60)return s+' с назад';let m=Math.floor(s/60);if(m<60)return m+' мин назад';return Math.floor(m/60)+' ч назад'}
async function api(path,options={}){const c=new AbortController();const timer=setTimeout(()=>c.abort(),6000);try{const r=await fetch(path,{cache:'no-store',signal:c.signal,...options});const type=r.headers.get('content-type')||'';const body=type.includes('json')?await r.json():await r.text();if(!r.ok)throw Error(body.error||body||'HTTP '+r.status);return body}finally{clearTimeout(timer)}}
async function post(path,data){return api(path,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data)})}
function text(id,value){$(id).textContent=value}
const sensorName=s=>s.display_name||'Датчик №'+s.id;
let editingSensorId;
function editSensor(s) {
 editingSensorId=s.id;
 text('sensor-dialog-title','Датчик №'+s.id);
 text('sensor-message','');
 $('sensor-name').value=s.name||'';
 $('sensor-display-name').value=s.display_name||'';
 $('sensor-alert-text').value=s.alert_text||'';
 $('sensor-mqtt').checked=s.enabled;
 $('sensor-dialog').showModal();
}
function sensorRow(s, storageReady) {
 const row=document.createElement('li');
 row.className='row';
 const name=document.createElement('div');
 name.className='sensor-title';
 name.textContent=sensorName(s);
 name.title='ID '+s.id;
 const metadata=document.createElement('div');
 metadata.className='sensor-meta';
 metadata.textContent='ID: '+s.id+' · Имя MQTT: '+(s.name||'sensor_'+s.id);
 name.append(metadata);
 const lastPacket=document.createElement('div');
 lastPacket.className='sensor-last';
 lastPacket.textContent='Последний пакет: '+age(s.age_ms);
 name.append(lastPacket);
 const status=document.createElement('div');
 status.className='sensor-status';
 const healthLabel = {
  waiting:'Ожидаем показания',
  radio_offline:'Не в сети',
  radio_unknown:'Связь неизвестна',
  no_reading:'Радио в сети · Нет свежих показаний',
  sensor_not_responding:'Радио в сети · Датчик DHT не отвечает',
  gateway_offline:'Связь со шлюзом потеряна'
 }[s.sensor_status];
 if(healthLabel) {
  status.textContent=healthLabel;
  if(!['waiting','radio_unknown'].includes(s.sensor_status)) status.classList.add('offline');
 } else if(s.online===true) {
  status.classList.add('online');
  status.textContent='В сети';
 } else if(s.legacy) {
  status.textContent='Связь неизвестна';
 } else {
  status.classList.add('offline');
  status.textContent='Не в сети';
 }
 status.title='Последний пакет: '+age(s.age_ms)+(s.legacy?' · Старый формат передаёт только при обнаружении воды':'');
 if(s.readings_fresh===true) status.title+=s.type==='climate'
  ? ' · '+(s.temperature_c??'—')+' °C, '+(s.humidity_percent??'—')+' %'
    : (s.water?' · Обнаружена вода':' · Сухо');
 const battery=document.createElement('span');
 const charge=s.battery_percent;
 const known=Number.isFinite(charge)&&charge>=0;
 battery.className='battery';
 if(!known) battery.classList.add('unknown');
 else if(charge<20) battery.classList.add('critical');
 else if(charge<30) battery.classList.add('low');
 battery.title=known ? 'Заряд около '+charge+'% · '+(s.battery_mv/1000).toFixed(2)+' В'+(s.online===true?'':' · последнее измерение') : 'Заряд неизвестен';
 const icon=document.createElement('span');
 icon.className='battery-case';
 icon.setAttribute('aria-hidden','true');
 const fill=document.createElement('span');
 fill.className='battery-fill';
 fill.style.setProperty('--charge',(known?Math.min(charge,100):0)+'%');
 icon.append(fill);
 battery.append(icon,document.createTextNode(known?charge+'%':'—'));
 const edit=document.createElement('button');
 edit.type='button';
 edit.className='icon-button';
 edit.title='Настройки датчика · '+(s.enabled?'MQTT разрешён':'MQTT выключен');
 edit.setAttribute('aria-label','Настройки '+sensorName(s));
 edit.id='sensor-edit-'+s.id;
 edit.disabled=!storageReady;
 edit.innerHTML='<svg aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m16 4 4 4M4 20l4.5-1 12-12a2.8 2.8 0 0 0-4-4l-12 12L4 20Z"/></svg>';
 edit.addEventListener('click',()=>editSensor(s));
 const indicators=document.createElement('div');
 indicators.className='sensor-indicators';
 indicators.append(status,battery);
 if(s.type==='climate') {
  const readings=document.createElement('span');
  readings.textContent=Number.isFinite(s.temperature_c)&&Number.isFinite(s.humidity_percent)
   ? (s.readings_fresh===false?'Последние: ':'')+s.temperature_c.toFixed(1)+' °C · '+s.humidity_percent.toFixed(1)+' %'
   : 'Показания недоступны';
  indicators.append(readings);
 } else if(s.readings_fresh===false && typeof s.water==='boolean') {
  const last=document.createElement('span');
  last.textContent='Последнее: '+(s.water?'вода':'сухо');
  indicators.append(last);
 }
 row.append(name,indicators,edit);
 if(s.type!=='climate'&&s.online===true&&s.water===true&&s.readings_fresh!==false) {
  const alert=$('water-alert-template').content.firstElementChild.cloneNode(true);
  alert.querySelector('strong').textContent=s.alert_text||'Обнаружена вода';
  row.append(alert);
 }
 return row;
}
$('sensor-cancel').addEventListener('click',()=>$('sensor-dialog').close());
$('sensor-form').addEventListener('submit',async event=>{
 event.preventDefault();
 const name=$('sensor-name').value.trim();
 const display_name=$('sensor-display-name').value.trim();
 const alert_text=$('sensor-alert-text').value.trim();
 if(!/^[A-Za-z0-9 _-]{0,24}$/.test(name)) {
  text('sensor-message','Введите имя латиницей.');
  return;
 }
 const encoder=new TextEncoder();
 if(encoder.encode(display_name).length>36||encoder.encode(alert_text).length>52) {
  text('sensor-message','Сократите имя в интерфейсе или текст оповещения. Помещается около 18 и 26 букв кириллицы соответственно.');
  return;
 }
 const button=event.currentTarget.querySelector('button[type="submit"]');
 button.disabled=true;
 try {
  await post('/api/sensor',{id:editingSensorId,name,display_name,alert_text,enabled:$('sensor-mqtt').checked});
  $('sensor-dialog').close();
  await refresh();
 } catch(error) {
  text('sensor-message',error.message);
 } finally {
  button.disabled=false;
 }
});
function render(data){
 $('overall').className='pill '+(data.wifi_connected?'ok':'bad');text('overall',data.wifi_connected?'Устройство в сети':'Нет Wi-Fi');
 text('wifi',data.wifi_connected?'Подключено':'Нет подключения');text('wifi-detail',(data.wifi_ssid||'Нет сети')+' · '+data.wifi_ip+(data.wifi_connected?' · '+data.wifi_rssi+' dBm':''));
 text('radio','Лимит датчиков: '+data.sensor_limit+' шт.');
 text('mqtt',!data.mqtt_enabled?'Выключен':data.mqtt_connected?'Подключён':'Нет связи');text('mqtt-detail','Отправлено: '+data.published_events+' · Ошибок: '+data.publish_failures+(data.mqtt_last_error?' · Код: '+data.mqtt_last_error:''));
 text('device-detail','Работа: '+Math.floor(data.uptime_ms/60000)+' мин · Свободная память: '+data.free_heap+' байт · Настройки: '+(data.storage_ready?'доступны':'ошибка памяти'));
 $('sensors-empty').hidden=data.sensors.length>0;
 text('sensors-empty','Пока нет датчиков.');
 const list=$('sensors');
 const focused=list.contains(document.activeElement)?document.activeElement.id:'';
 list.replaceChildren(...data.sensors.map(s=>sensorRow(s,data.storage_ready)));
 if(focused) $(focused)?.focus({preventScroll:true});
}
let lastStatus;
async function refresh(){
 try{
  lastStatus=await api('/api/status');
  render(lastStatus);
 }catch(e){
  if(lastStatus)render({...lastStatus,storage_ready:false,sensors:lastStatus.sensors.map(sensor=>({
   ...sensor,online:false,readings_fresh:false,sensor_status:'gateway_offline'
  }))});
  $('overall').className='pill bad';
  text('overall','Нет связи со шлюзом · 00');
  text('wifi','Нет данных');
  text('mqtt','Нет данных');
 }
}
async function loadSettings(){try{const s=await api('/api/settings');$('mqtt-enabled').checked=s.mqtt_enabled;$('mqtt-host').value=s.mqtt_host||'';$('mqtt-port').value=s.mqtt_port||1883;$('mqtt-user').value=s.mqtt_user||'';text('topic',s.mqtt_topic);$('mqtt-password').placeholder=s.mqtt_password_set?'Пароль сохранён · пусто — оставить':'Пароль не задан'}catch(e){text('save-message',e.message)}}
$('settings-form').addEventListener('submit',async e=>{e.preventDefault();const host=$('mqtt-host').value.trim(),port=Number($('mqtt-port').value),enabled=$('mqtt-enabled').checked;if(!Number.isInteger(port)||port<1||port>65535||(enabled&&!host)){text('save-message','Проверьте адрес и порт брокера');return}const body={mqtt_enabled:enabled,mqtt_host:host,mqtt_port:port,mqtt_user:$('mqtt-user').value};if($('clear-password').checked)body.mqtt_password='';else if($('mqtt-password').value)body.mqtt_password=$('mqtt-password').value;try{await post('/api/settings',body);$('mqtt-password').value='';$('clear-password').checked=false;text('save-message','Настройки сохранены');await loadSettings();await refresh()}catch(err){text('save-message',err.message)}});
function renderWifiNetworks(settings){
 text('wifi-limit',`Сохранено ${settings.networks.length} из ${settings.limit}. После трёх неудачных попыток шлюз ищет сохранённую сеть с самым сильным сигналом.`);
 const list=$('wifi-networks');list.replaceChildren();
 for(const network of settings.networks){
  const row=document.createElement('li');row.className='wifi-row';
  const label=document.createElement('div');const name=document.createElement('strong');name.textContent=network.ssid;label.append(name);
  const status=document.createElement('div');status.className='detail';status.textContent=[network.active?'Подключено':'',network.preferred?'Основная при запуске':''].filter(Boolean).join(' · ');label.append(status);row.append(label);
  const buttons=document.createElement('div');buttons.className='wifi-actions';
  for(const [action,title] of [['prefer','Сделать основной'],['remove','Удалить']]){
   if(action==='prefer'&&network.preferred||action==='remove'&&network.active)continue;
   const button=document.createElement('button');button.type='button';button.className='secondary';button.textContent=title;
   button.addEventListener('click',async()=>{button.disabled=true;try{renderWifiNetworks(await post('/api/wifi/networks',{action,ssid:network.ssid}));text('wifi-message','Настройки Wi-Fi сохранены')}catch(e){text('wifi-message',e.message)}finally{button.disabled=false}});
   buttons.append(button);
  }
  row.append(buttons);list.append(row);
 }
}
async function loadWifiNetworks(){try{renderWifiNetworks(await api('/api/wifi/networks'))}catch(e){text('wifi-message',e.message)}}
$('wifi-form').addEventListener('submit',async e=>{e.preventDefault();try{renderWifiNetworks(await post('/api/wifi/networks',{ssid:$('wifi-ssid').value,password:$('wifi-password').value}));e.target.reset();text('wifi-message','Сеть сохранена')}catch(err){text('wifi-message',err.message)}});
$('wifi-reset').addEventListener('click',async()=>{if(!confirm('Удалить все сохранённые сети Wi-Fi и открыть портал настройки?'))return;try{await api('/api/wifi/reset',{method:'POST'});text('wifi-message','Подключитесь к Wemos-Receiver и откройте 192.168.4.1')}catch(e){text('wifi-message',e.message)}});
loadSettings();loadWifiNetworks();refresh();setInterval(refresh,3000);
</script></body></html>)HTML";
