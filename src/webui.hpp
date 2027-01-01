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
.spark{display:block;width:100%;height:30px;margin-top:8px}
.stat .sub{display:block;margin-top:4px;min-height:16px}
.games{display:grid;grid-template-columns:repeat(auto-fill,minmax(112px,1fr));gap:12px;margin-top:14px;max-height:430px;overflow:auto}
.games button{padding:0;background:var(--in);border:1px solid var(--bd);overflow:hidden;text-align:left;font-weight:500;display:flex;flex-direction:column}
.games button:hover,.games button:focus-visible{border-color:var(--acc);filter:none}
.games .on{border-color:var(--ok)}
.games .pic{aspect-ratio:1;width:100%;display:flex;align-items:center;justify-content:center;font-size:26px;color:var(--mut);background:#1b2133}
.games img{width:100%;height:100%;object-fit:cover;display:block}
.games span{padding:8px 8px 0;font-size:12px;line-height:1.3;max-height:39px;overflow:hidden}
.games small{padding:2px 8px 8px;color:var(--mut);font-size:11px}
#dock{position:fixed;right:18px;bottom:18px;width:400px;max-width:calc(100vw - 24px);background:var(--card);border:1px solid var(--bd);border-radius:14px;padding:4px 14px 12px;box-shadow:0 12px 40px #000a;z-index:10}
#dock .hint{display:none}#dock #padSvg{margin:10px auto 0}
body.docked main{padding-bottom:380px}body.docked #toast{bottom:auto;top:18px}
#padSvg{display:block;width:100%;max-width:640px;margin:16px auto 4px;user-select:none;-webkit-user-select:none;touch-action:none}
#padSvg .body{fill:url(#pg);stroke:#aeb6c8;stroke-width:2}
#padSvg .dark{fill:#171b28}
#padSvg .k,#padSvg .stick{cursor:pointer;outline:none}
#padSvg .k>path,#padSvg .k>rect,#padSvg .k>circle{fill:#2a3246;stroke:#5d6886;stroke-width:1.5;transition:fill .08s}
#padSvg .k>.touch{fill:#dde1ea;stroke:#aeb6c8}
#padSvg .k>.mark{fill:#c6cede;stroke:none}
#padSvg .k>.sym{fill:none;stroke:#dfe5f2;stroke-width:2.5}
#padSvg text{fill:#dfe5f2;font-size:13px;font-weight:600;text-anchor:middle;pointer-events:none}
#padSvg .dim{fill:#5f6a84}#padSvg .sm{font-size:11px}
#padSvg .well{fill:#0b0d12;stroke:#3a445e;stroke-width:2}
#padSvg .cap circle{fill:#2a3246;stroke:#5d6886;stroke-width:1.5}#padSvg .cap .ring{fill:#343e58}
#padSvg .k:hover>:not(.sym):not(.mark),#padSvg .k:focus-visible>:not(.sym):not(.mark),#padSvg .stick:hover .cap circle,#padSvg .stick:focus-visible .cap circle{stroke:var(--acc);stroke-width:2.5}
#padSvg .down>:not(.sym):not(.mark):not(text),#padSvg .down .cap circle{fill:var(--acc)}
#padSvg.off{opacity:.45}
textarea{width:100%;min-height:130px;margin-top:12px;border-radius:8px;border:1px solid var(--bd);background:var(--in);color:var(--fg);padding:12px;font:12px ui-monospace,Consolas,monospace;resize:vertical}
.bad2{color:#ff8b96;font:inherit}
td a{color:var(--fg);text-decoration:none;cursor:pointer}td a:hover{color:var(--acc)}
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
  <a href="#code">Code</a>
  <a href="#mods">Patches &amp; Plugins</a>
  <a href="#files">Files</a>
  <a href="#console">Console</a>
  <a href="#logs">Logs</a>
  <div class="ver" id="ver"></div>
</nav>

<main>
  <div class="top">
    <span class="dot" id="dot"></span>
    <div><h1 id="gTitle">Connecting...</h1><small id="gSub"></small></div>
    <span class="grow"></span>
    <button id="dockBtn" onclick="dock()" title="Shows the virtual controller on every page">Controller</button>
    <button data-game onclick="game('suspend')">Pause</button>
    <button data-game onclick="game('resume')">Resume</button>
    <button data-game class="bad" onclick="game('kill')">Close game</button>
  </div>

  <section id="home">
    <div class="stats">
      <div class="stat"><small>SoC temperature</small><b id="tSoc">-</b><svg class="spark" id="gSoc"></svg><small class="sub" id="rSoc"></small></div>
      <div class="stat"><small>CPU temperature</small><b id="tCpu">-</b><svg class="spark" id="gCpu"></svg><small class="sub" id="rCpu"></small></div>
      <div class="stat"><small>Game memory</small><b id="tRam">-</b><svg class="spark" id="gRam"></svg><small class="sub" id="rRam"></small></div>
      <div class="stat"><small>Image base</small><b id="tBase">-</b><small class="sub" id="tAslr"></small></div>
      <div class="stat"><small>Running for</small><b id="tUp">-</b><small class="sub" id="tLast"></small></div>
      <div class="stat"><small>Firmware</small><b id="tFw">-</b><small class="sub" id="tFreq"></small></div>
    </div>
    <div class="card">
      <h2>Start a game</h2>
      <p class="hint">Press a game to start it. When another one runs, you are asked before it is closed.</p>
      <div class="row"><input id="appFind" class="grow" placeholder="Search by name or title id" oninput="drawApps()"/><small class="hint" id="appCount"></small></div>
      <div class="games" id="games"></div>
    </div>
    <div class="card">
      <h2>Screenshot</h2>
      <p class="hint">"Take screenshot" presses Create on the virtual controller and shows the new picture. "Load latest" only shows the newest one already saved on the PS5.</p>
      <div class="row"><button class="pri" onclick="takeShot()">Take screenshot</button><button onclick="shot()">Load latest</button></div>
      <p class="hint" id="shotInfo" style="margin-top:10px"></p>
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
        <select id="sType"><option value="u32">Whole number (u32)</option><option value="i32">Signed (i32)</option><option value="f32">Decimal (f32)</option><option value="f64">Long decimal (f64)</option><option value="u8">1 byte (u8)</option><option value="i8">1 byte signed (i8)</option><option value="u16">2 bytes (u16)</option><option value="i16">2 bytes signed (i16)</option><option value="u64">Big number (u64)</option><option value="i64">Big signed (i64)</option></select>
        <input id="sVal" class="grow" placeholder="Value, for example 1500"/>
      </div>
      <div class="row">
        <button class="pri" onclick="scan('new_exact')">First scan</button>
        <button onclick="scan('exact')">Next scan</button>
        <button onclick="scan('unknown')" title="For a bar without a number: start here, then Increased or Decreased">Unknown value</button>
        <button onclick="scan('changed')">Changed</button>
        <button onclick="scan('unchanged')">Unchanged</button>
        <button onclick="scan('increased')">Increased</button>
        <button onclick="scan('decreased')">Decreased</button>
        <button class="bad" onclick="scanReset()">Reset</button>
      </div>
      <p class="hint" id="sInfo" style="margin-top:12px"></p>
      <div class="scroll" id="sRes"></div>
    </div>
    <div class="card" id="whoCard" hidden>
      <h2>Who uses this value</h2>
      <p class="hint" id="whoInfo"></p>
      <div class="scroll" id="whoRes"></div>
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
      <h2>Saved values</h2>
      <p class="hint">Your list for this game, kept in this browser and read live while this page is open. Values inside the game's image are stored as an offset and survive a restart; others belong to the running game only.</p>
      <div class="scroll" id="watchList"></div>
      <div class="row"><input id="wName" placeholder="Name"/><input id="wAddr" class="grow" placeholder="Address, 0x..."/><select id="wType"></select><button onclick="watchAdd($('wAddr').value,$('wType').value,$('wName').value)">Add</button><button onclick="watchExport()">Export</button><button onclick="$('wFile').click()">Import</button><input type="file" id="wFile" accept=".json" hidden/></div>
    </div>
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

  <section id="code">
    <div class="card">
      <h2>Function hooks</h2>
      <p class="hint">Make a function return a fixed value at once, for example "is the player hit?" = 0. Give the start of the function as an offset in the game's image. Remove puts the original bytes back.</p>
      <div class="row"><input id="hName" placeholder="Name"/><input id="hAddr" class="grow" placeholder="Offset (RVA), 0x..."/><select id="hMode"><option value="ret_int">returns a whole number</option><option value="ret_float">returns a decimal</option></select><input id="hVal" placeholder="Value" style="width:110px"/><button class="pri" onclick="hookAdd()">Install</button></div>
      <div class="scroll" id="hookList"></div>
    </div>
    <div class="card">
      <h2>Watch an address</h2>
      <p class="hint">Shows the code that reads or writes an address, or that gets to an instruction. Do the thing in the game while it waits.</p>
      <div class="row"><input id="bAddr" class="grow" placeholder="Address, 0x..."/><label><input type="checkbox" id="bRva"/> offset (RVA)</label><select id="bAcc"><option value="write">written</option><option value="rw">read or written</option><option value="exec">executed</option></select><select id="bSize"><option>4</option><option>1</option><option>2</option><option>8</option></select><select id="bSec"><option value="5">5 s</option><option value="15">15 s</option><option value="60">60 s</option></select><button class="pri" onclick="watchForm()">Watch</button></div>
      <p class="hint" id="bInfo" style="margin-top:10px"></p>
      <div class="scroll" id="bRes"></div>
    </div>
    <div class="card">
      <h2>Modules and threads</h2>
      <div class="row"><button onclick="loadModules()">Modules</button><button onclick="loadThreads()">Threads</button><input id="modFind" class="grow" placeholder="Filter" oninput="filterRows('modTab',this.value)"/></div>
      <div class="scroll" id="modTab"><div class="empty">Press one of the buttons.</div></div>
    </div>
  </section>

  <section id="files">
    <div class="card">
      <h2>Files on the PS5</h2>
      <p class="hint">Writing and deleting work only under /data and /mnt/usb0. Files over 32 MB: use FTP (port 1337, the PIN is the password).</p>
      <div class="row"><button onclick="filesUp()" title="Folder above">&#8593;</button><input id="fPath" class="grow" value="/data"/><button class="pri" onclick="filesGo($('fPath').value)">Open</button><button onclick="$('fUp').click()">Upload here</button><input type="file" id="fUp" multiple hidden/></div>
      <div class="row" id="fQuick"></div>
      <input id="fFind" placeholder="Filter this folder" style="margin-top:12px;width:100%" oninput="filterRows('fList',this.value)"/>
      <div class="scroll" id="fList"></div>
    </div>
    <div class="card" id="fViewCard" hidden>
      <h2 id="fViewName"></h2>
      <div class="row"><button onclick="fileView(fileOpen)">Refresh</button><button onclick="$('fViewCard').hidden=true">Close</button></div>
      <img class="shot" id="fImg" alt=""/>
      <pre id="fView"></pre>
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
      <p class="hint">A virtual DualSense the console treats like a real one. Press the buttons in the picture, drag the sticks. Opening it may flash the "who is using this controller" screen for a moment; it answers by itself.</p>
      <div class="row"><span id="padState" class="grow">Closed</span><button class="pri" onclick="padOpen()">Open</button><button onclick="padReset()" title="When presses do nothing">Reconnect</button><button onclick="padClose()">Close</button></div>
      <div id="padHome"><div id="padBox">
      <svg id="padSvg" viewBox="30 -4 580 386" role="group" aria-label="Controller">
      <g class="k" transform="translate(0,-12)" data-k="256" data-l2="255" tabindex="0" role="button" aria-label="L2"><title>L2</title><path d="M128 52 Q132 14 172 12 L200 12 Q212 14 212 28 L212 46 Z"/><text x="174" y="36">L2</text></g>
      <g class="k" transform="translate(0,-12)" data-k="512" data-r2="255" tabindex="0" role="button" aria-label="R2"><title>R2</title><path d="M512 52 Q508 14 468 12 L440 12 Q428 14 428 28 L428 46 Z"/><text x="466" y="36">R2</text></g>
      <g class="k" transform="translate(0,-11)" data-k="1024" tabindex="0" role="button" aria-label="L1"><title>L1</title><path d="M116 78 Q120 58 146 55 L214 51 Q222 52 222 62 L222 72 Z"/><text x="172" y="70">L1</text></g>
      <g class="k" transform="translate(0,-11)" data-k="2048" tabindex="0" role="button" aria-label="R1"><title>R1</title><path d="M524 78 Q520 58 494 55 L426 51 Q418 52 418 62 L418 72 Z"/><text x="468" y="70">R1</text></g>
      <defs><linearGradient id="pg" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#f6f8fc"/><stop offset="1" stop-color="#c9cfdd"/></linearGradient></defs>
      <path class="body" d="M150 74 Q200 66 240 70 L400 70 Q440 66 490 74 Q536 84 556 138 Q588 226 594 312 Q596 366 560 374 Q530 378 508 344 L470 284 Q460 270 440 270 L200 270 Q180 270 170 284 L132 344 Q110 378 80 374 Q44 366 46 312 Q52 226 84 138 Q104 84 150 74 Z"/>
      <path class="dark" d="M232 196 Q240 172 262 170 L378 170 Q400 172 408 196 L446 268 Q442 270 436 270 L204 270 Q198 270 194 268 Z"/>
      <g class="k" data-k="1048576" tabindex="0" role="button" aria-label="Touchpad"><title>Touchpad</title><path class="touch" d="M226 78 L414 78 Q420 78 419 86 L410 150 Q408 162 396 162 L244 162 Q232 162 230 150 L221 86 Q220 78 226 78 Z"/><text x="320" y="124" class="dim">Touchpad</text></g>
      <g class="k" data-k="1" data-h="1200" tabindex="0" role="button" aria-label="Create, held: takes a screenshot"><title>Create, held: takes a screenshot</title><rect x="200" y="88" width="13" height="30" rx="6.5"/><text x="186" y="106" class="dim sm" transform="rotate(-90 190 104)">Create</text></g>
      <g class="k" data-k="8" tabindex="0" role="button" aria-label="Options"><title>Options</title><rect x="427" y="88" width="13" height="30" rx="6.5"/><text x="448" y="106" class="dim sm" transform="rotate(90 450 104)">Options</text></g>
      <g class="k" data-k="16" tabindex="0" role="button" aria-label="Up"><title>Up</title><path transform="rotate(0 146 156)" d="M133 114 Q133 108 139 108 L153 108 Q159 108 159 114 L159 133 L146 147 L133 133 Z"/><path class="mark" transform="rotate(0 146 156)" d="M146 115 L151 123 L141 123 Z"/></g>
      <g class="k" data-k="32" tabindex="0" role="button" aria-label="Right"><title>Right</title><path transform="rotate(90 146 156)" d="M133 114 Q133 108 139 108 L153 108 Q159 108 159 114 L159 133 L146 147 L133 133 Z"/><path class="mark" transform="rotate(90 146 156)" d="M146 115 L151 123 L141 123 Z"/></g>
      <g class="k" data-k="64" tabindex="0" role="button" aria-label="Down"><title>Down</title><path transform="rotate(180 146 156)" d="M133 114 Q133 108 139 108 L153 108 Q159 108 159 114 L159 133 L146 147 L133 133 Z"/><path class="mark" transform="rotate(180 146 156)" d="M146 115 L151 123 L141 123 Z"/></g>
      <g class="k" data-k="128" tabindex="0" role="button" aria-label="Left"><title>Left</title><path transform="rotate(270 146 156)" d="M133 114 Q133 108 139 108 L153 108 Q159 108 159 114 L159 133 L146 147 L133 133 Z"/><path class="mark" transform="rotate(270 146 156)" d="M146 115 L151 123 L141 123 Z"/></g>
      <g class="k" data-k="4096" tabindex="0" role="button" aria-label="Triangle"><title>Triangle</title><circle cx="494" cy="116" r="19"/><path class="sym" d="M494 108 L503 123 L485 123 Z"/></g>
      <g class="k" data-k="8192" tabindex="0" role="button" aria-label="Circle"><title>Circle</title><circle cx="534" cy="156" r="19"/><circle class="sym" cx="534" cy="156" r="8"/></g>
      <g class="k" data-k="16384" tabindex="0" role="button" aria-label="Cross"><title>Cross</title><circle cx="494" cy="196" r="19"/><path class="sym" d="M487 189 L501 203 M501 189 L487 203"/></g>
      <g class="k" data-k="32768" tabindex="0" role="button" aria-label="Square"><title>Square</title><circle cx="454" cy="156" r="19"/><rect class="sym" x="446.5" y="148.5" width="15" height="15"/></g>
      <g fill="#3a445e"><circle cx="302" cy="180" r="1.6"/><circle cx="308" cy="180" r="1.6"/><circle cx="314" cy="180" r="1.6"/><circle cx="320" cy="180" r="1.6"/><circle cx="326" cy="180" r="1.6"/><circle cx="332" cy="180" r="1.6"/><circle cx="338" cy="180" r="1.6"/><circle cx="302" cy="187" r="1.6"/><circle cx="308" cy="187" r="1.6"/><circle cx="314" cy="187" r="1.6"/><circle cx="320" cy="187" r="1.6"/><circle cx="326" cy="187" r="1.6"/><circle cx="332" cy="187" r="1.6"/><circle cx="338" cy="187" r="1.6"/></g>
      <g class="stick" data-s="l" data-k="2" tabindex="0" role="button" aria-label="Stick, press for L3"><title>Drag to move, press for L3</title><circle class="well" cx="246" cy="226" r="36"/><g class="cap"><circle cx="246" cy="226" r="25"/><circle class="ring" cx="246" cy="226" r="17"/><text x="246" y="230.5">L3</text></g></g>
      <g class="stick" data-s="r" data-k="4" tabindex="0" role="button" aria-label="Stick, press for R3"><title>Drag to move, press for R3</title><circle class="well" cx="394" cy="226" r="36"/><g class="cap"><circle cx="394" cy="226" r="25"/><circle class="ring" cx="394" cy="226" r="17"/><text x="394" y="230.5">R3</text></g></g>
      </svg>
      <div class="row"><label><input type="checkbox" id="padKb"/> Control it with the keyboard</label><span class="hint">Arrows = D-pad, WASD = left stick, Enter = &#10005;, Backspace = &#9675;, F = &#9633;, R = &#9651;, Q / E = L1 / R1, O = Options</span></div>
      </div></div>
    </div>
    <div class="card">
      <h2>Controller macro</h2>
      <p class="hint">A list of steps that runs on the console and stops when the game ends. Look at the screen first: a cross on "New Game" can overwrite a save.</p>
      <textarea id="macro" spellcheck="false">{"steps":[
  {"press":"down"}, {"sleep":300},
  {"press":"up"}, {"sleep":300}, {"shot":"menu"}
]}</textarea>
      <div class="row"><button class="pri" onclick="macroRun()">Run</button><button class="bad" onclick="macroStop()">Stop</button><button onclick="filesGo('/data/ps5_mod_env/macro_shots');location.hash='files'">Pictures</button></div>
      <pre id="macroOut" hidden></pre>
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
      <h2>Message on the TV</h2>
      <p class="hint">Shows a short notification on the PS5, also while a game runs.</p>
      <div class="row"><input id="tvMsg" class="grow" maxlength="140" placeholder="Text" onkeydown="if(event.key==='Enter')tvSend()"><button onclick="tvSend()">Show on TV</button></div>
    </div>
    <div class="card">
      <h2>Home screen and power</h2>
      <p class="hint">Reload the home screen after a new icon or title (no game may run). After a restart or power off you need to run your jailbreak again.</p>
      <div class="row"><button onclick="refreshHome()">Reload home screen</button><button class="bad" onclick="power('reboot')">Restart PS5</button><button class="bad" onclick="power('shutdown')">Turn off PS5</button></div>
    </div>
  </section>

  <section id="logs">
    <div class="card">
      <h2>Firmware check</h2>
      <p class="hint">Quick self-check that runs on the console (about 10 seconds). Start a game first to include the game tests. The same text is saved to /data/ps5_mod_env/firmware_check.txt.</p>
      <div class="row"><button onclick="fwRun()">Run check</button><button onclick="fwLoad()">Show last report</button></div>
      <pre id="fwBox">Not run yet.</pre>
    </div>
    <div class="card">
      <h2>Last crash report</h2>
      <p class="hint">Read from the kernel's own crash dump when a game dies: signal, fault address, registers and the module that holds the address.</p>
      <div id="crashBox" class="empty">Loading...</div>
      <div class="row"><button onclick="loadCrash()">Refresh</button><button onclick="filesGo('/data/ps5_mod_env/crashes/logs');location.hash='files'">Saved game logs</button></div>
      <div class="scroll" id="crashList"></div>
    </div>
    <div class="card">
      <h2>Live logs</h2>
      <div class="row">
        <select id="lSrc"><option value="all">All sources</option><option value="klog">Kernel</option><option value="daemon">Mod Env</option><option value="sprx">Plugins</option></select>
        <input id="lRx" class="grow" placeholder="Filter text or regex"/>
        <label><input type="checkbox" id="lBad"/> problems only</label>
        <label><input type="checkbox" id="lAuto" checked/> auto refresh</label>
        <button class="sm" onclick="save('ps5-log.txt',$('logOut').textContent)">Save</button>
      </div>
      <pre id="logOut"></pre>
    </div>
  </section>
</main>
<div id="dock" hidden><div class="row"><b class="grow" id="dockState"></b><button class="sm" onclick="takeShot()">Screenshot</button><button class="sm" id="dockOpen" onclick="padOpen()">Connect</button><button class="sm" onclick="dock()" aria-label="Hide">&#10005;</button></div></div>
<div id="toast"></div>

<script>
const $=id=>document.getElementById(id);
const esc=s=>String(s).replace(/[&<>"']/g,c=>'&#'+c.charCodeAt(0)+';');
const MAX_SCAN=500000;
let apiKey=localStorage.getItem('ps5key')||'',G=null,scanType='u32',liveTimer=null,busy=false,started=false,apps={};

function toast(text,bad){const d=document.createElement('div');d.textContent=text;if(bad)d.className='err';$('toast').appendChild(d);setTimeout(()=>d.remove(),bad?6000:3000)}
function lock(msg){$('lock').style.display='flex';$('pinErr').textContent=msg||'';$('pin').focus()}
// Memory, scan and debugger requests go one after the other: several at once have hung the console.
const ONE=/^\/(mem|scan|watchpoint|hook|proc|debug|exec|patch)\b/;
let queue=Promise.resolve();
function api(path,body,method,quiet){
  if(!ONE.test(path))return send(path,body,method,quiet);
  const job=queue.then(()=>send(path,body,method,quiet));
  queue=job.catch(()=>{});
  return job;
}
async function send(path,body,method,quiet){
  const o={method:method||(body!==undefined?'POST':'GET'),headers:{'X-API-Key':apiKey}};
  if(body instanceof ArrayBuffer||body instanceof Blob)o.body=body;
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

// The controller lives on the Console page; on the other pages it floats when it is switched on
function dock(){localStorage.setItem('dock',localStorage.getItem('dock')==='1'?'':'1');padPlace();if(!$('dock').hidden)padRefresh()}
function padPlace(){
  const own=location.hash==='#console',on=localStorage.getItem('dock')==='1'&&!own;
  $('dock').hidden=!on;document.body.classList.toggle('docked',on);$('dockBtn').hidden=own;
  (on?$('dock'):$('padHome')).appendChild($('padBox'));
}
function tabs(){
  const t=(location.hash||'#home').slice(1);padPlace();
  document.querySelectorAll('section').forEach(s=>s.classList.toggle('on',s.id===t));
  document.querySelectorAll('nav a').forEach(a=>a.classList.toggle('on',a.hash==='#'+t));
  if(t==='mods'){loadActive();loadPkgs();loadVfs();loadPlugHooks()}
  if(t==='console'){loadSaves();loadStorage();padRefresh()}
  if(t==='memory')watchDraw();
  if(t==='code')loadHooks();
  if(t==='files'&&!$('fList').innerHTML)filesGo($('fPath').value);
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
  const pid=G?G.pid:0;
  if(pid!==histPid){hist.ram=[];histPid=pid}
  spark('Soc',p.soc_temp_c,'°C');spark('Cpu',p.cpu_temp_c,'°C');if(G)spark('Ram',Math.round((p.game_rss_bytes||0)/1048576),' MB');else{$('gRam').innerHTML='';$('rRam').textContent=''}
  $('tAslr').textContent=!G?'':G.image_base==='0x400000'?'ASLR is off':'ASLR is on: use offsets, not addresses';
  const fw=String(p.fw_version||'').replace(/^0x/,'').padStart(8,'0');
  $('tFw').textContent=/^\d{4}/.test(fw)&&+fw?Number(fw.slice(0,2))+'.'+fw.slice(2,4):'-';
  $('tFreq').textContent=p.cpu_freq_mhz?'CPU '+p.cpu_freq_mhz+' MHz':'';
  const s=(await api('/console/status',undefined,'GET',true)).data||{},l=s.last_run;
  $('tUp').textContent=s.running?span(s.uptime_s):'-';
  $('tLast').textContent=l&&l.title_id?'Before: '+gameName(l.title_id)+', '+({crash:'crashed',exit:'ended',closed_by_daemon:'closed here'}[l.reason]||l.reason||'ended'):'';
  $('tRam').textContent=G?((p.game_rss_bytes||0)/1048576).toFixed(0)+' MB':'-';
  $('tBase').textContent=G?G.image_base:'-';
  if(was!==(G&&G.title_id)){drawApps();tabs()}
}
const hist={Soc:[],Cpu:[],ram:[]};let histPid=0;
const span=s=>s<60?s+' s':s<3600?Math.floor(s/60)+' min':Math.floor(s/3600)+' h '+Math.floor(s%3600/60)+' min';
function spark(id,v,unit){
  const a=hist[id==='Ram'?'ram':id];
  if(!(v>0))return;
  a.push(v);if(a.length>120)a.shift();
  const lo=Math.min(...a),hi=Math.max(...a),d=Math.max(hi-lo,hi*.02,1),n=Math.max(a.length-1,1);
  const pts=a.map((y,i)=>(i/n*100).toFixed(2)+','+(28-(y-lo)/d*24).toFixed(2));
  const g=$('g'+id);g.setAttribute('viewBox','0 0 100 30');g.setAttribute('preserveAspectRatio','none');
  g.innerHTML=a.length<2?'':'<polygon points="0,30 '+pts.join(' ')+' 100,30" fill="#4f7cff" opacity=".15"/><polyline points="'+pts.join(' ')+'" fill="none" stroke="#4f7cff" stroke-width="2" vector-effect="non-scaling-stroke"/>';
  $('r'+id).textContent=a.length<2?'':lo===hi?'steady':lo+' to '+hi+unit;
}
async function loadApps(){
  const r=await api('/apps/list');if(!r.ok)return;
  const list=(r.data.apps||[]).sort((a,b)=>a.name.localeCompare(b.name));
  apps={};list.forEach(a=>apps[a.title_id]=a.name);
  drawApps();
}
const icons={};let iconJobs=[],iconBusy=0;
function iconNext(){
  while(iconBusy<3&&iconJobs.length){
    const el=iconJobs.shift(),id=el.dataset.icon;iconBusy++;
    fetch('/fs?path='+encodeURIComponent('/user/appmeta/'+id+'/icon0.png'),{headers:{'X-API-Key':apiKey}})
      .then(async r=>{icons[id]=r.ok?URL.createObjectURL(new Blob([await r.arrayBuffer()],{type:'image/png'})):''})
      .catch(()=>{}).finally(()=>{iconBusy--;iconPut(el);iconNext()});
  }
}
function iconPut(el){const u=icons[el.dataset.icon];if(!u)return;const i=new Image();i.alt='';i.onload=()=>el.replaceChildren(i);i.src=u}
const iconSeen=new IntersectionObserver(es=>{for(const e of es)if(e.isIntersecting){iconSeen.unobserve(e.target);if(e.target.dataset.icon in icons)iconPut(e.target);else iconJobs.push(e.target)}iconNext()});
function drawApps(){
  const q=$('appFind').value.trim().toLowerCase();
  const list=Object.entries(apps).filter(([id,n])=>!q||(n+' '+id).toLowerCase().includes(q));
  iconJobs=[];
  $('appCount').textContent=list.length+(list.length===1?' title':' titles');
  $('games').innerHTML=list.map(([id,n])=>`<button class="${G&&G.title_id===id?'on':''}" data-id="${esc(id)}" title="${esc(n)}" onclick="launch(this.dataset.id)"><div class="pic" data-icon="${esc(id)}">${esc(n.slice(0,1))}</div><span>${esc(n)}</span><small>${esc(id)}</small></button>`).join('')||'<div class="empty">Nothing found.</div>';
  document.querySelectorAll('[data-icon]').forEach(x=>iconSeen.observe(x));
}
async function launch(id){
  if(G&&G.title_id===id)return toast(gameName(id)+' is already running');
  if(G){
    if(!confirm('Close '+gameName(G.title_id)+' and start '+gameName(id)+'? Unsaved progress is lost.'))return;
    if(!(await api('/console/kill',{})).ok)return;
    let gone=false;
    for(let i=0;i<20&&!gone;i++){await new Promise(z=>setTimeout(z,1000));const s=await api('/console/status',undefined,'GET',true);gone=s.ok&&!s.data.running&&!s.data.ending}
    if(!gone)return toast('The other game did not close',true);
  }
  const r=await api('/console/launch',{title_id:id});if(r.ok){toast('Starting '+gameName(id));setTimeout(refresh,4000)}
}
async function game(op){
  if(op==='kill'&&!confirm('Close the running game? Unsaved progress is lost.'))return;
  const r=await api('/console/'+op,{});if(r.ok){toast('Done');setTimeout(refresh,1500)}
}
let shotUrl='';
async function shot(){
  const i=$('shotImg');i.style.display='none';$('shotInfo').textContent='Loading...';
  try{
    const r=await fetch('/capture/live?trigger=0',{headers:{'X-API-Key':apiKey}});
    if(!r.ok){$('shotInfo').textContent='No screenshot found on the PS5.';return}
    const type=r.headers.get('Content-Type')||'',age=Number(r.headers.get('X-Capture-Age')||0),data=await r.blob();
    URL.revokeObjectURL(shotUrl);shotUrl=URL.createObjectURL(data);
    const hdr=/ms-photo/.test(type),name='ps5-screenshot.'+(hdr?'jxr':/png/.test(type)?'png':'jpg');
    $('shotInfo').innerHTML=(hdr?'This picture is in HDR (JPEG XR), a format that browsers cannot show. Windows Photos opens it. Games that run without HDR save pictures that are shown here. ':'Taken '+span(age)+' ago. ')+'<a style="color:var(--acc)" download="'+name+'" href="'+shotUrl+'">Download</a>';
    if(!hdr){i.src=shotUrl;i.style.display='block'}
  }catch(e){$('shotInfo').textContent='The PS5 did not answer.'}
}
async function selfTest(){
  const r=await api('/selftest/run',{});if(!r.ok)return;
  $('testOut').hidden=false;$('testOut').textContent=JSON.stringify(r.data,null,2);
}

const TYPES={__proto__:null,u8:[1,'Uint8'],i8:[1,'Int8'],u16:[2,'Uint16'],i16:[2,'Int16'],u32:[4,'Uint32'],i32:[4,'Int32'],f32:[4,'Float32'],u64:[8,'BigUint64'],i64:[8,'BigInt64'],f64:[8,'Float64']};
function encodeValue(type,text){
  const [n,k]=TYPES[type],b=new DataView(new ArrayBuffer(n));
  b['set'+k](0,n===8&&type!=='f64'?BigInt(text):Number(text),true);
  return [...new Uint8Array(b.buffer)].map(x=>x.toString(16).padStart(2,'0')).join('');
}
function decodeValue(type,hex){
  const u=new Uint8Array((hex.match(/../g)||[]).map(x=>parseInt(x,16))),[n,k]=TYPES[type];
  if(u.length<n)return'?';
  const v=new DataView(u.buffer)['get'+k](0,true);
  return String(type[0]==='f'?+v.toFixed(4):v);
}
$('wType').innerHTML=Object.keys(TYPES).map(t=>'<option'+(t==='u32'?' selected':'')+'>'+t+'</option>').join('');
function resultTable(rows,type){
  if(!rows.length)return'<div class="empty">No matches.</div>';
  return'<table><tr><th>Address</th><th>Offset</th>'+(type?'<th>Value</th>':'')+'<th></th></tr>'+rows.map(m=>
    `<tr><td class="mono">${esc(m.addr)}</td><td class="mono">${esc(m.rva)}</td>`+
    (type?`<td>${esc(decodeValue(type,m.hex))}</td>`:'')+
    `<td class="act">`+(type?`<button class="sm" onclick="setVal('${esc(m.addr)}')">Change</button> <button class="sm" onclick="freezeVal('${esc(m.addr)}')">Freeze</button> <button class="sm" onclick="who('${esc(m.addr)}')">Who writes it?</button> <button class="sm" onclick="watchAdd('${esc(m.addr)}','${esc(type)}')">Save</button> `:'')+
    `<button class="sm" onclick="openAddr('${esc(m.addr)}')">View</button></td></tr>`).join('')+'</table>';
}
async function scan(mode){
  if(busy)return;
  if(!G)return toast('Start a game first',true);
  const value=$('sVal').value.trim(),needs=mode==='exact'||mode==='new_exact';
  if(needs&&(value===''||isNaN(Number(value))))return toast('Type a number first',true);
  busy=true;$('sInfo').textContent='Scanning, this can take a while...';
  if(mode==='new_exact'||mode==='unknown'){await api('/scan/reset',{});scanType=$('sType').value}
  const r=await api('/scan/value',{mode,type:scanType,value:value||'0',max_results:MAX_SCAN});
  busy=false;
  if(!r.ok){$('sInfo').textContent='';return}
  const n=r.data.total_cached,rows=r.data.matches||[];
  if(mode==='unknown'){
    $('sRes').innerHTML='';
    $('sInfo').textContent='Remembered '+Math.round(r.data.scanned_bytes/1048576)+' MB of memory'+(r.data.stop_reason==='cap'?' of '+Math.round(r.data.scannable_bytes/1048576)+' MB (the limit for this kind of scan)':'')+'. Now change the value in the game and press Increased or Decreased, then repeat.';
    return;
  }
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

// Code that touches an address. The CPU stops after the access: the instruction is the one before the address shown.
async function watchAddr(body,info,out){
  if(busy)return;
  if(!G)return toast('Start a game first',true);
  busy=true;out.innerHTML='';info.textContent='Waiting '+body.timeout_ms/1000+' seconds. Do it in the game now...';
  const r=await api('/watchpoint/set',body);busy=false;
  if(!r.ok){info.textContent=r.hint||'';return}
  const seen={};(r.data.hits||[]).forEach(h=>{(seen[h.rip]=seen[h.rip]||{...h,n:0}).n++});
  const rows=Object.values(seen);
  info.textContent=!rows.length?'Nothing touched it in that time.':body.access==='exec'?'Reached. Registers at that moment:':'The instruction that did it ends right before the offset shown.';
  out.innerHTML=!rows.length?'':'<table><tr><th>Offset (RVA)</th><th>Times</th><th>Registers</th></tr>'+rows.map(h=>'<tr><td class="mono">'+esc(h.rva==='0x0'?h.rip+' (system)':h.rva)+'</td><td>'+h.n+'</td><td class="mono">rax '+esc(h.rax)+' rdi '+esc(h.rdi)+' rsi '+esc(h.rsi)+' rdx '+esc(h.rdx)+'</td></tr>').join('')+'</table>';
}
function who(addr,type){const t=type||scanType;$('whoCard').hidden=false;location.hash='scan';$('whoCard').scrollIntoView({behavior:'smooth'});return watchAddr({addr,size:TYPES[t][0],access:'write',timeout_ms:10000},$('whoInfo'),$('whoRes'))}
function watchForm(){const a=$('bAcc').value;return watchAddr({addr:$('bAddr').value.trim(),is_rva:$('bRva').checked,size:a==='exec'?1:+$('bSize').value,access:a,timeout_ms:$('bSec').value*1000},$('bInfo'),$('bRes'))}

// Saved values: kept in this browser, one list for each title
const HEX=/^0x[0-9a-f]{1,16}$/i;
const watchKey=()=>'watch_'+G.title_id;
function watchGet(){try{const l=JSON.parse(localStorage.getItem(watchKey())||'[]');return Array.isArray(l)?l.filter(w=>w&&HEX.test(w.a)&&TYPES[w.t]):[]}catch(e){return[]}}
function watchPut(l){localStorage.setItem(watchKey(),JSON.stringify(l));watchDraw()}
function watchAdd(addr,type,name){
  if(!G)return toast('Start a game first',true);
  addr=String(addr).trim();if(!HEX.test(addr))return toast('Type an address like 0x1234',true);
  const a=BigInt(addr),base=BigInt(G.image_base),img=a>=base&&a<base+BigInt(G.image_size||0);
  if(name===undefined){name=prompt('Name for this value:','');if(name===null)return}
  watchPut([...watchGet(),{n:name.trim()||'value',a:img?'0x'+(a-base).toString(16):addr,r:img,t:type,p:img?0:G.pid}]);toast('Saved under Memory');
}
const watchLive=w=>w.r||w.p===(G&&G.pid);
function watchDraw(){
  const l=G?watchGet():[];
  $('watchList').innerHTML=!l.length?'<div class="empty">'+(G?'Nothing saved for this game. Press Save next to a scan result.':'Start a game to see its list.')+'</div>':
    '<table><tr><th>Name</th><th>Where</th><th>Value now</th><th></th></tr>'+l.map((w,i)=>`<tr><td>${esc(w.n)}</td><td class="mono">${w.r?'image+':''}${esc(w.a)}</td><td class="mono" id="wv${i}">${watchLive(w)?'...':'<small>from an earlier start</small>'}</td><td class="act">${watchLive(w)?`<button class="sm" onclick="watchDo(${i},'set')">Change</button> <button class="sm" onclick="watchDo(${i},'freeze')">Freeze</button> <button class="sm" onclick="watchDo(${i},'who')">Who writes it?</button> `:''}<button class="sm bad" onclick="watchDo(${i},'del')">Remove</button></td></tr>`).join('')+'</table>';
  watchRead();
}
let watchBusy=false;
async function watchRead(){
  if(!G||watchBusy||busy)return;
  const l=watchGet(),on=l.map((w,i)=>[w,i]).filter(([w])=>watchLive(w)).slice(0,100);if(!on.length)return;
  watchBusy=true;
  const r=await api('/mem/batch',{ops:on.map(([w])=>({op:'read',addr:w.a,is_rva:!!w.r,len:TYPES[w.t][0]}))},'POST',true);
  watchBusy=false;
  if(r.ok)r.data.results.forEach((x,k)=>{const c=$('wv'+on[k][1]);if(c)c.textContent=x.ok?decodeValue(on[k][0].t,x.hex):'cannot be read'});
}
async function watchDo(i,op){
  const l=watchGet(),w=l[i];if(!w)return;
  if(op==='del'){if(confirm('Remove "'+w.n+'" from the list?')){l.splice(i,1);watchPut(l)}return}
  const addr=w.r?'0x'+(BigInt(G.image_base)+BigInt(w.a)).toString(16):w.a;
  if(op==='who')return who(addr,w.t);
  const v=prompt(op==='set'?'New value:':'Keep it at this value:',$('wv'+i).textContent);
  if(v===null||v.trim()==='')return;
  let hex;try{if(isNaN(Number(v)))throw 0;hex=encodeValue(w.t,v.trim())}catch(e){return toast('That is not a valid number',true)}
  if((await api(op==='set'?'/mem/write':'/mem/freeze',{addr,hex})).ok)toast(op==='set'?'Value changed':'Frozen. Remove it under Patches & Plugins.');
}
function save(name,text){const a=document.createElement('a'),u=URL.createObjectURL(new Blob([text]));a.href=u;a.download=name;a.click();setTimeout(()=>URL.revokeObjectURL(u),5000)}
function watchExport(){if(!G)return toast('Start a game first',true);save(G.title_id+'-values.json',JSON.stringify({title_id:G.title_id,app_ver:G.app_ver,values:watchGet().filter(w=>w.r).map(w=>({name:w.n,offset:w.a,type:w.t}))},null,2));toast('Saved the values inside the image. Others change at every start.')}
$('wFile').onchange=async()=>{
  const f=$('wFile').files[0];$('wFile').value='';if(!f||!G)return f&&toast('Start a game first',true);
  try{
    const d=JSON.parse(await f.text());
    if(d.title_id!==G.title_id)return toast('This list is for '+d.title_id,true);
    const add=(d.values||[]).filter(v=>HEX.test(v.offset)&&TYPES[v.type]).map(v=>({n:String(v.name||'value').slice(0,80),a:v.offset,r:true,t:v.type,p:0}));
    watchPut([...watchGet(),...add]);toast(add.length+' values added'+(d.app_ver!==G.app_ver?'. They were made for version '+d.app_ver:''),d.app_ver!==G.app_ver);
  }catch(e){toast('Not a list of values',true)}
};

// Code page
async function loadHooks(){
  const r=await api('/hook/list',undefined,'GET',true),h=((r.data||{}).hooks||[]).filter(x=>x.active);
  $('hookList').innerHTML=h.length?'<table><tr><th>Name</th><th>Kind</th><th>Address</th><th></th></tr>'+h.map(x=>`<tr><td>${esc(x.name)}</td><td>${esc(x.mode)}</td><td class="mono">${esc(x.target)}</td><td class="act"><button class="sm" onclick="hookDel(${Number(x.id)})">Remove</button></td></tr>`).join('')+'</table>':'<div class="empty">No active hooks.</div>';
}
async function hookAdd(){
  const v=$('hVal').value.trim(),mode=$('hMode').value;
  if(!HEX.test($('hAddr').value.trim()))return toast('Type the offset like 0x1234',true);
  if(v===''||isNaN(Number(v)))return toast('Type a number to return',true);
  const r=await api('/hook/install',{name:$('hName').value.trim()||'webui',addr:$('hAddr').value.trim(),is_rva:true,mode,[mode==='ret_int'?'value':'float_val']:Number(v)});
  if(r.ok){toast('Hook installed');loadHooks()}
}
async function hookDel(id){if((await api('/hook/remove',{id})).ok)toast('Original bytes restored');loadHooks()}
async function loadModules(){
  const r=await api('/proc/modules');if(!r.ok)return;
  $('modTab').innerHTML='<table><tr><th>Module</th><th>Base</th><th>Size</th></tr>'+r.data.modules.map(m=>`<tr><td>${esc(m.name)}</td><td class="mono">${esc(m.base)}</td><td>${size(m.size)}</td></tr>`).join('')+'</table>';
}
async function loadThreads(){
  const r=await api('/debug/threads');if(!r.ok)return;
  $('modTab').innerHTML='<table><tr><th>Thread</th><th>At</th><th>Stack</th></tr>'+r.data.threads.map(t=>`<tr><td>${esc(t.lwpid)}</td><td class="mono">${t.rva==='0x0'?esc(t.rip)+' (system)':'image+'+esc(t.rva)}</td><td class="mono">${esc(t.rsp)}</td></tr>`).join('')+'</table>';
}
function filterRows(id,q){q=q.toLowerCase();document.querySelectorAll('#'+id+' tr').forEach((t,i)=>{if(i)t.hidden=!t.textContent.toLowerCase().includes(q)})}

// Files page
const size=n=>n<1024?n+' B':n<1048576?(n/1024).toFixed(1)+' KB':n<1073741824?(n/1048576).toFixed(1)+' MB':(n/1073741824).toFixed(2)+' GB';
const QUICK=['/data','/data/mods','/data/homebrew','/data/user/patches','/data/ps5_mod_env','/data/ps5_mod_env/crashes','/mnt/usb0'];
$('fQuick').innerHTML=QUICK.map(q=>`<button class="sm" onclick="filesGo('${q}')">${q}</button>`).join('');
let fileDir='/data',fileList=[],fileOpen='';
const join=n=>(fileDir==='/'?'':fileDir)+'/'+n;
const mayWrite=()=>/^\/(data|mnt\/usb0)(\/|$)/.test(fileDir);
async function filesGo(path){
  const r=await api('/fs?path='+encodeURIComponent(path.trim()||'/data'),undefined,'GET');
  if(!r.ok||!r.data.entries)return;
  fileDir=r.data.path;fileList=r.data.entries.sort((a,b)=>b.is_dir-a.is_dir||a.name.localeCompare(b.name));
  $('fPath').value=fileDir;$('fFind').value='';
  $('fList').innerHTML='<table><tr><th>Name</th><th>Size</th><th></th></tr>'+fileList.map((f,i)=>`<tr><td><a onclick="fileClick(${i})">${f.is_dir?'&#128193; ':''}${esc(f.name)}</a></td><td>${f.is_dir?'':size(f.size)}</td><td class="act">${f.is_dir?'':`<button class="sm" onclick="fileGet(${i})">Download</button> `}${mayWrite()?`<button class="sm bad" onclick="fileDel(${i})">Delete</button>`:''}</td></tr>`).join('')+'</table>'+(fileList.length?'':'<div class="empty">This folder is empty.</div>');
}
function filesUp(){filesGo(fileDir.replace(/\/[^/]*$/,'')||'/')}
function fileClick(i){const f=fileList[i];f.is_dir?filesGo(join(f.name)):fileView(join(f.name))}
async function fileRaw(path,extra){
  const r=await fetch('/fs?path='+encodeURIComponent(path)+(extra||''),{headers:{'X-API-Key':apiKey}});
  if(!r.ok){let h='';try{h=(await r.json()).hint}catch(e){}toast(h||'Could not read the file',true);return null}
  return r;
}
async function fileGet(i){
  const f=fileList[i];if(f.size>32*1048576)return toast('Over 32 MB: download it over FTP (port 1337)',true);
  const r=await fileRaw(join(f.name));if(r)save(f.name,await r.blob());
}
async function fileView(path){
  const pic=/\.(png|jpe?g)$/i.test(path),r=await fileRaw(path,pic?'':'&tail=2000');if(!r)return;
  fileOpen=path;$('fViewCard').hidden=false;$('fViewName').textContent=path;$('fImg').style.display=pic?'block':'none';$('fView').hidden=pic;
  if(pic)$('fImg').src=URL.createObjectURL(await r.blob());
  else{
    const u=new Uint8Array(await r.arrayBuffer());
    $('fView').textContent=u.slice(0,4096).includes(0)?'Not a text file ('+size(Number(r.headers.get('X-File-Size')||u.length))+'). First bytes: '+[...u.slice(0,64)].map(x=>x.toString(16).padStart(2,'0')).join(' '):new TextDecoder().decode(u);
    $('fView').scrollTop=1e9;
  }
  $('fViewCard').scrollIntoView({behavior:'smooth'});
}
async function fileDel(i){
  const f=fileList[i];if(!confirm('Delete '+join(f.name)+'? This cannot be undone.'+(f.is_dir?' Only empty folders can be deleted.':'')))return;
  const r=await api('/fs?path='+encodeURIComponent(join(f.name)),undefined,'DELETE');if(r.ok)toast('Deleted '+f.name);filesGo(fileDir);
}
$('fUp').onchange=async()=>{
  const l=[...$('fUp').files];$('fUp').value='';
  for(const f of l){
    if(fileList.some(x=>x.name===f.name)&&!confirm(f.name+' is already there. Replace it?'))continue;
    toast('Uploading '+f.name+'...');
    if((await api('/fs?path='+encodeURIComponent(join(f.name)),f,'PUT')).ok)toast('Uploaded '+f.name);
  }
  filesGo(fileDir);
};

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
async function loadCrashList(){
  const d='/data/ps5_mod_env/crashes',r=await api('/fs?path='+d,undefined,'GET',true);
  const l=((r.data||{}).entries||[]).map(e=>/^crash_(\d+)_(\w+)\.json$/.exec(e.name)).filter(Boolean).sort((a,b)=>b[1]-a[1]).slice(0,10);
  $('crashList').innerHTML=l.length?'<table><tr><th>Earlier reports</th><th>Game</th><th></th></tr>'+l.map(m=>`<tr><td>${esc(new Date(+m[1]).toLocaleString())}</td><td>${esc(gameName(m[2]))}</td><td class="act"><button class="sm" onclick="location.hash='files';fileView('${d}/${m[0]}')">View</button></td></tr>`).join('')+'</table>':'';
}
async function loadCrash(){
  loadCrashList();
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
  if(r&&r.ok)$('dockOpen').hidden=r.data.mode==='os_virtual_pad';
  if(r&&r.ok)$('padSvg').classList.toggle('off',r.data.mode!=='os_virtual_pad');
  if(r&&r.ok)$('padState').textContent=$('dockState').textContent=r.data.mode==='os_virtual_pad'?'Connected':r.data.user_has_pad?'Closed: the real controller was taken back with PS':'Closed';
}
async function padOpen(){
  $('padState').textContent='Opening...';
  const r=await api('/pad/open',{again:true});
  if(r.ok)toast(r.data.opened?'Virtual controller open':'Could not open it: '+r.data.detail,!r.data.opened);
  padRefresh();
}
async function padClose(){await api('/pad/close',{});padRefresh()}
async function padReset(){$('padState').textContent='Reconnecting...';const r=await api('/pad/reset',{again:true});if(r.ok)toast('Reconnected');padRefresh()}
async function tvSend(){
  const m=$('tvMsg').value.trim();if(!m)return toast('Write a text first',true);
  if((await api('/console/toast',{msg:m})).ok){$('tvMsg').value='';toast('Sent to the TV')}
}
async function refreshHome(){if(G)return toast('Close the game first',true);if((await api('/console/refresh_home',{})).ok)toast('The home screen is loading again')}
async function macroRun(){
  let m;try{m=JSON.parse($('macro').value)}catch(e){return toast('The steps are not valid JSON: '+e.message,true)}
  const r=await api('/pad/macro',m);if(!r.ok)return;
  const o=$('macroOut');o.hidden=false;o.textContent='Running...';
  for(let i=0;i<120;i++){
    const s=await api('/pad/macro/status?id='+encodeURIComponent(r.data.id)+'&wait=5',undefined,'GET',true);
    o.textContent=JSON.stringify(s.data,null,2);
    if(!s.ok||s.data.state!=='running')break;
  }
  padRefresh();
}
async function macroStop(){if((await api('/pad/macro/cancel',{})).ok)toast('Stopped')}
const KEYS={ArrowUp:0x10,ArrowDown:0x40,ArrowLeft:0x80,ArrowRight:0x20,Enter:0x4000,Backspace:0x2000,f:0x8000,r:0x1000,q:0x400,e:0x800,o:0x8};
const STICK={w:{ly:0},s:{ly:255},a:{lx:0},d:{lx:255}};
let keyBusy=false;
document.onkeydown=async e=>{
  if(!$('padKb').checked||($('dock').hidden&&location.hash!=='#console')||e.ctrlKey||e.altKey||e.metaKey||/^(TEXTAREA|SELECT)$/.test(e.target.tagName)||(e.target.tagName==='INPUT'&&e.target.type!=='checkbox'))return;
  const k=e.key.length===1?e.key.toLowerCase():e.key,s=STICK[k],b=KEYS[k];if(!s&&!b)return;
  e.preventDefault();if(keyBusy||(e.repeat&&b===0x4000))return;
  keyBusy=true;try{await padKey(b||0,s?250:100,s)}finally{keyBusy=false}
};
function padShow(mask,on){for(const g of document.querySelectorAll('#padSvg [data-k]'))if(mask&&+g.dataset.k===mask)g.classList.toggle('down',on)}
// Sticks: while one is dragged its position is sent again and again, each time held a little longer than a request takes
const SPOS={lx:128,ly:128,rx:128,ry:128};let stickOn=false;
async function stickLoop(){
  if(stickOn)return;stickOn=true;
  try{while(Object.values(SPOS).some(v=>v!==128)){if(!await padKey(0,200,{...SPOS}))break;await new Promise(z=>setTimeout(z,60))}}finally{stickOn=false}
}
for(const g of document.querySelectorAll('#padSvg .k')){
  const go=()=>padKey(+g.dataset.k,+g.dataset.h||120,g.dataset.l2?{l2:255}:g.dataset.r2?{r2:255}:undefined);
  g.onclick=go;g.onkeydown=e=>{if((e.key==='Enter'||e.key===' ')&&!$('padKb').checked){e.preventDefault();go()}};
}
for(const g of document.querySelectorAll('#padSvg .stick')){
  const s=g.dataset.s,cap=g.querySelector('.cap');let from=null,moved=false;
  const put=(x,y)=>{cap.setAttribute('transform','translate('+x*16+' '+y*16+')');SPOS[s+'x']=Math.round(128+x*(x>0?127:128));SPOS[s+'y']=Math.round(128+y*(y>0?127:128))};
  g.onpointerdown=e=>{from=[e.clientX,e.clientY];moved=false;g.setPointerCapture(e.pointerId)};
  g.onpointermove=e=>{
    if(!from)return;
    const k=$('padSvg').getBoundingClientRect().width/640*36;let x=(e.clientX-from[0])/k,y=(e.clientY-from[1])/k;const d=Math.hypot(x,y);
    if(!moved&&d<.15)return;
    moved=true;if(d>1){x/=d;y/=d}put(x,y);stickLoop();
  };
  const end=e=>{if(!from)return;from=null;put(0,0);if(!moved&&e.type==='pointerup')padKey(+g.dataset.k)};
  g.onpointerup=end;g.onpointercancel=end;
  g.onkeydown=e=>{if((e.key==='Enter'||e.key===' ')&&!$('padKb').checked){e.preventDefault();padKey(+g.dataset.k)}};
}
async function padKey(mask,hold,more){
  padShow(mask,true);
  let ok=false;
  try{ok=await padSend(mask,hold,more)}finally{padShow(mask,false)}
  return ok;
}
async function padSend(mask,hold,more){
  const r=await api('/pad/inject',{buttons:mask,hold_ms:hold||120,...more});
  const open=r.ok&&!(r.data&&r.data.vpad&&r.data.vpad.mode!=='os_virtual_pad');
  if(r.ok&&!open){toast('Open the virtual controller first',true);padRefresh()}
  return open;
}
async function takeShot(){
  const st=await api('/pad/status',undefined,'GET',true);
  if(!st||!st.ok||st.data.mode!=='os_virtual_pad'){
    const o=await api('/pad/open',{again:true});if(!o.ok||!o.data.opened)return;
  }
  toast('Taking a screenshot...');
  await api('/pad/inject',{buttons:1,hold_ms:1200});
  setTimeout(()=>{location.hash='home';shot();padRefresh()},3500);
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
  $('storage').innerHTML='<table><tr><th>Drive</th><th>Free</th><th>Total</th></tr>'+((r.data||{}).storage||[]).map(s=>`<tr><td class="mono">${esc(s.mount)}</td><td>${size(s.free_mb*1048576)}</td><td>${size(s.total_mb*1048576)}</td></tr>`).join('')+'</table>';
}
async function power(op){
  if(!confirm((op==='reboot'?'Restart':'Turn off')+' the PS5 now?'))return;
  api('/console/'+op,{},'POST',true);toast('Command sent');
}
async function loadLogs(){
  const r=await api(`/logs?source=${encodeURIComponent($('lSrc').value)}&filter=${encodeURIComponent($('lRx').value)}&tail=200`,undefined,'GET',true);
  if(!r.ok)return;
  const o=$('logOut'),end=o.scrollHeight-o.scrollTop-o.clientHeight<40;
  const bad=/error|fail|fatal|fault|crash|signal|panic|refused|denied/i,only=$('lBad').checked;
  o.innerHTML=(r.data.entries||[]).map(e=>`[${e.source}] ${e.msg}${e.repeat>1?' (x'+e.repeat+')':''}`).filter(t=>!only||bad.test(t)).map(t=>bad.test(t)?'<span class="bad2">'+esc(t)+'</span>':esc(t)).join('\n');
  if(end)o.scrollTop=o.scrollHeight;
}
$('lSrc').onchange=$('lRx').onchange=$('lBad').onchange=loadLogs;

async function start(){
  await loadApps();await refresh();tabs();padRefresh();
  if(started)return;started=true;
  setInterval(()=>{if(!document.hidden&&!busy&&$('lock').style.display!=='flex')refresh()},5000);
  setInterval(()=>{if(!document.hidden&&location.hash==='#memory')watchRead()},1000);
  setInterval(()=>{if(!document.hidden&&location.hash==='#logs'&&$('lAuto').checked)loadLogs()},2000);
}
tabs();
start();
</script>
</body>
</html>)HTML";

} // namespace ps5mod
