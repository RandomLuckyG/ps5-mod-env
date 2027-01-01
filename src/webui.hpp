#pragma once

namespace ps5mod {

static const char kWebUIHtml[] = R"HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>PS5 Mod Env</title>
<style>
:root{--bg:#0b0d12;--side:#10131b;--card:#151926;--in:#0d1018;--bd:#242b3d;--fg:#e8ecf4;--mut:#8a93a8;--acc:#4f7cff;--acc2:#7c5cff;--ok:#2fd27a;--err:#ff5d6c;--warn:#ffb547}
*{box-sizing:border-box;margin:0;padding:0;font-family:system-ui,-apple-system,"Segoe UI",sans-serif}
[hidden]{display:none!important}
body{background:var(--bg);color:var(--fg);font-size:14px;display:flex;min-height:100vh}
nav{width:200px;background:var(--side);border-right:1px solid var(--bd);padding:18px 12px;display:flex;flex-direction:column;gap:4px;position:sticky;top:0;height:100vh;flex-shrink:0}
.logo{font-weight:700;font-size:17px;padding:0 10px 16px}
.logo span{background:linear-gradient(90deg,var(--acc),var(--acc2));-webkit-background-clip:text;background-clip:text;color:transparent}
nav a{color:var(--mut);text-decoration:none;padding:10px 12px;border-radius:8px;font-weight:500}
nav a:hover{background:#181d2b;color:var(--fg)}
nav a.on{background:linear-gradient(90deg,var(--acc),var(--acc2));color:#fff}
.ver{margin-top:auto;color:var(--mut);font-size:12px;padding:0 10px}
main{flex:1;padding:22px;min-width:0;max-width:1100px;margin:0 auto}
.top{display:flex;align-items:center;gap:12px;background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:14px 18px;margin-bottom:18px;flex-wrap:wrap}
.dot{width:10px;height:10px;border-radius:50%;background:var(--mut);flex-shrink:0}
.dot.ok{background:var(--ok);box-shadow:0 0 10px var(--ok)}
.dot.warn{background:var(--warn)}
.dot.err{background:var(--err)}
.top h1{font-size:17px}
.top small{color:var(--mut);display:block;margin-top:2px}
.grow{flex:1}
section{display:none}
section.on{display:block}
.card{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:18px;margin-bottom:16px}
.card h2{font-size:15px;margin-bottom:4px}
.hint{color:var(--mut);font-size:13px;line-height:1.5}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-top:12px}
input,select,button{font-size:14px;border-radius:8px;border:1px solid var(--bd);background:var(--in);color:var(--fg);padding:9px 12px}
input:focus,select:focus{outline:2px solid var(--acc);border-color:transparent}
input,select{min-width:0}
button{cursor:pointer;background:#222a3f;border-color:transparent;font-weight:600}
button:hover{filter:brightness(1.2)}
button:disabled{opacity:.4;cursor:default}
button.pri{background:linear-gradient(90deg,var(--acc),var(--acc2))}
button.bad{background:#3a1d27;color:#ff8b96}
button.sm{padding:5px 10px;font-size:12px}
.stats{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:12px;margin-bottom:16px}
.stat{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:14px}
.stat small{color:var(--mut)}
.stat b{display:block;font-size:20px;margin-top:4px;word-break:break-all}
table{width:100%;border-collapse:collapse;margin-top:10px;font-size:13px}
th,td{text-align:left;padding:8px;border-bottom:1px solid var(--bd)}
th{color:var(--mut);font-weight:500}
td.mono,pre{font-family:ui-monospace,Consolas,monospace}
td.act{text-align:right;white-space:nowrap}
.scroll{overflow-x:auto}
pre{background:var(--in);border:1px solid var(--bd);border-radius:8px;padding:12px;max-height:380px;overflow:auto;font-size:12px;white-space:pre-wrap;word-break:break-all;margin-top:12px}
.empty{color:var(--mut);padding:12px 0 0}
img.shot{width:100%;border-radius:8px;margin-top:12px;display:none}
.drop{border:2px dashed var(--bd);border-radius:10px;padding:26px;text-align:center;color:var(--mut);cursor:pointer;margin-top:12px}
.drop.over{border-color:var(--acc);color:var(--fg)}
#toast{position:fixed;right:18px;bottom:18px;display:flex;flex-direction:column;gap:8px;z-index:20;max-width:380px}
#toast div{background:var(--card);border:1px solid var(--bd);border-left:4px solid var(--ok);border-radius:8px;padding:11px 14px}
#toast div.err{border-left-color:var(--err)}
#lock{position:fixed;inset:0;background:var(--bg);display:none;align-items:center;justify-content:center;z-index:30}
#lock form{background:var(--card);border:1px solid var(--bd);border-radius:16px;padding:32px;text-align:center;width:320px}
#pin{font-size:26px;letter-spacing:.35em;text-align:center;width:100%;margin:16px 0 12px}
@media(max-width:720px){body{display:block}nav{width:100%;height:auto;flex-direction:row;overflow-x:auto;padding:8px;z-index:5}nav a{white-space:nowrap}.logo,.ver{display:none}main{padding:12px}}
</style>
</head>
<body>
<div id="lock"><form id="pinForm">
  <h2>PS5 Mod Env</h2>
  <p class="hint" style="margin-top:8px">Enter the 6-digit PIN shown in the notification on your PS5</p>
  <input id="pin" inputmode="numeric" maxlength="6" autocomplete="off"/>
  <button class="pri" style="width:100%">Connect</button>
  <p id="pinErr" style="color:var(--err);margin-top:10px"></p>
</form></div>

<nav>
  <div class="logo">PS5 <span>Mod Env</span></div>
  <a href="#home">Home</a>
  <a href="#scan">Scanner</a>
  <a href="#memory">Memory</a>
  <a href="#mods">Patches &amp; Plugins</a>
  <a href="#console">Console</a>
  <a href="#logs">Logs</a>
  <div class="ver" id="ver"></div>
</nav>

<main>
  <div class="top">
    <span class="dot" id="dot"></span>
    <div><h1 id="gTitle">Connecting...</h1><small id="gSub"></small></div>
    <span class="grow"></span>
    <button data-game onclick="game('suspend')">Pause</button>
    <button data-game onclick="game('resume')">Resume</button>
    <button data-game class="bad" onclick="game('kill')">Close game</button>
  </div>

  <section id="home">
    <div class="stats">
      <div class="stat"><small>SoC temperature</small><b id="tSoc">-</b></div>
      <div class="stat"><small>CPU temperature</small><b id="tCpu">-</b></div>
      <div class="stat"><small>Game memory</small><b id="tRam">-</b></div>
      <div class="stat"><small>Image base</small><b id="tBase">-</b></div>
    </div>
    <div class="card">
      <h2>Start a game</h2>
      <p class="hint">Pick one of the installed apps.</p>
      <div class="row"><select id="appSel" class="grow"></select><button class="pri" onclick="launch()">Launch</button></div>
    </div>
    <div class="card">
      <h2>Screenshot</h2>
      <p class="hint">"Take screenshot" presses Create on the virtual controller and shows the new picture. "Load latest" only shows the newest one already saved on the PS5.</p>
      <div class="row"><button class="pri" onclick="takeShot()">Take screenshot</button><button onclick="shot()">Load latest</button></div>
      <img class="shot" id="shotImg" alt="PS5 screenshot"/>
    </div>
    <div class="card">
      <h2>Health check</h2>
      <p class="hint">Runs the daemon's own self-test.</p>
      <div class="row"><button onclick="selfTest()">Run self-test</button></div>
      <pre id="testOut" hidden></pre>
    </div>
  </section>

  <section id="scan">
    <div class="card">
      <h2>Find a value</h2>
      <p class="hint">1. Type the number you see in the game and press <b>First scan</b>. 2. Change it in the game. 3. Type the new number and press <b>Next scan</b>. Repeat until only a few addresses are left.</p>
      <p class="hint" style="color:var(--warn);margin-top:6px">The game's direct memory is skipped on purpose (reading it can hang the console). In many games that is where most values live, so a value may not show up.</p>
      <div class="row">
        <select id="sType"><option value="u32">Whole number (u32)</option><option value="i32">Signed (i32)</option><option value="f32">Decimal (f32)</option><option value="u64">Big number (u64)</option></select>
        <input id="sVal" class="grow" placeholder="Value, for example 1500"/>
      </div>
      <div class="row">
        <button class="pri" onclick="scan('new_exact')">First scan</button>
        <button onclick="scan('exact')">Next scan</button>
        <button onclick="scan('changed')">Changed</button>
        <button onclick="scan('unchanged')">Unchanged</button>
        <button onclick="scan('increased')">Increased</button>
        <button onclick="scan('decreased')">Decreased</button>
        <button class="bad" onclick="scanReset()">Reset</button>
      </div>
      <p class="hint" id="sInfo" style="margin-top:12px"></p>
      <div class="scroll" id="sRes"></div>
    </div>
    <div class="card">
      <h2>Find a byte pattern (AOB)</h2>
      <p class="hint">Use ?? for bytes that can be anything.</p>
      <div class="row"><input id="aob" class="grow" placeholder="48 8B ?? 05"/><button class="pri" onclick="aobScan()">Search</button></div>
      <div class="scroll" id="aobRes"></div>
    </div>
  </section>

  <section id="memory">
    <div class="card">
      <h2>Memory viewer</h2>
      <p class="hint">Type an address, or an offset from the game's image base.</p>
      <div class="row">
        <input id="mAddr" class="grow" placeholder="0x..."/>
        <label><input type="checkbox" id="mRva"/> offset (RVA)</label>
        <button class="pri" onclick="view()">View</button>
        <button id="liveBtn" onclick="live()">Live</button>
      </div>
      <pre id="mOut">Nothing loaded yet.</pre>
      <div class="row"><button onclick="dissect(false)">Dissect structure</button><button onclick="dissect(true)">What changed?</button></div>
      <pre id="dOut" hidden></pre>
    </div>
    <div class="card">
      <h2>Write bytes</h2>
      <p class="hint">Writes to the address above.</p>
      <div class="row"><input id="wHex" class="grow" placeholder="Hex bytes, for example 90 90"/><button class="pri" onclick="writeHex()">Write</button><button onclick="freezeHex()">Freeze</button></div>
    </div>
  </section>

  <section id="mods">
    <div class="card">
      <h2>Active patches and freezes</h2>
      <div class="scroll" id="active"></div>
      <div class="row"><button class="bad" onclick="rollbackAll()">Undo all patches</button><button class="bad" onclick="unfreezeAll()">Remove all freezes</button></div>
    </div>
    <div class="card">
      <h2>New patch</h2>
      <p class="hint">Test reverts by itself after 5 seconds. The patch is refused if the original bytes don't match.</p>
      <div class="row"><input id="pAddr" class="grow" placeholder="Offset (RVA), 0x..."/><input id="pOrig" placeholder="Original bytes"/><input id="pNew" placeholder="New bytes"/></div>
      <div class="row"><button onclick="patch('probe')">Test 5s</button><button class="pri" onclick="patch('apply')">Apply</button><button onclick="xmlList()">XML patches for this game</button></div>
    </div>
    <div class="card" id="xmlCard" hidden>
      <h2>XML patches</h2>
      <p class="hint">Tick the patches you want. Some are alternatives (for example 60 FPS and 40 FPS): pick one. Ticked patches are remembered for next time.</p>
      <div class="scroll" id="xmlList"></div>
      <div class="row"><button class="pri" onclick="xmlApply()">Apply ticked patches</button></div>
    </div>
    <div class="card">
      <h2>Mod packages</h2>
      <p class="hint">Packages are folders in /data/mods with a mod.json. Enabling checks for conflicts and can be undone completely with Disable. Plugins are not injected automatically.</p>
      <div class="scroll" id="pkgList"></div>
      <div class="row"><button onclick="loadPkgs()">Refresh</button><button onclick="pkgRecover()">Repair interrupted install</button></div>
    </div>
    <div class="card">
      <h2>File redirects (VFS)</h2>
      <p class="hint">Makes the game open another file instead of one of its own, for the enabled mod packages. Off unless config.json has "vfs_apply": true. Only files the game has not opened yet are affected, so start the game after enabling the package.</p>
      <div id="vfsState" class="empty">Loading...</div>
      <div class="row"><button onclick="loadVfs()">Refresh</button><button class="pri" id="vfsApplyBtn" onclick="vfsApply()">Apply now</button><button class="bad" id="vfsOffBtn" onclick="vfsOff()">Remove the hook</button></div>
    </div>
    <div class="card">
      <h2>Plugin hooks</h2>
      <p class="hint">Hooks that a plugin asked the daemon for (a function that returns a fixed value). Off unless config.json has "plugin_hooks": true. They are removed when the game closes.</p>
      <div id="phState" class="empty">Loading...</div>
      <div class="row"><button onclick="loadPlugHooks()">Refresh</button><button class="bad" id="phClearBtn" onclick="plugHooksClear()">Remove all plugin hooks</button></div>
    </div>
    <div class="card">
      <h2>Plugins and files</h2>
      <div class="drop" id="drop">Drop a .sprx, .prx, .elf, .json or .xml file here, or click to choose</div>
      <input type="file" id="fileIn" hidden/>
      <div class="row"><input id="sprxPath" class="grow" placeholder="/data/mods/my_mod.sprx"/><button class="pri" onclick="inject()">Inject into game</button><button onclick="sendPayload()">Send as payload</button></div>
      <div class="scroll" id="modList"></div>
    </div>
  </section>

  <section id="console">
    <div class="card">
      <h2>Virtual controller</h2>
      <p class="hint">A virtual DualSense the console treats like a real one. Opening it may flash the "who is using this controller" screen for a moment; it answers by itself.</p>
      <div class="row"><span id="padState" class="grow">Closed</span><button class="pri" onclick="padOpen()">Open</button><button onclick="padClose()">Close</button></div>
      <div class="row" id="padKeys">
        <button class="sm" onclick="padKey(0x10)">&#8593;</button><button class="sm" onclick="padKey(0x40)">&#8595;</button><button class="sm" onclick="padKey(0x80)">&#8592;</button><button class="sm" onclick="padKey(0x20)">&#8594;</button>
        <button class="sm" onclick="padKey(0x4000)">&#10005;</button><button class="sm" onclick="padKey(0x2000)">&#9675;</button><button class="sm" onclick="padKey(0x8000)">&#9633;</button><button class="sm" onclick="padKey(0x1000)">&#9651;</button>
        <button class="sm" onclick="padKey(0x400)">L1</button><button class="sm" onclick="padKey(0x800)">R1</button><button class="sm" onclick="padKey(0x8)">Options</button><button class="sm" onclick="padKey(0x1,1200)">Create</button>
      </div>
    </div>
    <div class="card">
      <h2>Save data</h2>
      <p class="hint">For the running game. A restore overwrites the current save.</p>
      <div class="row"><button class="pri" onclick="backup()">Back up now</button><select id="snapSel" class="grow"></select><button onclick="restore()">Restore selected</button></div>
    </div>
    <div class="card">
      <h2>Install a package</h2>
      <div class="row"><input id="pkgPath" class="grow" placeholder="/data/pkg/game.pkg or /mnt/usb0/app.pkg"/><button class="pri" onclick="installPkg()">Install</button></div>
    </div>
    <div class="card">
      <h2>Message on the TV</h2>
      <div class="row"><input id="msg" class="grow" placeholder="Hello from my PC"/><button onclick="notify()">Show</button></div>
    </div>
    <div class="card">
      <h2>Storage</h2>
      <div class="scroll" id="storage"></div>
    </div>
    <div class="card">
      <h2>Power</h2>
      <p class="hint">After either one you need to run your jailbreak again.</p>
      <div class="row"><button class="bad" onclick="power('reboot')">Restart PS5</button><button class="bad" onclick="power('shutdown')">Turn off PS5</button></div>
    </div>
  </section>

  <section id="logs">
    <div class="card">
      <h2>Firmware check</h2>
      <p class="hint">Quick self-check that runs on the console (about 10 seconds). Start a game first to include the game tests. The same text is saved to /data/ps5_mod_env/firmware_check.txt.</p>
      <div class="row"><button onclick="fwRun()">Run check</button><button onclick="fwLoad()">Show last report</button></div>
      <pre id="fwBox" class="empty">Not run yet.</pre>
    </div>
    <div class="card">
      <h2>Last crash report</h2>
      <p class="hint">Read from the kernel's own crash dump when a game dies: signal, fault address, registers and the module that holds the address.</p>
      <div id="crashBox" class="empty">Loading...</div>
      <div class="row"><button onclick="loadCrash()">Refresh</button></div>
    </div>
    <div class="card">
      <h2>Live logs</h2>
      <div class="row">
        <select id="lSrc"><option value="all">All sources</option><option value="klog">Kernel</option><option value="daemon">Mod Env</option><option value="sprx">Plugins</option></select>
        <input id="lRx" class="grow" placeholder="Filter text or regex"/>
        <label><input type="checkbox" id="lAuto" checked/> auto refresh</label>
      </div>
      <pre id="logOut"></pre>
    </div>
  </section>
</main>
<div id="toast"></div>

<script>
const $=id=>document.getElementById(id);
const esc=s=>String(s).replace(/[&<>"']/g,c=>'&#'+c.charCodeAt(0)+';');
const MAX_SCAN=500000;
let apiKey=localStorage.getItem('ps5key')||'',G=null,scanType='u32',liveTimer=null,busy=false,started=false,apps={};

function toast(text,bad){const d=document.createElement('div');d.textContent=text;if(bad)d.className='err';$('toast').appendChild(d);setTimeout(()=>d.remove(),bad?6000:3000)}
function lock(msg){$('lock').style.display='flex';$('pinErr').textContent=msg||'';$('pin').focus()}
async function api(path,body,method,quiet){
  const o={method:method||(body!==undefined?'POST':'GET'),headers:{'X-API-Key':apiKey}};
  if(body instanceof ArrayBuffer)o.body=body;
  else if(body!==undefined){o.body=JSON.stringify(body);o.headers['Content-Type']='application/json'}
  try{
    const r=await fetch(path,o);
    if(r.status===401){lock(apiKey?'Wrong PIN. Five wrong tries lock access for a minute.':'');return{ok:false,data:{}}}
    const j=await r.json();
    if(!j.ok&&!quiet)toast(j.hint||j.code,true);
    return j;
  }catch(e){if(!quiet)toast('The PS5 did not answer',true);return{ok:false,data:{},offline:true}}
}
$('pinForm').onsubmit=async e=>{
  e.preventDefault();apiKey=$('pin').value.trim();
  const r=await api('/apps/list',undefined,'GET',true);
  if(r.ok){localStorage.setItem('ps5key',apiKey);$('lock').style.display='none';start()}
};

function tabs(){
  const t=(location.hash||'#home').slice(1);
  document.querySelectorAll('section').forEach(s=>s.classList.toggle('on',s.id===t));
  document.querySelectorAll('nav a').forEach(a=>a.classList.toggle('on',a.hash==='#'+t));
  if(t==='mods'){loadActive();loadPkgs();loadVfs();loadPlugHooks()}
  if(t==='console'){loadSaves();loadStorage()}
  if(t==='logs'){loadCrash();loadLogs()}
}
window.onhashchange=tabs;

const gameName=id=>apps[id]||id;
async function refresh(){
  const r=await api('/ai/snapshot',undefined,'GET',true);
  if(!r.ok){$('dot').className='dot err';$('gTitle').textContent='Not connected';$('gSub').textContent=r.offline?'The PS5 is not answering':'';return}
  const d=r.data,p=d.perf||{},was=G&&G.title_id;
  G=d.game&&d.game.title_id?d.game:null;
  $('dot').className='dot '+(G?'ok':'warn');
  $('gTitle').textContent=G?gameName(G.title_id):'No game running';
  $('gSub').textContent=G?G.title_id+'  |  version '+(G.app_ver||'?')+'  |  process '+G.pid:'Start a game to scan and patch it';
  document.querySelectorAll('[data-game]').forEach(b=>b.disabled=!G);
  $('ver').textContent='v'+d.version;
  $('tSoc').textContent=(p.soc_temp_c||0)+'°C';
  $('tCpu').textContent=(p.cpu_temp_c||0)+'°C';
  $('tRam').textContent=G?((p.game_rss_bytes||0)/1048576).toFixed(0)+' MB':'-';
  $('tBase').textContent=G?G.image_base:'-';
  if(was!==(G&&G.title_id))tabs();
}
async function loadApps(){
  const r=await api('/apps/list');if(!r.ok)return;
  const list=(r.data.apps||[]).sort((a,b)=>a.name.localeCompare(b.name));
  apps={};list.forEach(a=>apps[a.title_id]=a.name);
  $('appSel').innerHTML=list.map(a=>`<option value="${esc(a.title_id)}">${esc(a.name)} (${esc(a.title_id)})</option>`).join('');
}
async function launch(){const r=await api('/console/launch',{title_id:$('appSel').value});if(r.ok){toast('Starting the game');setTimeout(refresh,4000)}}
async function game(op){
  if(op==='kill'&&!confirm('Close the running game? Unsaved progress is lost.'))return;
  const r=await api('/console/'+op,{});if(r.ok){toast('Done');setTimeout(refresh,1500)}
}
function shot(){
  const i=$('shotImg');
  i.onload=()=>i.style.display='block';
  i.onerror=()=>toast('No screenshot found on the PS5',true);
  i.src='/capture/live?trigger=0&key='+encodeURIComponent(apiKey)+'&t='+Date.now();
}
async function selfTest(){
  const r=await api('/selftest/run',{});if(!r.ok)return;
  $('testOut').hidden=false;$('testOut').textContent=JSON.stringify(r.data,null,2);
}

function encodeValue(type,text){
  const b=new DataView(new ArrayBuffer(type==='u64'?8:4));
  if(type==='u64')b.setBigUint64(0,BigInt(text),true);
  else if(type==='f32')b.setFloat32(0,Number(text),true);
  else b.setUint32(0,Number(text)>>>0,true);
  return [...new Uint8Array(b.buffer)].map(x=>x.toString(16).padStart(2,'0')).join('');
}
function decodeValue(type,hex){
  const u=new Uint8Array((hex.match(/../g)||[]).map(x=>parseInt(x,16))),b=new DataView(u.buffer);
  if(type==='u64')return String(b.getBigUint64(0,true));
  if(type==='f32')return String(+b.getFloat32(0,true).toFixed(4));
  return String(type==='i32'?b.getInt32(0,true):b.getUint32(0,true));
}
function resultTable(rows,type){
  if(!rows.length)return'<div class="empty">No matches.</div>';
  return'<table><tr><th>Address</th><th>Offset</th>'+(type?'<th>Value</th>':'')+'<th></th></tr>'+rows.map(m=>
    `<tr><td class="mono">${esc(m.addr)}</td><td class="mono">${esc(m.rva)}</td>`+
    (type?`<td>${esc(decodeValue(type,m.hex))}</td>`:'')+
    `<td class="act">`+(type?`<button class="sm" onclick="setVal('${esc(m.addr)}')">Change</button> <button class="sm" onclick="freezeVal('${esc(m.addr)}')">Freeze</button> `:'')+
    `<button class="sm" onclick="openAddr('${esc(m.addr)}')">View</button></td></tr>`).join('')+'</table>';
}
async function scan(mode){
  if(busy)return;
  if(!G)return toast('Start a game first',true);
  const value=$('sVal').value.trim(),needs=mode==='exact'||mode==='new_exact';
  if(needs&&(value===''||isNaN(Number(value))))return toast('Type a number first',true);
  busy=true;$('sInfo').textContent='Scanning, this can take a while...';
  if(mode==='new_exact'){await api('/scan/reset',{});scanType=$('sType').value}
  const r=await api('/scan/value',{mode,type:scanType,value:value||'0',max_results:MAX_SCAN});
  busy=false;
  if(!r.ok){$('sInfo').textContent='';return}
  const n=r.data.total_cached,rows=r.data.matches||[];
  $('sInfo').textContent=n+' matches'+(n>rows.length?', showing the first '+rows.length:'')+
    (n>=MAX_SCAN?'. The list is full, so your value may be missing. Start again with a more unusual number.':'');
  $('sRes').innerHTML=resultTable(rows,scanType);
}
async function scanReset(){await api('/scan/reset',{});$('sRes').innerHTML='';$('sInfo').textContent=''}
async function aobScan(){
  if(!G)return toast('Start a game first',true);
  $('aobRes').textContent='Searching...';
  const r=await api('/scan/aob',{pattern:$('aob').value.trim(),max_results:64});
  $('aobRes').innerHTML=r.ok?resultTable(r.data.matches||[]):'';
}
function askValue(what){
  const v=prompt(what,$('sVal').value);
  if(v===null||v.trim()==='')return null;
  try{if(isNaN(Number(v)))throw 0;return encodeValue(scanType,v.trim())}catch(e){toast('That is not a valid number',true);return null}
}
async function setVal(addr){const hex=askValue('New value:');if(hex&&(await api('/mem/write',{addr,hex})).ok)toast('Value changed')}
async function freezeVal(addr){const hex=askValue('Keep it at this value:');if(hex&&(await api('/mem/freeze',{addr,hex})).ok)toast('Frozen. Remove it under Patches & Plugins.')}

const target=()=>({addr:$('mAddr').value.trim(),is_rva:$('mRva').checked});
function openAddr(a){$('mAddr').value=a;$('mRva').checked=false;location.hash='memory';view()}
async function view(){
  if(!$('mAddr').value.trim())return false;
  const r=await api('/mem/window',{...target(),len:256});
  if(r.ok)$('mOut').textContent=r.data.dump;
  return r.ok;
}
function stopLive(){clearInterval(liveTimer);liveTimer=null;$('liveBtn').textContent='Live'}
function live(){
  if(liveTimer)return stopLive();
  $('liveBtn').textContent='Stop';
  liveTimer=setInterval(async()=>{if(!await view())stopLive()},700);
}
async function dissect(diff){
  const r=await api('/mem/dissect',{...target(),size:256,diff_prev:diff});
  if(r.ok){$('dOut').hidden=false;$('dOut').textContent=JSON.stringify(r.data,null,2)}
}
const cleanHex=id=>$(id).value.replace(/\s+/g,'');
async function writeHex(){if((await api('/mem/write',{...target(),hex:cleanHex('wHex')})).ok){toast('Written');view()}}
async function freezeHex(){if((await api('/mem/freeze',{...target(),hex:cleanHex('wHex')})).ok)toast('Frozen')}

async function loadActive(){
  const [p,f,m]=await Promise.all(['/patch/list','/mem/freeze','/sprx/list'].map(u=>api(u,undefined,'GET',true)));
  const rows=[...((p.data||{}).patches||[]).filter(x=>x.active).map(x=>`<tr><td>Patch ${esc(x.name)}</td><td class="mono">${esc(x.addr)}</td><td class="act"><button class="sm" onclick="rollback(${Number(x.id)})">Undo</button></td></tr>`),
    ...((f.data||{}).freezes||[]).map(x=>`<tr><td>Freeze ${esc(x.hex)}</td><td class="mono">${esc(x.addr)}</td><td class="act"><button class="sm" onclick="unfreeze(${Number(x.id)})">Remove</button></td></tr>`)];
  $('active').innerHTML=rows.length?'<table>'+rows.join('')+'</table>':'<div class="empty">Nothing is active.</div>';
  const mods=(m.data||{}).modules||[];
  $('modList').innerHTML=mods.length?'<table><tr><th>Injected plugin</th><th>Method</th></tr>'+mods.map(x=>`<tr><td class="mono">${esc(x.path)}</td><td>${esc(x.method)}</td></tr>`).join('')+'</table>':'';
}
async function loadPkgs(){
  const r=await api('/mods/list',undefined,'GET',true);
  const m=(r.data||{}).mods||[];
  $('pkgList').innerHTML=m.length?'<table><tr><th>Package</th><th>State</th><th></th></tr>'+m.map(x=>{
    const on=x.state==='enabled';
    const btn=!x.valid?'<span class="hint">invalid</span>':(on?`<button class="sm bad" data-id="${esc(x.id)}" onclick="pkgDisable(this.dataset.id)">Disable</button>`:`<button class="sm" data-id="${esc(x.id)}" onclick="pkgEnable(this.dataset.id)">Enable</button>`);
    return `<tr><td>${esc(x.name)} <span class="mono">${esc(x.version)}</span><br><small>${esc(x.id)}${x.valid?'':' - '+esc((x.errors||[]).join('; '))}</small></td><td>${esc(x.state)}</td><td class="act">${btn}</td></tr>`}).join('')+'</table>':'<div class="empty">No packages in /data/mods.</div>';
}
async function loadVfs(){
  const r=await api('/vfs/status',undefined,'GET',true),s=r.data||{};
  let t;
  if(!r.ok)t='Not available.';
  else if(!s.enabled)t='Off. Set "vfs_apply": true in /data/ps5_mod_env/config.json and restart the daemon to use redirects.';
  else if(s.active)t='Active for '+esc(s.title_id)+': '+s.redirects+' redirect(s), the game opened a redirected file '+s.hits+' time(s).';
  else t='On, but no hook is active'+(s.last_error?' ('+esc(s.last_error)+')':' (no game running, or no enabled package has redirects).');
  $('vfsState').innerHTML=t;$('vfsState').className=s.active?'':'empty';
  $('vfsApplyBtn').disabled=!s.enabled;$('vfsOffBtn').disabled=!s.enabled||!s.active;
}
async function vfsApply(){const r=await api('/vfs/apply',{});if(r.ok)toast('Redirects applied');loadVfs()}
async function vfsOff(){const r=await api('/vfs/unapply',{});if(r.ok)toast('Hook removed, original file bytes restored');loadVfs()}
async function loadPlugHooks(){
  const r=await api('/plugin_hooks/status',undefined,'GET',true),s=r.data||{};
  let t;
  if(!r.ok)t='Not available.';
  else if(!s.enabled)t='Off. Set "plugin_hooks": true in /data/ps5_mod_env/config.json and restart the daemon to let plugins ask for hooks.';
  else if(!(s.plugins||[]).length)t='On. No plugin has installed a hook ('+s.handled+' request(s) handled, '+s.refused+' refused).';
  else t='On. '+s.plugins.map(p=>'Process '+p.pid+': hook'+(p.hooks.length>1?'s ':' ')+p.hooks.join(', ')).join(' | ')+' (limit '+s.max_hooks_per_plugin+' per plugin).';
  $('phState').innerHTML=esc(t).replace(/&#34;/g,'"');$('phState').className=s.enabled&&(s.plugins||[]).length?'':'empty';
  $('phClearBtn').disabled=!s.enabled||!(s.plugins||[]).length;
}
async function plugHooksClear(){if(!confirm('Remove every hook that plugins installed?'))return;const r=await api('/plugin_hooks/clear',{});if(r.ok)toast('Removed '+r.data.removed+' hook(s)');loadPlugHooks()}
async function fwRun(){$('fwBox').textContent='Running...';const r=await api('/tester/run',{});if(r.ok){$('fwBox').textContent=r.data.report;toast(r.data.summary)}else $('fwBox').textContent='Failed.'}
async function fwLoad(){const r=await api('/tester/report',undefined,'GET',true);$('fwBox').textContent=(r.ok&&r.data.report)||'Nothing yet.'}
async function loadCrash(){
  const r=await api('/console/crash',undefined,'GET',true),c=r.data||{};
  if(!r.ok){$('crashBox').textContent='Not available.';return}
  if(!c.has_crash){$('crashBox').className='empty';$('crashBox').textContent='No crash since the daemon started.';return}
  $('crashBox').className='';
  const row=(k,v)=>'<tr><td>'+k+'</td><td class="mono">'+esc(v||'-')+'</td></tr>';
  $('crashBox').innerHTML='<table>'+row('Game',c.title_id+' ('+c.proc_name+')')+row('Signal',c.signal)+row('Fault address',c.fault_addr)+row('Module',c.fault_module)+row('Instruction (RIP)',c.fault_rip)+row('Offset in image (RVA)',c.fault_rva)+row('Report file',c.report_path)+'</table>'+(c.registers?'<pre>'+esc(c.registers)+'</pre>':'');
}
async function pkgEnable(id){const r=await api('/mods/enable',{id,app_ver:(G&&G.app_ver)||''});if(r.ok)toast('Enabled '+id);else toast(((r.data||{}).details||[]).slice(0,3).join(' | ')||r.hint,true);loadPkgs()}
async function pkgDisable(id){const r=await api('/mods/disable',{id});if(r.ok)toast('Disabled '+id);loadPkgs()}
async function pkgRecover(){const r=await api('/mods/recover',{});if(r.ok)toast(r.hint||'Done');loadPkgs()}
async function rollback(id){await api('/patch/rollback',{id});loadActive()}
async function unfreeze(id){await api('/mem/freeze?id='+id,undefined,'DELETE');loadActive()}
async function rollbackAll(){await api('/patch/rollback_all',{});loadActive()}
async function unfreezeAll(){await api('/mem/freeze/clear',{});loadActive()}
async function patch(kind){
  const r=await api('/patch/'+kind,{addr:$('pAddr').value.trim(),is_rva:true,orig_hex:cleanHex('pOrig'),new_hex:cleanHex('pNew'),probe_ms:kind==='probe'?5000:0});
  if(r.ok){toast(kind==='probe'?'Testing for 5 seconds':'Patch applied');loadActive()}
}
async function xmlList(){
  if(!G)return toast('Start a game first',true);
  const r=await api('/patch/xml_list?title_id='+encodeURIComponent(G.title_id)+'&pid='+G.pid);
  if(!r.ok)return;
  const ps=r.data.patches||[];
  $('xmlCard').hidden=false;
  if(!ps.length){$('xmlList').innerHTML='<p class="empty">No XML file for '+esc(G.title_id)+' on the PS5. Upload it to /data/user/patches/xml_prospero/'+esc(G.title_id)+'.xml</p>';return}
  $('xmlList').innerHTML='<table><tr><th></th><th>Patch</th><th>Note</th></tr>'+ps.map((p,k)=>'<tr><td><input type="checkbox" data-xml="'+k+'"'+(p.enabled?' checked':'')+(p.matches_version?'':' disabled')+'></td><td>'+esc(p.name)+(p.matches_version?'':' <small>(other game version)</small>')+'</td><td>'+esc(p.note)+'</td></tr>').join('')+'</table>';
  window._xmlPatches=ps;
}
async function xmlApply(){
  if(!G||!window._xmlPatches)return;
  const names=[];
  for(const b of document.querySelectorAll('[data-xml]')){
    const p=window._xmlPatches[+b.dataset.xml];
    await api('/patch/xml_enable',{title_id:G.title_id,name:p.name,enabled:b.checked},'POST',true);
    if(b.checked)names.push(p.name);
  }
  if(!names.length)return toast('Nothing ticked');
  const r=await api('/patch/load_xml',{pid:G.pid,title_id:G.title_id,names});
  if(r.ok){
    const d=r.data;
    toast(d.applied+' lines applied'+(d.failed?', '+d.failed+' failed':''),!!d.failed);
    if((d.conflicts||[]).length)toast(d.conflicts[0],true);
    loadActive();
  }
}
async function padRefresh(){
  const r=await api('/pad/status',undefined,'GET',true);
  if(r&&r.ok)$('padState').textContent=r.data.mode==='os_virtual_pad'?'Open (device '+r.data.device_id+')':'Closed';
}
async function padOpen(){
  $('padState').textContent='Opening...';
  const r=await api('/pad/open',{again:true});
  if(r.ok)toast(r.data.opened?'Virtual controller open':'Could not open it: '+r.data.detail,!r.data.opened);
  padRefresh();
}
async function padClose(){await api('/pad/close',{});padRefresh()}
async function padKey(mask,hold){
  const r=await api('/pad/inject',{buttons:mask,hold_ms:hold||120});
  if(r.ok&&r.data&&r.data.vpad&&r.data.vpad.mode!=='os_virtual_pad')toast('Open the virtual controller first',true);
}
async function takeShot(){
  const st=await api('/pad/status',undefined,'GET',true);
  if(!st||!st.ok||st.data.mode!=='os_virtual_pad'){
    const o=await api('/pad/open',{again:true});if(!o.ok||!o.data.opened)return;
  }
  toast('Taking a screenshot...');
  await api('/pad/inject',{buttons:1,hold_ms:1200});
  setTimeout(()=>{shot();padRefresh()},3500);
}
async function inject(){const r=await api('/sprx/inject',{path:$('sprxPath').value.trim()});if(r.ok){toast('Plugin injected');loadActive()}}
async function sendPayload(){const r=await api('/payload/send',{path:$('sprxPath').value.trim()});if(r.ok)toast('Payload sent to port '+r.data.port)}
async function upload(f){
  const dest='/data/ps5_mod_env/uploads/'+f.name;
  const r=await api('/fs?path='+encodeURIComponent(dest),await f.arrayBuffer(),'PUT');
  if(r.ok){$('sprxPath').value=dest;toast('Uploaded '+f.name)}
}
const drop=$('drop'),fin=$('fileIn');
drop.onclick=()=>fin.click();
drop.ondragover=e=>{e.preventDefault();drop.classList.add('over')};
drop.ondragleave=()=>drop.classList.remove('over');
drop.ondrop=e=>{e.preventDefault();drop.classList.remove('over');if(e.dataTransfer.files[0])upload(e.dataTransfer.files[0])};
fin.onchange=()=>{if(fin.files[0])upload(fin.files[0]);fin.value=''};

async function loadSaves(){
  if(!G){$('snapSel').innerHTML='<option value="">No game running</option>';return}
  const r=await api('/save/list?title_id='+encodeURIComponent(G.title_id),undefined,'GET',true);
  const s=((r.data||{}).snapshots||[]).slice().reverse();
  $('snapSel').innerHTML=s.length?s.map(x=>`<option value="${esc(x)}">${esc(isNaN(x)?x:new Date(Number(x)).toLocaleString())}</option>`).join(''):'<option value="">No backups yet</option>';
}
async function backup(){
  if(!G)return toast('Start a game first',true);
  if((await api('/save/backup',{title_id:G.title_id})).ok){toast('Save backed up');loadSaves()}
}
async function restore(){
  const snapshot=$('snapSel').value;
  if(!G||!snapshot||!confirm('Overwrite the current save with this backup?'))return;
  if((await api('/save/restore',{title_id:G.title_id,snapshot})).ok)toast('Save restored');
}
async function installPkg(){if((await api('/pkg/install',{path:$('pkgPath').value.trim()})).ok)toast('Install started')}
async function notify(){const msg=$('msg').value.trim();if(msg&&(await api('/console/toast',{msg})).ok)toast('Sent')}
async function loadStorage(){
  const r=await api('/console/storage',undefined,'GET',true);
  const gb=n=>(n/1024).toFixed(1)+' GB';
  $('storage').innerHTML='<table><tr><th>Drive</th><th>Free</th><th>Total</th></tr>'+((r.data||{}).storage||[]).map(s=>`<tr><td class="mono">${esc(s.mount)}</td><td>${gb(s.free_mb)}</td><td>${gb(s.total_mb)}</td></tr>`).join('')+'</table>';
}
async function power(op){
  if(!confirm((op==='reboot'?'Restart':'Turn off')+' the PS5 now?'))return;
  api('/console/'+op,{},'POST',true);toast('Command sent');
}
async function loadLogs(){
  const r=await api(`/logs?source=${encodeURIComponent($('lSrc').value)}&filter=${encodeURIComponent($('lRx').value)}&tail=200`,undefined,'GET',true);
  if(!r.ok)return;
  const o=$('logOut'),end=o.scrollHeight-o.scrollTop-o.clientHeight<40;
  o.textContent=(r.data.entries||[]).map(e=>`[${e.source}] ${e.msg}${e.repeat>1?' (x'+e.repeat+')':''}`).join('\n');
  if(end)o.scrollTop=o.scrollHeight;
}
$('lSrc').onchange=$('lRx').onchange=loadLogs;

async function start(){
  await loadApps();await refresh();tabs();
  if(started)return;started=true;
  setInterval(()=>{if(!document.hidden&&!busy&&$('lock').style.display!=='flex')refresh()},5000);
  setInterval(()=>{if(!document.hidden&&location.hash==='#logs'&&$('lAuto').checked)loadLogs()},2000);
}
tabs();
start();
</script>
</body>
</html>)HTML";

} // namespace ps5mod
