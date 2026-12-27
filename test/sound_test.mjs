// Sound rules: SOUND_JS and "only the open tab, only while the browser is open". Needs no internet and makes no noise (silent clip).
//   node sound_test.mjs <empty work dir>      (needs host.exe and ..\plugin\browser.asi; about 25 s)
import { spawn } from 'node:child_process'; import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname.slice(1)), dir = path.resolve(process.argv[2]), PORT = 8796, DBG = 9396, at = (...p) => path.join(dir, ...p), sleep = ms => new Promise(r => setTimeout(r, ms));
fs.mkdirSync(at('scripts', '.data'), { recursive: true }); fs.rmSync(at('stop'), { force: true }); fs.writeFileSync(at('keys'), '');
fs.copyFileSync(path.join(here, 'host.exe'), at('host.exe')); fs.copyFileSync(path.join(here, '..', 'plugin', 'browser.asi'), at('browser.asi'));
// The clip is a canvas + silent audio stream; "site" mutes every clip before it plays, like Instagram.
const page = `<!doctype html><meta name=viewport content="width=device-width"><body style="margin:0"><video id=v style="width:100%;height:300px"></video><button id=b style="font-size:40px">mute</button><p id=p style="font-size:40px">x</p><script>
const c=document.createElement('canvas');c.width=c.height=64;setInterval(()=>c.getContext('2d').fillRect(0,0,9,9),50);const a=new AudioContext(),s=c.captureStream(20);s.addTrack(a.createMediaStreamDestination().stream.getAudioTracks()[0]);
v.srcObject=s;v.muted=true;v.play();b.onclick=()=>v.muted=!v.muted;next=()=>{v.pause();v.muted=true;v.play()}</script>`;
const web = http.createServer((q, s) => { s.setHeader('content-type', 'text/html'); s.end(page); }).listen(PORT);
const out = fs.openSync(at('host.log'), 'w');
const host = spawn(at('host.exe'), ['browser.asi', '60000'], { cwd: dir, stdio: ['ignore', out, out], env: { ...process.env, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${DBG} --remote-allow-origins=* --host-resolver-rules="MAP *.tiktok.com 127.0.0.1:${PORT},MAP other.test 127.0.0.1:${PORT}" --disable-features=HttpsUpgrades,HttpsFirstBalancedModeAutoEnable` } });
let seq = 0, fails = 0; const st = { active: true, want: 1, bwant: 1, sid: 't' + Date.now(), q: [], cam: false };
const save = () => fs.writeFileSync(at('scripts', '.data', 'browser.json'), JSON.stringify({ ipc: st })), cmd = c => { st.q = [...st.q, `${++seq} ${c}`].slice(-20); save(); };
const check = (n, ok, i) => { console.log((ok ? 'ok   ' : 'FAIL ') + n + (i === undefined ? '' : '  ' + JSON.stringify(i))); if (!ok) fails++; };
const ev = async (t, x) => { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r); const p = new Promise(r => ws.onmessage = e => r(JSON.parse(e.data))); ws.send(JSON.stringify({ id: 1, method: 'Runtime.evaluate', params: { expression: x, awaitPromise: true, returnByValue: true } })); const r = await p; ws.close(); return r.result?.result?.value; };
try {
    save(); for (let i = 0; i < 60 && !fs.readFileSync(at('host.log'), 'utf8').includes('webview ready'); i++) await sleep(250); await sleep(1500);
    let bar, tab; for (const t of await (await fetch(`http://127.0.0.1:${DBG}/json`)).json()) if (t.type == 'page') { const k = await ev(t, 'typeof upd=="function"?1:location.host?2:3'); if (k == 1) bar = t; if (k == 2) tab = t; }
    const go = async u => { await ev(bar, `P(${JSON.stringify('go\t' + u)})`); await sleep(2000); }, muted = () => ev(tab, 'v.muted'), tap = async id => { const r = await ev(tab, `(()=>{const r=${id}.getBoundingClientRect();return [r.x+20,r.y+20]})()`); cmd(`click ${Math.round(r[0] * 1.75)} ${Math.round(r[1] * 1.75 + 120)}`); await sleep(1200); };
    await go('http://www.tiktok.com/a'); check('muted and playing before the first tap', await ev(tab, 'v.muted&&!v.paused'), await ev(tab, 'location.href'));
    await tap('p'); check('the first tap turns the sound on', await ev(tab, '!v.muted&&!v.paused'));
    await ev(tab, 'next()'); await sleep(500); check('the next clip has sound too', await ev(tab, '!v.muted&&!v.paused'));
    await tap('b'); check('the mute button mutes', await muted()); await ev(tab, 'next()'); await sleep(500); check('and the next clip stays muted', await muted());
    await tap('b'); check('the button turns it on again', !(await muted())); await ev(tab, 'next()'); await sleep(500); check('and the next clip has sound', !(await muted()));
    await ev(tab, `document.body.insertAdjacentHTML('beforeend','<div style="height:900px"></div><video id=w style="width:100%;height:300px"></video>');w.srcObject=v.srcObject;w.muted=true;w.play();v.muted=false;0`); await sleep(500);
    check('two clips play, the one on screen is heard', await ev(tab, '!v.muted&&w.muted&&!v.paused&&!w.paused'));
    await ev(tab, 'w.scrollIntoView({block:"center"});v.muted=false;0'); await sleep(500); check('scrolled: only the new one is heard', await ev(tab, 'v.muted&&!w.muted'), await ev(tab, '[v.muted,w.muted]'));
    await go('http://other.test/'); await tap('p'); check('other sites are left alone', await muted());
} catch (e) { check('run', false, String(e.stack)); }
fs.writeFileSync(at('stop'), ''); await Promise.race([new Promise(r => host.on('exit', r)), sleep(8000)]); if (host.exitCode === null) host.kill();
check('clean unload', host.exitCode === 0); console.log(fails ? fails + ' FAILED' : 'all ok'); process.exit(fails ? 1 : 0);
