// Things a browser normally shows in windows of its own (nobody can see those on the phone), crashes and restarts.
//   node popup_test.mjs <empty work dir>      (needs host.exe and ..\plugin\browser.asi; about 1 min)
import { spawn, execFileSync } from 'node:child_process'; import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname.slice(1)), dir = path.resolve(process.argv[2]), PORT = 8808, DBG = 9408, at = (...p) => path.join(dir, ...p), sleep = ms => new Promise(r => setTimeout(r, ms));
const NAME = `vb-test-${Date.now()}.bin`, saved = path.join(process.env.USERPROFILE, 'Downloads', NAME);
fs.mkdirSync(at('scripts', '.data'), { recursive: true }); fs.writeFileSync(at('keys'), '');
fs.copyFileSync(path.join(here, 'host.exe'), at('host.exe')); fs.copyFileSync(path.join(here, '..', 'plugin', 'browser.asi'), at('browser.asi'));
const web = http.createServer((q, s) => {
    if (q.url == '/file') { s.setHeader('content-disposition', `attachment; filename=${NAME}`); s.setHeader('content-type', 'application/octet-stream'); return s.end('hello'); }
    s.setHeader('content-type', 'text/html'); if (q.url == '/csp') s.setHeader('content-security-policy', "default-src 'none'; script-src 'unsafe-inline'");
    s.end(`<!doctype html><title>T${q.url}</title><meta name=viewport content="width=device-width"><body style="margin:0"><style>body>*{display:block;height:60px;width:100%}</style>
<select id=a><option>one<option disabled>two<optgroup label=G><option value=3>three</optgroup></select><button id=al onclick="alert('hello <b>there</b>');r='alerted'">alert</button>
<button id=co onclick="r=confirm('sure?')">confirm</button><button id=pr onclick="r=prompt('name?','Bob')">prompt</button><a id=dl href=/file>file</a>
<dialog id=dg><select id=ds><option>x<option>y</select></dialog><script>r=0;ch=[];oninput=e=>ch.push('i'+e.target.value);onchange=e=>ch.push('c'+e.target.value)</script>`); }).listen(PORT);
let seq = 0, fails = 0, host, tab, bar, menu; const st = { active: true, want: 1, bwant: 1, sid: 't' + Date.now(), q: [], cam: false };
const save = () => fs.writeFileSync(at('scripts', '.data', 'browser.json'), JSON.stringify({ ipc: st })), cmd = c => { st.q = [...st.q, `${++seq} ${c}`].slice(-20); save(); };
const check = (n, ok, i) => { console.log((ok ? 'ok   ' : 'FAIL ') + n + (i === undefined ? '' : '  ' + JSON.stringify(i))); if (!ok) fails++; };
const call = async (t, method, params) => { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r, x) => { ws.onopen = r; ws.onerror = x; }); const p = new Promise(r => ws.onmessage = e => r(JSON.parse(e.data))); ws.send(JSON.stringify({ id: 1, method, params })); const r = await Promise.race([p, sleep(1500)]); ws.close(); return r?.result; };
const ev = async (t, x) => (await call(t, 'Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }))?.result?.value;
const log = () => fs.readFileSync(at('host.log'), 'utf8');
const pages = async () => (await (await fetch(`http://127.0.0.1:${DBG}/json`)).json()).filter(t => t.type == 'page');
async function find() { tab = bar = menu = null; for (const t of await pages()) { if (t.url.startsWith('http')) { tab ??= t; continue; } const k = await ev(t, 'typeof upd=="function"?1:typeof hit=="function"?3:2'); if (k == 1) bar = t; else if (k == 2) menu ??= t; } }
async function start() {
    fs.rmSync(at('stop'), { force: true }); const out = fs.openSync(at('host.log'), 'w'); save();
    host = spawn(at('host.exe'), ['browser.asi', '120000'], { cwd: dir, stdio: ['ignore', out, out], env: { ...process.env, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${DBG} --remote-allow-origins=*` } });
    for (let i = 0; i < 60 && !log().includes('webview ready'); i++) await sleep(250); await sleep(2000); await find();
}
async function stop() { fs.writeFileSync(at('stop'), ''); await Promise.race([new Promise(r => host.exitCode === null ? host.on('exit', r) : r()), sleep(8000)]); if (host.exitCode === null) host.kill(); return host.exitCode === 0; }
const shot = async (t, n) => { const d = (await call(t, 'Page.captureScreenshot', {}))?.data; if (d) fs.writeFileSync(at(n + '.png'), Buffer.from(d, 'base64')); };
// Taps like the phone's cursor (CSS px * 1.75; the bar is the first 120 px).
const tap = async (t, x) => { const r = await ev(t, `(()=>{const r=(${x}).getBoundingClientRect();return [r.x+r.width/3,r.y+r.height/2]})()`); if (!r) return check('nothing to tap: ' + x, false); cmd(`click ${Math.round(r[0] * 1.75)} ${Math.round(r[1] * 1.75 + (t === bar ? 0 : 120))}`); await sleep(1000); };
const go = async u => { await ev(bar, `P('go\\thttp://localhost:${PORT}${u}')`); await sleep(1200); await find(); };
const opt = i => `document.querySelector('[data-vb-pick]').shadowRoot.querySelectorAll('[data-i]')[${i}]`;
try {
    await start(); await go('/');
    for (const u of ['/', '/csp']) {
        await go(u); await tap(tab, 'a'); await shot(tab, 'select');
        await tap(tab, opt(1)); check(u + ' a disabled entry does nothing', await ev(tab, 'a.selectedIndex') == 0);
        await tap(tab, opt(2)); check(u + ' dropdown: tap picks, page is told', await ev(tab, 'a.value+ch') == '3i3,c3', await ev(tab, 'a.value+ch')); check(u + ' list is gone', !await ev(tab, `!!document.querySelector('[data-vb-pick]')`));
    }
    await ev(tab, 'dg.showModal()'); await tap(tab, 'ds'); await tap(tab, opt(1)); check('dropdown in a modal dialog', await ev(tab, 'ds.value') == 'y');
    await go('/');
    const yes = `document.querySelector('#ok')`, no = `document.querySelector('#no')`;
    await tap(tab, 'al'); await shot(menu, 'alert'); await tap(menu, yes); check('alert', await ev(tab, 'r') == 'alerted', await ev(tab, 'r'));
    await tap(tab, 'co'); await shot(menu, 'confirm'); await tap(menu, yes); check('confirm OK', await ev(tab, 'r') === true);
    await tap(tab, 'co'); await tap(menu, no); check('confirm Cancel', await ev(tab, 'r') === false);
    await tap(tab, 'co'); cmd('back'); await sleep(900); check('Back = Cancel', await ev(tab, 'r') === false && await ev(bar, 'last.menu') == 0);
    await tap(tab, 'pr'); await tap(menu, `document.querySelector('input')`); await ev(menu, `document.querySelector('input').value='Eve'`); await shot(menu, 'prompt'); await tap(menu, yes); check('prompt', await ev(tab, 'r') == 'Eve', await ev(tab, 'r'));
    await tap(tab, 'co'); st.active = false; save(); await sleep(600); check('closing the browser answers', await ev(tab, 'r') === false); st.active = true; save(); await sleep(400);
    await tap(tab, 'co'); await tap(menu, `document.querySelector('#mute')`); await ev(tab, 'r=5'); await tap(tab, 'co'); check('no more messages from this page', await ev(tab, 'r') === false && await ev(bar, 'last.menu') == 0);
    check('location: answered no', await ev(tab, `new Promise(r=>navigator.geolocation.getCurrentPosition(()=>r('yes'),e=>r('no'+e.code)))`) == 'no1');
    check('notifications: answered no', await ev(tab, `Notification.requestPermission()`) == 'denied');
    await go('/'); await tap(tab, 'dl'); await sleep(500); check('download waits for an answer', !fs.existsSync(saved) && await ev(bar, 'p.style.display') == 'flex', await ev(bar, 'p.textContent')); await shot(bar, 'download');
    await tap(bar, 'no'); await sleep(500); check('Block: no file', !fs.existsSync(saved));
    await tap(tab, 'dl'); await tap(bar, 'ok'); await sleep(1500); check('Allow: file saved', fs.existsSync(saved) && fs.readFileSync(saved, 'utf8') == 'hello');
    await ev(tab, 'r=99'); await call(tab, 'Page.crash', {}); await sleep(2500); await find(); check('crashed page comes back', await ev(tab, 'r') === 0);
    await ev(bar, `P('new')`); await sleep(2500); await go('/two'); await ev(bar, `P('tab\\t0')`); await sleep(1800);
    check('unloads', await stop());
    st.active = false; await start(); check('restart: nothing loads before the browser is opened', !(await pages()).some(t => t.url.includes('localhost')));
    st.active = true; save(); await sleep(2000); await find(); let l = (await pages()).filter(t => t.url.includes('localhost'));
    check('restart: same page', l.length == 1 && l[0].url.endsWith(PORT + '/') && await ev(bar, 'last.tabs') == 2, l.map(t => t.url));
    cmd('home'); await sleep(900); for (const t of await pages()) if (await ev(t, 'typeof D') == 'object') menu = t;
    check('names of sleeping tabs', JSON.stringify(await ev(menu, 'D.tabs.map(t=>t[0])')) == '["T/","T/two"]', await ev(menu, 'D.tabs')); cmd('home'); await sleep(500);
    await ev(bar, `P('tab\\t1')`); await sleep(1500); check('the other tab loads when chosen', (await pages()).some(t => t.url.endsWith('/two')));
    const pid = execFileSync('powershell', ['-NoProfile', '-Command', `(Get-CimInstance Win32_Process -Filter "ParentProcessId=${host.pid} and Name='msedgewebview2.exe'").ProcessId`]).toString().trim();
    if (/^\d+$/.test(pid)) process.kill(+pid); await sleep(6000); await find().catch(() => { }); check('the whole engine died: browser is back with its tabs', !!tab && tab.url.endsWith('/two') && await ev(bar, 'last.tabs') == 2, tab?.url);
} catch (e) { check('run', false, String(e.stack)); }
check('clean unload', await stop()); fs.rmSync(saved, { force: true }); web.close(); console.log(fails ? fails + ' FAILED' : 'all ok'); process.exit(fails ? 1 : 0);
