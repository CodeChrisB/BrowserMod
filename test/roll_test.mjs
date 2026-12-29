// File uploads: a website's file input opens the camera roll with the phone's photos (made-up ones here), never a Windows dialog.
//   node roll_test.mjs <empty work dir>      (needs host.exe, ..\plugin\browser.asi and Python with Pillow; about 20 s)
import { spawn, execFileSync } from 'node:child_process'; import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname.slice(1)), dir = path.resolve(process.argv[2]), PORT = 8799, DBG = 9399, at = (...p) => path.join(dir, ...p), sleep = ms => new Promise(r => setTimeout(r, ms));
fs.mkdirSync(at('scripts', '.data'), { recursive: true }); fs.mkdirSync(at('data', 'TITLE', 'storage'), { recursive: true }); fs.writeFileSync(at('keys'), '');
fs.copyFileSync(path.join(here, 'host.exe'), at('host.exe')); fs.copyFileSync(path.join(here, '..', 'plugin', 'browser.asi'), at('browser.asi'));
execFileSync('python', ['-c', `import io,os,struct,sys
from PIL import Image
d=sys.argv[1]
for i,c in enumerate(['red','lime','blue','yellow','cyan']):
    b=io.BytesIO(); Image.new('RGB',(536,536),c).save(b,'JPEG'); j=b.getvalue(); h=b'ASAV'+bytes(380)+b'JPEG'+bytes(4)+struct.pack('<I',len(j))
    f=d+'/GA811_%d'%i; open(f,'wb').write(h+j+bytes(5000)+b'{}'); os.utime(f,(1.7e9+i,1.7e9+i))
open(d+'/GA811_90','wb').write(b'ASAV'+bytes(380)+b'JPEG'+bytes(4)+struct.pack('<I',0xfffffff0)+b'\\xff\\xd8'+bytes(50))
open(d+'/GA811_91','wb').write(b'x'*10); open(d+'/GA411_0','wb').write(b'ASAV')`, at('data', 'TITLE', 'storage')]);
const web = http.createServer((q, s) => { s.setHeader('content-type', 'text/html'); s.end(`<!doctype html><meta name=viewport content="width=device-width"><body style="margin:0"><input id=a type=file accept="image/*" style="display:block;height:100px;width:100%;font-size:30px"><input id=b type=file multiple style="display:block;height:100px;width:100%;font-size:30px"><script>n=0;onchange=()=>n++;
const read=async i=>Promise.all([...i.files].map(async f=>{const b=await createImageBitmap(f),c=new OffscreenCanvas(9,9).getContext('2d');c.drawImage(b,0,0);return [f.name,f.type,b.width,[...c.getImageData(4,4,1,1).data].slice(0,3).map(v=>v>128?1:0).join('')]}))</script>`); }).listen(PORT);
const out = fs.openSync(at('host.log'), 'w');
const host = spawn(at('host.exe'), ['browser.asi', '60000'], { cwd: dir, stdio: ['ignore', out, out], env: { ...process.env, BROWSER_ROLL_DIR: at('data'), WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${DBG} --remote-allow-origins=*` } });
let seq = 0, fails = 0; const st = { active: true, want: 1, bwant: 1, sid: 't' + Date.now(), q: [], cam: false };
const save = () => fs.writeFileSync(at('scripts', '.data', 'browser.json'), JSON.stringify({ ipc: st })), cmd = c => { st.q = [...st.q, `${++seq} ${c}`].slice(-20); save(); };
const check = (n, ok, i) => { console.log((ok ? 'ok   ' : 'FAIL ') + n + (i === undefined ? '' : '  ' + JSON.stringify(i))); if (!ok) fails++; };
const call = async (t, method, params) => { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r); const p = new Promise(r => ws.onmessage = e => r(JSON.parse(e.data))); ws.send(JSON.stringify({ id: 1, method, params })); const r = await Promise.race([p, sleep(8000)]); ws.close(); return r?.result; };
const ev = async (t, x) => (await call(t, 'Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }))?.result?.value;
const eq = (a, b) => JSON.stringify(a) == JSON.stringify(b);
try {
    save(); for (let i = 0; i < 60 && !fs.readFileSync(at('host.log'), 'utf8').includes('webview ready'); i++) await sleep(250); await sleep(1500);
    const pages = async () => (await (await fetch(`http://127.0.0.1:${DBG}/json`)).json()).filter(t => t.type == 'page');
    let bar, tab, roll; for (const t of await pages()) { const k = await ev(t, 'typeof upd=="function"?1:typeof hit=="function"?0:location.host?2:3'); if (k == 1) bar = t; if (k == 2) tab = t; if (k == 3) roll = t; }
    await ev(bar, `P('go\\thttp://localhost:${PORT}/')`); await sleep(1500);
    // Taps like the phone's cursor (CSS px * 1.75, below the 120 px bar).
    const tap = async (t, sel) => { const r = await ev(t, `(()=>{const r=document.querySelector('${sel}').getBoundingClientRect();return [r.x+r.width/3,r.y+r.height/2]})()`); cmd(`click ${Math.round(r[0] * 1.75)} ${Math.round(r[1] * 1.75 + 120)}`); await sleep(1100); };
    const open = () => ev(roll, `document.querySelector('h2')?.firstChild.textContent=='Camera roll'&&bar?1:document.querySelector('h2')?.firstChild.textContent`).catch(() => ''), title = () => ev(bar, 'last.host');
    await tap(tab, '#a'); await sleep(600);
    check('the file input opens the camera roll', await title() == 'Camera roll', await title());
    check('all good photos, newest first, broken files left out', eq(await ev(roll, `D.n`), [4, 3, 2, 1, 0].map(i => `GTA_GA811_${i}.jpg`)), await ev(roll, 'D.n'));
    check('pictures load', await ev(roll, `[...document.images].every(i=>i.naturalWidth==536)`));
    fs.writeFileSync(at('roll.png'), Buffer.from((await call(roll, 'Page.captureScreenshot', {})).data, 'base64'));
    await tap(roll, '#g img:nth-child(3)');
    check('one tap sends the photo', eq(await ev(tab, 'read(a)'), [['GTA_GA811_2.jpg', 'image/jpeg', 536, '001']]) && await ev(tab, 'n') == 1, await ev(tab, 'read(a)')); check('back on the page', await title() == 'localhost:' + PORT, await title());
    await tap(tab, '#b'); await sleep(600); await tap(roll, '#g img:nth-child(1)'); await tap(roll, '#g img:nth-child(5)');
    fs.writeFileSync(at('roll2.png'), Buffer.from((await call(roll, 'Page.captureScreenshot', {})).data, 'base64')); await tap(roll, '#ok');
    check('several photos', eq((await ev(tab, 'read(b)')).map(x => x[3]), ['011', '100']), await ev(tab, 'read(b)'));
    fs.rmSync(at('data', 'TITLE', 'storage', 'GA811_4')); await tap(tab, '#a'); await sleep(600);
    check('deleted on the phone: gone here too', (await ev(roll, 'D.n')).length == 4 && !fs.existsSync(at('browser_data', 'camera_roll', 'GTA_GA811_4.jpg')));
    await tap(roll, '#no'); check('cancel keeps the page as it was', await title() == 'localhost:' + PORT && await ev(tab, 'n') == 2 && await ev(tab, 'a.files[0].name') == 'GTA_GA811_2.jpg');
    cmd('home'); await sleep(900); check('the menu is still the menu', await title() === '' && await ev(roll, 'typeof D.hist') == 'object');
    check('websites cannot read the roll', await ev(tab, `fetch('https://camera-roll.invalid/GTA_GA811_2.jpg').then(()=>'read',()=>'no')`) == 'no'); check('no other file dialog', await ev(tab, 'typeof showOpenFilePicker') == 'undefined');
} catch (e) { check('run', false, String(e.stack)); }
fs.writeFileSync(at('stop'), ''); await Promise.race([new Promise(r => host.on('exit', r)), sleep(8000)]); if (host.exitCode === null) host.kill();
check('clean unload', host.exitCode === 0); web.close(); console.log(fails ? fails + ' FAILED' : 'all ok'); process.exit(fails ? 1 : 0);
