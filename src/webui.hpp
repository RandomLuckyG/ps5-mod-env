#pragma once

namespace ps5mod {

static const char kWebUIHtml[] = R"HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>PS5 Mod Env</title>
<style>
:root{--bg:#0f1117;--card:#181c26;--bd:#2a3040;--fg:#e6edf3;--mut:#8b949e;--acc:#3b82f6;--ok:#22c55e;--err:#ef4444}
*{box-sizing:border-box;font-family:system-ui,-apple-system,sans-serif}
body{margin:0;background:var(--bg);color:var(--fg);padding:16px}
h1{margin:0 0 12px;font-size:20px;display:flex;align-items:center;gap:10px}
.badge{font-size:12px;padding:2px 8px;border-radius:99px;background:#1e293b;color:#93c5fd}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(320px,1fr));gap:14px}
.card{background:var(--card);border:1px solid var(--bd);border-radius:10px;padding:14px}
.card h2{margin:0 0 10px;font-size:14px;color:#93c5fd;text-transform:uppercase;letter-spacing:.05em}
input,button,select,textarea{background:#0d1017;color:var(--fg);border:1px solid var(--bd);border-radius:6px;padding:7px 10px;font-size:13px}
button{cursor:pointer;background:var(--acc);border:none;font-weight:600}
button.sec{background:#263042}
button.danger{background:var(--err)}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:8px}
pre{background:#0b0e14;border:1px solid var(--bd);border-radius:6px;padding:10px;max-height:260px;overflow:auto;font-size:12px;margin:0;white-space:pre-wrap}
.drop{border:2px dashed var(--bd);border-radius:8px;padding:18px;text-align:center;color:var(--mut);cursor:pointer}
.drop.over{border-color:var(--acc);color:var(--fg)}
.kv{display:grid;grid-template-columns:110px 1fr;gap:4px 8px;font-size:13px}
.kv b{color:var(--mut)}
</style>
</head>
<body>
<h1>PS5 Mod Env <span class="badge" id="ver">v1.3.4 All-In-One</span></h1>
<div class="row">
  <button onclick="refreshAll()">Refresh</button>
  <button class="sec" onclick="runSelfTest()">Self-Test</button>
  <button class="sec" onclick="takeShot()">1-Click Live Screenshot</button>
  <span id="status" style="color:var(--mut);font-size:13px"></span>
</div>
<div class="grid">
  <div class="card">
    <h2>Active Game & Telemetry</h2>
    <div class="kv" id="snap"><b>Status</b><span>Connecting...</span></div>
  </div>
  <div class="card">
    <h2>Drag & Drop SPRX / Patch Upload</h2>
    <div class="drop" id="drop">Drop .sprx / .prx / .json / .xml here or click to select</div>
    <input type="file" id="fileIn" style="display:none"/>
    <div class="row" style="margin-top:8px">
      <input id="sprxPath" placeholder="/data/mods/my_mod.sprx" style="flex:1"/>
      <button onclick="injectSprx()">Inject SPRX</button>
    </div>
  </div>
  <div class="card">
    <h2>Active Patches, Freezes & VFS</h2>
    <div class="row">
      <button class="danger" onclick="api('/patch/rollback_all','POST',{}).then(refreshAll)">Rollback All Patches</button>
      <button class="sec" onclick="api('/mem/freeze/clear','POST',{}).then(refreshAll)">Clear Freezes</button>
    </div>
    <pre id="stateBox">{}</pre>
  </div>
  <div class="card">
    <h2>Live Screenshot Bridge</h2>
    <div class="row">
      <button onclick="refreshShot(true)">Capture Live</button>
      <button class="sec" onclick="refreshShot(false)">Latest</button>
      <button class="sec" id="autoShotBtn" onclick="toggleAutoShot()">Auto (2s)</button>
    </div>
    <img id="shotImg" style="width:100%;border-radius:6px;border:1px solid var(--bd);display:none;margin-top:6px" alt="PS5 Screen"/>
  </div>
  <div class="card">
    <h2>Value & AOB Scanner</h2>
    <div class="row">
      <select id="sType"><option value="u32">u32</option><option value="i32">i32</option><option value="f32">f32</option><option value="u64">u64</option><option value="aob">AOB</option></select>
      <input id="sVal" placeholder="Value or AOB (e.g. 100 or 48 8B ?? 05)" style="flex:1"/>
    </div>
    <div class="row">
      <button onclick="doScan('exact')">Scan</button>
      <button class="sec" onclick="doScan('changed')">Changed</button>
      <button class="sec" onclick="doScan('increased')">Inc</button>
      <button class="sec" onclick="doScan('decreased')">Dec</button>
      <button class="sec" onclick="api('/scan/reset','POST',{}).then(()=>$('scanOut').textContent='Reset')">Reset</button>
    </div>
    <pre id="scanOut">Ready</pre>
  </div>
  <div class="card">
    <h2>Live Memory Watch, Freeze & Struct Dissect</h2>
    <div class="row">
      <input id="wAddr" placeholder="0x... (VA or RVA)" style="flex:1"/>
      <label style="font-size:12px"><input type="checkbox" id="wRva" checked/> RVA</label>
      <button onclick="toggleWatch()" id="wBtn">Watch</button>
      <button class="sec" onclick="dissectNow(false)">Dissect</button>
      <button class="sec" onclick="dissectNow(true)">Diff</button>
      <button class="sec" onclick="freezeNow()">Freeze</button>
    </div>
    <pre id="watchOut">Idle</pre>
  </div>
  <div class="card">
    <h2>Console Control, Apps & PKG Installer</h2>
    <div class="row">
      <select id="appSel" style="flex:1"></select>
      <button onclick="launchSel()">Launch</button>
      <button class="danger" onclick="api('/console/kill','POST',{}).then(refreshAll)">Close Game</button>
    </div>
    <div class="row">
      <input id="pkgPath" placeholder="/data/pkg/game.pkg or /mnt/usb0/app.pkg" style="flex:1"/>
      <button class="sec" onclick="api('/pkg/install','POST',{path:$('pkgPath').value.trim()})">Install PKG</button>
    </div>
    <div class="row">
      <button class="sec" onclick="api('/debug/threads').then(r=>$('watchOut').textContent=JSON.stringify(r.data,null,2))">Threads</button>
      <button class="sec" onclick="api('/debug/backtrace').then(r=>$('watchOut').textContent=JSON.stringify(r.data,null,2))">Backtrace</button>
      <button class="sec" onclick="api('/proc/files').then(r=>$('watchOut').textContent=JSON.stringify(r.data,null,2))">Open Files</button>
      <button class="sec" onclick="api('/console/storage').then(r=>$('watchOut').textContent=JSON.stringify(r.data,null,2))">Storage</button>
    </div>
  </div>
  <div class="card">
    <h2>Virtual DualSense Controller</h2>
    <div class="row">
      <button onclick="api('/pad/open','POST',{}).then(r=>$('status').textContent='VPad: '+(r.data&&r.data.detail||r.code))">Connect Pad</button>
      <button class="sec" onclick="api('/pad/close','POST',{}).then(()=>$('status').textContent='VPad closed')">Disconnect</button>
      <button class="sec" onclick="api('/pad/status').then(r=>$('watchOut').textContent=JSON.stringify(r.data,null,2))">Status</button>
    </div>
    <div class="row">
      <button class="sec" onclick="padBtn(16)">Up</button>
      <button class="sec" onclick="padBtn(64)">Down</button>
      <button class="sec" onclick="padBtn(128)">Left</button>
      <button class="sec" onclick="padBtn(32)">Right</button>
      <button onclick="padBtn(16384)">Cross</button>
      <button class="sec" onclick="padBtn(8192)">Circle</button>
      <button class="sec" onclick="padBtn(32768)">Square</button>
      <button class="sec" onclick="padBtn(4096)">Triangle</button>
      <button class="sec" onclick="padBtn(1024)">L1</button>
      <button class="sec" onclick="padBtn(2048)">R1</button>
      <button class="sec" onclick="padBtn(8)">Options</button>
      <button class="danger" onclick="padBtn(65536)">PS Button</button>
    </div>
  </div>
  <div class="card">
    <h2>Live Logs (klog / shrsv / daemon / sprx)</h2>
    <div class="row">
      <select id="logSrc"><option value="all">all</option><option value="klog">klog</option><option value="daemon">daemon</option><option value="sprx">sprx</option></select>
      <input id="logRx" placeholder="regex filter" style="flex:1"/>
      <button class="sec" onclick="loadLogs()">Filter</button>
    </div>
    <pre id="logs"></pre>
  </div>
</div>
<script>
const $=id=>document.getElementById(id);
let apiKey=localStorage.getItem('ps5key')||'';
async function api(path,method='GET',body=null,raw=false,retried=false){
  const h={'X-API-Key':apiKey};
  if(body&&!raw)h['Content-Type']='application/json';
  const r=await fetch(path,{method,headers:h,body:body?(raw?body:JSON.stringify(body)):null});
  if(r.status===401&&!retried){
    const k=prompt('6-digit PIN (PS5 startup notification or /data/ps5_mod_env/config.json):','');
    if(k){apiKey=k.trim();localStorage.setItem('ps5key',apiKey);return api(path,method,body,raw,true);}
  }
  const j=await r.json();
  if(!j.ok)$('status').textContent=j.code+': '+j.hint;
  else $('status').textContent='OK';
  return j;
}
async function refreshAll(){
  const s=await api('/ai/snapshot');
  if(!s.ok)return;
  const d=s.data,g=d.game||{},p=d.perf||{};
  $('snap').innerHTML=
    `<b>Title ID</b><span>${g.title_id||'None'} (${g.app_ver||'-'})</span>`+
    `<b>PID / Base</b><span>${g.pid||'-'} / ${g.image_base||'-'}</span>`+
    `<b>SoC / CPU</b><span>${p.soc_temp_c||0}°C / ${p.cpu_temp_c||0}°C (${p.cpu_freq_mhz||0} MHz)</span>`+
    `<b>RAM (RSS)</b><span>${((p.game_rss_bytes||0)/1048576).toFixed(1)} MiB</span>`;
  $('stateBox').textContent=JSON.stringify({modules:d.modules,patches:d.patches,freezes:d.freezes,vfs:d.vfs},null,2);
  loadLogs();
}
async function loadLogs(){
  const q=`/logs?source=${encodeURIComponent($('logSrc').value)}&filter=${encodeURIComponent($('logRx').value)}&tail=40`;
  const r=await api(q);
  if(r.ok)$('logs').textContent=(r.data.entries||[]).map(e=>`[${e.id}][${e.source}] ${e.msg}${e.repeat>1?' (x'+e.repeat+')':''}`).join('\n');
}
async function runSelfTest(){
  const r=await api('/selftest/run','POST',{});
  $('stateBox').textContent=JSON.stringify(r.data,null,2);
}
async function takeShot(){
  refreshShot(true);
}
function refreshShot(trig){
  $('status').textContent=trig?'Capturing live screen...':'Loading latest capture...';
  const img=$('shotImg');
  img.onload=()=>{$('status').textContent='Screenshot updated';img.style.display='block';};
  img.onerror=()=>{$('status').textContent='No screenshot available yet';};
  img.src='/capture/live?trigger='+(trig?1:0)+'&key='+encodeURIComponent(apiKey)+'&t='+Date.now();
}
let watchTimer=null;
function toggleWatch(){
  if(watchTimer){clearInterval(watchTimer);watchTimer=null;$('wBtn').textContent='Watch';return;}
  $('wBtn').textContent='Stop';
  const tick=async()=>{
    const r=await api('/mem/read','POST',{addr:$('wAddr').value.trim(),is_rva:$('wRva').checked,len:8});
    if(!r.ok)return;
    const h=r.data.hex||'';
    const b=new Uint8Array((h.match(/../g)||[]).map(x=>parseInt(x,16)));
    const dv=new DataView(b.buffer);
    const i32=b.length>=4?dv.getInt32(0,true):0;
    const f32=b.length>=4?dv.getFloat32(0,true).toFixed(4):'0';
    $('watchOut').textContent=`addr=${r.data.addr}\nhex=${h}\ni32=${i32}  f32=${f32}`;
  };
  tick();
  watchTimer=setInterval(tick,250);
}
async function dissectNow(diff){
  const r=await api('/mem/dissect','POST',{addr:$('wAddr').value.trim(),is_rva:$('wRva').checked,size:256,diff_prev:diff});
  if(r.ok)$('watchOut').textContent=JSON.stringify(r.data,null,2);
}
async function freezeNow(){
  const hex=prompt('Hex bytes to freeze (e.g. e7030000 for 999):','e7030000');
  if(!hex)return;
  const r=await api('/mem/freeze','POST',{addr:$('wAddr').value.trim(),is_rva:$('wRva').checked,hex});
  if(r.ok)refreshAll();
}
let autoShotTimer=null;
function toggleAutoShot(){
  if(autoShotTimer){clearInterval(autoShotTimer);autoShotTimer=null;$('autoShotBtn').textContent='Auto (2s)';return;}
  $('autoShotBtn').textContent='Stop Auto';
  refreshShot(true);
  autoShotTimer=setInterval(()=>refreshShot(true),2000);
}
async function doScan(mode){
  const t=$('sType').value,v=$('sVal').value.trim();
  const r=(t==='aob')
    ?await api('/scan/aob','POST',{pattern:v,max_results:32})
    :await api('/scan/value','POST',{mode,type:t,value:v,max_results:64});
  if(r.ok)$('scanOut').textContent=JSON.stringify(r.data,null,2);
}
async function injectSprx(){
  const r=await api('/sprx/inject','POST',{path:$('sprxPath').value.trim()});
  if(r.ok)refreshAll();
}
const drop=$('drop'),fin=$('fileIn');
drop.onclick=()=>fin.click();
drop.ondragover=e=>{e.preventDefault();drop.classList.add('over')};
drop.ondragleave=()=>drop.classList.remove('over');
drop.ondrop=e=>{e.preventDefault();drop.classList.remove('over');if(e.dataTransfer.files[0])uploadFile(e.dataTransfer.files[0])};
fin.onchange=()=>{if(fin.files[0])uploadFile(fin.files[0])};
async function uploadFile(f){
  const dest='/data/ps5_mod_env/uploads/'+f.name;
  const buf=await f.arrayBuffer();
  const r=await api('/fs?path='+encodeURIComponent(dest),'PUT',buf,true);
  if(r.ok){$('sprxPath').value=dest;$('status').textContent='Uploaded '+dest;}
}
async function loadApps(){
  const r=await api('/apps/list');
  if(!r.ok)return;
  $('appSel').innerHTML=(r.data.apps||[]).map(a=>`<option value="${a.title_id}">${a.name} (${a.title_id})</option>`).join('');
}
function launchSel(){const tid=$('appSel').value;if(tid)api('/console/launch','POST',{title_id:tid});}
function padBtn(mask){api('/pad/inject','POST',{buttons:mask,hold_ms:120});}
loadApps();
refreshAll();
</script>
</body>
</html>)HTML";

} // namespace ps5mod
