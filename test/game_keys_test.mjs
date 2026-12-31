// "Keyboard plays the page" (Menu > Controls): outside text fields keys go to the page held down / let go, text fields still type.
//   node game_keys_test.mjs <empty work dir>      (needs host.exe and ..\plugin\browser.asi; about 20 s)
import { spawn } from 'node:child_process'; import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname.slice(1)), dir = path.resolve(process.argv[2]), PORT = 8811, DBG = 9411, B = `http://localhost:${PORT}`, at = (...p) => path.join(dir, ...p), sleep = ms => new Promise(r => setTimeout(r, ms));
fs.mkdirSync(at('scripts', '.data'), { recursive: true }); fs.writeFileSync(at('keys'), '');
fs.copyFileSync(path.join(here, 'host.exe'), at('host.exe')); fs.copyFileSync(path.join(here, '..', 'plugin', 'browser.asi'), at('browser.asi'));
const web = http.createServer((q, s) => { s.setHeader('content-type', 'text/html'); s.end(`<!doctype html><title>G</title><body style="margin:0;height:2000px"><input id=i style="width:90%;height:60px"><script>k=[];onkeydown=e=>{if(e.target==document.body)k.push('d'+e.code)};onkeyup=e=>{if(e.target==document.body)k.push('u'+e.code)}</script>`); }).listen(PORT);
const out = fs.openSync(at('host.log'), 'w'), log = () => fs.readFileSync(at('host.log'), 'utf8');
const host = spawn(at('host.exe'), ['browser.asi', '60000'], { cwd: dir, stdio: ['ignore', out, out], env: { ...process.env, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${DBG} --remote-allow-origins=*` } });
let seq = 0, fails = 0; const st = { active: true, want: 1, bwant: 1, kwant: 1, sid: 't' + Date.now(), q: [], cam: false };
const save = () => fs.writeFileSync(at('scripts', '.data', 'browser.json'), JSON.stringify({ ipc: st })), cmd = c => { st.q = [...st.q, `${++seq} ${c}`].slice(-20); save(); };
const check = (n, ok, i) => { console.log((ok ? 'ok   ' : 'FAIL ') + n + (i === undefined ? '' : '  ' + JSON.stringify(i))); if (!ok) fails++; };
const call = async (t, method, params) => { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r, x) => { ws.onopen = r; ws.onerror = x; }); const p = new Promise(r => ws.onmessage = e => r(JSON.parse(e.data))); ws.send(JSON.stringify({ id: 1, method, params })); const r = await Promise.race([p, sleep(4000)]); ws.close(); return r?.result; };
const ev = async (t, x) => (await call(t, 'Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }))?.result?.value;
const pages = async () => (await (await fetch(`http://127.0.0.1:${DBG}/json`)).json()).filter(t => t.type == 'page');
const V = {}; async function find() { for (const t of await pages()) { const k = await ev(t, 'typeof upd=="function"?"bar":typeof hit=="function"?"kb":/^http/.test(location.protocol)?"tab":"menu"'); V[k] = t; } }
const arrows = () => +(log().match(/browser_keys \{"arrows":(\d+)\}/g)?.at(-1).match(/\d+/)[0] ?? -1);
const hold = async (vks, ms = 300) => { fs.writeFileSync(at('keys'), vks); await sleep(ms); fs.writeFileSync(at('keys'), ''); await sleep(300); };
try {
    save(); for (let i = 0; i < 80 && !log().includes('webview ready'); i++) await sleep(250); await sleep(1500); await find();
    await ev(V.bar, `P(${JSON.stringify('go\t' + B + '/g')})`); await sleep(1500); await find();
    await ev(V.bar, `P('gamekeys')`); await sleep(400);
    check('switch on: Luau gets 16 (+ all arrows, + block)', arrows() == 31, arrows());
    cmd('click 600 1000'); await sleep(600);
    await ev(V.tab, 'k=[]'); await hold('38', 500); await hold('87 32');
    const k = await ev(V.tab, 'k.join()'); check('arrow and W + space go to the page held and let go', k == 'dArrowUp,uArrowUp,dKeyW,dSpace,uKeyW,uSpace' || k == 'dArrowUp,uArrowUp,dSpace,dKeyW,uSpace,uKeyW', k);
    check('the page did not scroll', await ev(V.tab, 'scrollY') == 0, await ev(V.tab, 'scrollY'));
    const r = await ev(V.tab, '(()=>{const r=i.getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()'); cmd(`click ${Math.round(r[0] * 1.75)} ${Math.round(r[1] * 1.75 + 120)} m`); await sleep(700);
    check('text field: normal typing bits', (arrows() & 16) == 0 && (arrows() & 8) == 8, arrows());
    await hold('65 66'); check('text field still types', await ev(V.tab, 'i.value') != '', await ev(V.tab, 'i.value'));
    await ev(V.bar, `P('gamekeys')`); await sleep(400); cmd('click 600 1000'); await sleep(600); check('switch off: arrows move the cursor again', arrows() == 0, arrows());
} catch (e) { check('error ' + e, false); }
host.kill(); web.close(); console.log(fails ? `${fails} FAILED` : 'all ok'); process.exit(fails ? 1 : 0);
