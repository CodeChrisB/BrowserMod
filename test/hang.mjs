// node hang.mjs <dir> <dbgport>: does the phone picture come back after a page hung?
import fs from 'fs'; import path from 'path'; import http from 'http'; import { spawn } from 'child_process';
const [dir, port] = [path.resolve(process.argv[2]), +process.argv[3]], sleep = ms => new Promise(r => setTimeout(r, ms));
const web = http.createServer((q, s) => { s.setHeader('content-type', 'text/html');
  s.end(q.url === '/hang' ? '<h1>hang</h1><script>setTimeout(()=>{for(;;);},700)</script>' : '<h1 id=a></h1><script>setInterval(()=>a.textContent=performance.now(),30)</script>'); }).listen(port + 100);
fs.mkdirSync(path.join(dir, 'scripts', '.data'), { recursive: true });
const st = { active: true, want: 0, bwant: 0, sid: 't', q: [] }, save = () => fs.writeFileSync(path.join(dir, 'scripts', '.data', 'browser.json'), JSON.stringify({ ipc: st }));
const out = fs.openSync(path.join(dir, 'log.txt'), 'w');
const host = spawn(path.join(dir, 'host.exe'), ['browser.asi', '45000'], { cwd: dir, stdio: ['ignore', out, out], env: { ...process.env, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${port} --remote-allow-origins=*` } });
let frames = 0;
const pump = setInterval(() => { const f = k => path.join(dir, 'scripts', 'browser', k + '.jpg'); let ch = false;
  while (fs.existsSync(f('frame_' + st.want))) { st.want++; frames++; ch = true; } while (fs.existsSync(f('bar_' + st.bwant))) { st.bwant++; ch = true; } if (ch) save(); }, 20);
const list = async () => (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
async function say(t, method, params) { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r);
  const p = new Promise(r => ws.onmessage = r); ws.send(JSON.stringify({ id: 1, method, params })); await Promise.race([p, sleep(1500)]); ws.close(); }
const count = async ms => { const a = frames; await sleep(ms); return frames - a; };
try {
  save(); let l = []; for (let i = 0; i < 60 && l.filter(t => t.type === 'page').length < 3; i++) { await sleep(250); l = await list().catch(() => []); }
  await sleep(1000); l = (await list()).filter(t => t.type === 'page'); let ui = null;
  for (const t of l) { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r);
    const has = await new Promise(r => { ws.onmessage = e => r(JSON.parse(e.data).result?.result?.value); ws.send(JSON.stringify({ id: 1, method: 'Runtime.evaluate', params: { expression: 'document.documentElement.outerHTML.length' } })); }); ws.close(); if (has > 500) ui ??= t; }
  const go = u => say(ui, 'Runtime.evaluate', { expression: `chrome.webview.postMessage(${JSON.stringify('go\t' + u)})` }), cmd = m => say(ui, 'Runtime.evaluate', { expression: `chrome.webview.postMessage(${JSON.stringify(m)})` });
  await go(`http://127.0.0.1:${port + 100}/anim`); await sleep(1000); console.log('normal page, frames in 2 s:', await count(2000));
  await go(`http://localhost:${port + 100}/hang`); await sleep(2000); console.log('page hung,   frames in 2 s:', await count(2000));
  await go(`http://127.0.0.1:${port + 100}/anim`); await sleep(5000); console.log('other site after hang, frames in 2 s:', await count(2000));
  let lost = 0; for (let i = 0; i < 5; i++) { await cmd('new'); await sleep(500); await go(`http://127.0.0.1:${port + 100}/anim`); await sleep(500); await cmd('close\t1'); await sleep(200); await cmd('tab\t0'); await sleep(300); }
  await sleep(2500); console.log('after closing 5 tabs mid-picture, frames in 2 s:', await count(2000));
} catch (e) { console.log('test error', e.message); }
clearInterval(pump); fs.writeFileSync(path.join(dir, 'stop'), ''); await Promise.race([new Promise(r => host.on('exit', r)), sleep(6000)]); if (host.exitCode === null) { console.log('host had to be killed'); host.kill(); }
console.log(fs.readFileSync(path.join(dir, 'log.txt'), 'utf8').trim().split(/\r?\n/).slice(-6).join(' | ')); process.exit(0);
