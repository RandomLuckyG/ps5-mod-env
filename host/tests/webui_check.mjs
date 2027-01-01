// Browser test of the WebUI: starts headless Chrome (CHROME_PATH or the default Windows path), logs in with the PIN, walks all eight pages,
// fails on any JavaScript error or HTTP error after login, and writes screenshots (home, mods-full, logs-full, ...; the game list shows only the running title) to the folder given as argument.
// Needs Node 22+ (built-in WebSocket) and Chrome. Usage: PS5_HOST=<ip> PS5_PIN=<pin> node host/tests/webui_check.mjs <outdir>   (host and PIN only from the environment)
import { spawn } from 'node:child_process';
import { mkdirSync, writeFileSync, mkdtempSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const HOST = process.env.PS5_HOST, PIN = process.env.PS5_PIN, OUT = process.argv[2];
mkdirSync(OUT, { recursive: true });
const sleep = ms => new Promise(r => setTimeout(r, ms));
const profile = mkdtempSync(join(tmpdir(), 'webui-check-'));
const chrome = spawn(process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe',
  ['--headless=new', '--remote-debugging-port=9333', `--user-data-dir=${profile}`, '--hide-scrollbars', '--no-first-run', '--disable-gpu', 'about:blank'],
  { stdio: 'ignore' });
let ws, id = 0; const pending = new Map(); const problems = []; const results = [];
const send = (method, params = {}) => new Promise((res, rej) => { const i = ++id; pending.set(i, { res, rej }); ws.send(JSON.stringify({ id: i, method, params })); });
const ev = async expr => { const r = await send('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true }); if (r.exceptionDetails) throw new Error(r.exceptionDetails.text + ' ' + (r.exceptionDetails.exception?.description || '')); return r.result.value; };
const check = (name, ok, detail = '') => { results.push({ name, ok, detail }); console.log((ok ? 'PASS ' : 'FAIL ') + name + (detail ? '  [' + detail + ']' : '')); };

try {
  let list;
  for (let i = 0; i < 50; i++) { try { list = await (await fetch('http://127.0.0.1:9333/json')).json(); if (list.find(t => t.type === 'page')) break; } catch {} await sleep(200); }
  const page = list.find(t => t.type === 'page');
  ws = new WebSocket(page.webSocketDebuggerUrl);
  await new Promise(r => (ws.onopen = r));
  ws.onmessage = m => {
    const d = JSON.parse(m.data);
    if (d.id && pending.has(d.id)) { const p = pending.get(d.id); pending.delete(d.id); d.error ? p.rej(new Error(d.error.message)) : p.res(d.result); return; }
    if (d.method === 'Runtime.exceptionThrown') problems.push('JS exception: ' + (d.params.exceptionDetails.exception?.description || d.params.exceptionDetails.text).split('\n')[0]);
    if (d.method === 'Runtime.consoleAPICalled' && d.params.type === 'error') problems.push('console.error: ' + d.params.args.map(a => a.value ?? a.description).join(' ').slice(0, 150));
    if (d.method === 'Network.responseReceived' && d.params.response.status >= 400 && !String(d.params.response.url).includes('/favicon')) problems.push('HTTP ' + d.params.response.status + ' ' + new URL(d.params.response.url).pathname);
  };
  await send('Runtime.enable'); await send('Network.enable'); await send('Page.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 1300, height: 810, deviceScaleFactor: 1, mobile: false });
  const base = `http://${HOST}:9500/`;
  await send('Page.navigate', { url: base }); await sleep(2500);
  check('login screen is shown before the PIN is entered', await ev(`getComputedStyle(document.getElementById('lock')).display!=='none'`));
  // type the PIN into the real form and submit it
  await ev(`document.getElementById('pin').value=${JSON.stringify(PIN)};document.getElementById('pinForm').requestSubmit();true`);
  await sleep(4000);
  check('correct PIN unlocks the page', await ev(`getComputedStyle(document.getElementById('lock')).display==='none'`));
  check('wrong PIN is refused', await (async () => {
    await send('Page.navigate', { url: base }); await sleep(1500);
    await ev(`localStorage.removeItem('ps5key');true`); await send('Page.reload'); await sleep(2000);
    await ev(`document.getElementById('pin').value='000000';document.getElementById('pinForm').requestSubmit();true`); await sleep(2500);
    const shown = await ev(`getComputedStyle(document.getElementById('lock')).display!=='none'`);
    const msg = await ev(`document.getElementById('pinErr').textContent`);
    return shown && /wrong/i.test(msg);
  })());
  await ev(`document.getElementById('pin').value=${JSON.stringify(PIN)};document.getElementById('pinForm').requestSubmit();true`); await sleep(4000);

  problems.length = 0;   // only errors after the final successful login count (the wrong-PIN test makes 401s on purpose)
  const version = (await (await fetch(base + 'health')).json()).data.version;
  check('sidebar shows the version of the daemon', await ev(`document.getElementById('ver').textContent`) === 'v' + version, version);
  // only the running title in the pictures: they are published, the rest of the library is private
  const all = await ev(`document.querySelectorAll('#games button').length`);
  await ev(`document.getElementById('appFind').value=G?G.title_id:'none';drawApps();true`); await sleep(1500);
  check('home: the search leaves the running game, with its icon', await ev(`document.querySelectorAll('#games button').length===1&&!!document.querySelector('#games img')`), all + ' titles');
  const tabs = [['home', 'Home'], ['scan', 'Scanner'], ['memory', 'Memory'], ['code', 'Code'], ['files', 'Files'], ['mods', 'Patches'], ['console', 'Console'], ['logs', 'Logs']];
  const leak = {};
  // a saved value in the game's image: read live, survives a reload
  await ev(`location.hash='#memory';localStorage.removeItem(watchKey());watchAdd(G.image_base,'u32','First bytes of the program');true`); await sleep(2500);
  check('memory: a saved value is stored as an offset and read live', await ev(`/image\\+0x0/.test(document.getElementById('watchList').innerText)&&/^\\d+$/.test(document.getElementById('wv0').textContent)`), await ev(`document.getElementById('wv0').textContent`));
  await ev(`document.getElementById('mAddr').value='0x0';document.getElementById('mRva').checked=true;view();true`);
  await ev(`filesGo('/data/ps5_mod_env').then(()=>fileView('/data/ps5_mod_env/firmware_check.txt'));loadModules();true`); await sleep(2500);
  check('files: a folder is listed and a text file opens', await ev(`document.querySelectorAll('#fList tr').length>3&&document.getElementById('fView').textContent.length>50`));
  check('code: modules are listed', await ev(`/eboot\\.bin/.test(document.getElementById('modTab').innerText)`));
  check('files: the filter hides other rows', await ev(`(()=>{const f=document.getElementById('fFind');f.value='crashes';f.oninput();const n=[...document.querySelectorAll('#fList tr')].filter(t=>!t.hidden).length;f.value='';f.oninput();return n===2})()`));
  await ev(`document.getElementById('fViewCard').hidden=true;true`);
  for (const [t] of tabs) {
    await ev(`location.hash='#${t}';true`); await sleep(3000);
    // the pictures are published: no other titles of the library, no kernel log
    if (t === 'logs') { await ev(`document.getElementById('lSrc').value='daemon';document.getElementById('lRx').value='ready|Launched|hook|patch|backup';loadLogs();document.querySelectorAll('#crashList tr').forEach((r,i)=>{if(i&&!r.textContent.includes(gameName(G.title_id)))r.remove()});true`); await sleep(1000); }
    const on = await ev(`document.getElementById('${t}').classList.contains('on')`);
    const stuck = await ev(`[...document.querySelectorAll('#${t} .empty')].filter(e=>/^Loading/.test(e.textContent)).length`);
    check(`page ${t}: opens and nothing is stuck on "Loading..."`, on && stuck === 0, `visible=${on} stuck=${stuck}`);
    const txt = await ev(`document.body.innerText`);
    leak[t] = txt.includes(HOST) || txt.includes(PIN);
    const shot = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(OUT, `${t}.png`), Buffer.from(shot.data, 'base64'));
    if (t !== 'scan') {   // full-height picture of the whole page
      const h = Math.min(2200, await ev(`Math.max(810, document.querySelector('main').scrollHeight + 40)`));
      await send('Emulation.setDeviceMetricsOverride', { width: 1300, height: h, deviceScaleFactor: 1, mobile: false }); await sleep(600);
      const full = await send('Page.captureScreenshot', { format: 'png' });
      writeFileSync(join(OUT, `${t}-full.png`), Buffer.from(full.data, 'base64'));
      await send('Emulation.setDeviceMetricsOverride', { width: 1300, height: 810, deviceScaleFactor: 1, mobile: false }); await sleep(400);
    }
  }
  console.log('pages whose text contains the console address or PIN (do NOT publish): ' + Object.entries(leak).filter(([, v]) => v).map(([k]) => k).join(', ') || 'none');

  // content checks
  await ev(`location.hash='#home';true`); await sleep(1500);
  check('home: a game is shown (not "Not connected")', !/Not connected/.test(await ev(`document.getElementById('gTitle').textContent`)), await ev(`document.getElementById('gTitle').textContent`));
  check('home: self-test button runs the daemon self-test', await (async () => { await ev(`[...document.querySelectorAll('#home button')].find(b=>/self-test/i.test(b.textContent)).click();true`); await sleep(6000); const t = await ev(`document.getElementById('home').innerText`); return /pass|ok/i.test(t); })());
  await ev(`location.hash='#mods';true`); await sleep(2500);
  const vfs = await ev(`document.getElementById('vfsState').textContent`), ph = await ev(`document.getElementById('phState').textContent`);
  check('mods: VFS card shows its state', /Off\.|Active|On,/.test(vfs), vfs.slice(0, 70));
  check('mods: plugin hooks card shows its state', /Off\.|On\./.test(ph), ph.slice(0, 70));
  check('mods: Apply / Remove buttons are disabled while the feature is off', await ev(`document.getElementById('vfsApplyBtn').disabled && document.getElementById('phClearBtn').disabled`));
  check('mods: mod package list is shown', await ev(`document.getElementById('pkgList').innerText.length>0`));
  await ev(`location.hash='#logs';true`); await sleep(2500);
  check('logs: crash card shows a state', (await ev(`document.getElementById('crashBox').innerText`)).length > 0, (await ev(`document.getElementById('crashBox').innerText`)).slice(0, 60));
  check('logs: live log has lines', (await ev(`document.getElementById('logOut').textContent`)).length > 20);
  await ev(`location.hash='#console';true`); await sleep(2500);
  await ev(`window.__toastBody=null;window.__api=api;api=async(p,b,...r)=>{if(p==='/console/toast'){window.__toastBody=b;return{ok:true,data:{}}}return window.__api(p,b,...r)};document.getElementById('tvMsg').value='hello';tvSend();true`); await sleep(300);
  check('console: a message for the TV is sent', (await ev(`window.__toastBody&&window.__toastBody.msg`)) === 'hello');
  await ev(`api=window.__api;true`);
  check('console: storage is listed', (await ev(`document.getElementById('console').innerText`)).length > 200);
  await ev(`location.hash='#scan';true`); await sleep(1500);
  check('scanner: scan form is present', await ev(`!!document.querySelector('#scan input, #scan button')`));
  await ev(`location.hash='#memory';true`); await sleep(1500);
  check('memory: viewer is present', await ev(`!!document.querySelector('#memory input, #memory button')`));

  await ev(`localStorage.removeItem(watchKey());true`);
  await ev(`location.hash='#scan';document.getElementById('sVal').value='1080';scan('new_exact');true`); await sleep(5000);
  check('scanner: a scan finishes', /matches/.test(await ev(`document.getElementById('sInfo').textContent`)), await ev(`document.getElementById('sInfo').textContent`));
  await ev(`localStorage.setItem('dock','');dock();true`); await sleep(1200);
  check('the controller floats on the other pages', await ev(`!!document.querySelector('#dock #padSvg')&&document.getElementById('padSvg').getBoundingClientRect().height>100`));
  writeFileSync(join(OUT, 'controller.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await ev(`location.hash='#console';true`); await sleep(600);
  check('and is part of the Console page there', await ev(`!!document.querySelector('#console #padSvg')&&document.getElementById('dock').hidden`));
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 800, deviceScaleFactor: 1, mobile: true });
  const wide = [];
  for (const [t] of tabs) { await ev(`location.hash='#${t}';true`); await sleep(500); if (await ev(`document.documentElement.scrollWidth>innerWidth+1`)) wide.push(t); }
  check('phone: no page is wider than the screen', wide.length === 0, wide.join(', '));
  await ev(`localStorage.removeItem('dock');true`); await sleep(500);
  const uniq = [...new Set(problems)];
  check('no JavaScript errors and no failed requests during the whole walk', uniq.length === 0, uniq.slice(0, 5).join(' | '));
} catch (e) {
  console.log('FAIL script error: ' + e.message);
  results.push({ name: 'script', ok: false, detail: e.message });
} finally {
  try { ws && ws.close(); } catch {}
  chrome.kill();
  const bad = results.filter(r => !r.ok).length;
  console.log(`RESULT: ${bad === 0 ? 'ALL PASS' : bad + ' FAILED'} (${results.length - bad}/${results.length})`);
  process.exit(bad ? 1 : 0);
}
