// The phone held sideways: shape of the pictures, clicks, screen keyboard, back to upright.
//   node turn_test.mjs <empty work dir>      (needs host.exe and ..\plugin\browser.asi; about 30 s)
import { spawn, execFileSync } from 'node:child_process'; import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname.slice(1)), dir = path.resolve(process.argv[2]), PORT = 8806, DBG = 9406, B = `http://localhost:${PORT}`, at = (...p) => path.join(dir, ...p), sleep = ms => new Promise(r => setTimeout(r, ms));
fs.mkdirSync(at('scripts', '.data'), { recursive: true }); fs.writeFileSync(at('keys'), '');
fs.copyFileSync(path.join(here, 'host.exe'), at('host.exe')); fs.copyFileSync(path.join(here, '..', 'plugin', 'browser.asi'), at('browser.asi'));
const web = http.createServer((q, s) => { s.setHeader('content-type', 'text/html'); s.end(q.url == '/frame' ? `<body style="margin:0"><input id=x style="width:90%;height:80px"><script>x.oninput=()=>parent.postMessage(x.value,'*')</script>` :
    `<!doctype html><title>T${q.url}</title><meta name=viewport content="width=device-width"><body style="margin:0"><style>input,textarea,button,iframe{display:block;height:50px;width:95%;box-sizing:border-box;border:1px solid;margin:0}</style>
<input id=i><button id=b>x</button><input id=c type=checkbox><iframe src="http://127.0.0.1:${PORT}/frame"></iframe><div style="height:300px"></div><form id=f onsubmit="sent=1;return false"><input id=low></form><script>sent=0;fr='';if(location.pathname=='/auto')i.focus();onmessage=e=>fr=e.data;ua=${JSON.stringify(q.headers['user-agent'] ?? '')}</script>`); }).listen(PORT);
const out = fs.openSync(at('host.log'), 'w'), log = () => fs.readFileSync(at('host.log'), 'utf8');
const host = spawn(at('host.exe'), ['browser.asi', '90000'], { cwd: dir, stdio: ['ignore', out, out], env: { ...process.env, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${DBG} --remote-allow-origins=*` } });
let seq = 0, fails = 0; const st = { active: true, want: 1, bwant: 1, kwant: 1, sid: 't' + Date.now(), q: [], cam: false };
const save = () => fs.writeFileSync(at('scripts', '.data', 'browser.json'), JSON.stringify({ ipc: st })), cmd = c => { st.q = [...st.q, `${++seq} ${c}`].slice(-20); save(); };
const pump = setInterval(() => { try { let ch = 0; for (const [k, n] of [['want', 'frame'], ['bwant', 'bar'], ['kwant', 'kb']]) while (fs.existsSync(at('scripts', 'browser', `${n}_${st[k]}.jpg`))) { fs.copyFileSync(at('scripts', 'browser', `${n}_${st[k]}.jpg`), at(n + '.jpg')); st[k]++; ch = 1; } if (ch) save(); } catch { } }, 20);  // a picture can be in use for a moment
const check = (n, ok, i) => { console.log((ok ? 'ok   ' : 'FAIL ') + n + (i === undefined ? '' : '  ' + JSON.stringify(i))); if (!ok) fails++; };
const call = async (t, method, params) => { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r, x) => { ws.onopen = r; ws.onerror = x; }); const p = new Promise(r => ws.onmessage = e => r(JSON.parse(e.data))); ws.send(JSON.stringify({ id: 1, method, params })); const r = await Promise.race([p, sleep(4000)]); ws.close(); return r?.result; };
const ev = async (t, x) => (await call(t, 'Runtime.evaluate', { expression: x, awaitPromise: true, returnByValue: true }))?.result?.value;
const pages = async () => (await (await fetch(`http://127.0.0.1:${DBG}/json`)).json()).filter(t => t.type == 'page');
const V = {}; async function find() { for (const t of await pages()) { const k = await ev(t, 'typeof upd=="function"?"bar":typeof hit=="function"?"kb":/^http/.test(location.protocol)?"tab":"menu"'); V[k] = t; } }
const tap = async (sel, t = 'tab') => { const r = await ev(V[t], `(()=>{const r=(${sel}).getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()`); cmd(`click ${Math.round(r[0] * 1.75)} ${Math.round(r[1] * 1.75 + (t == 'bar' ? 0 : 120))}`); await sleep(700); };
const go = async u => { await ev(V.bar, `P(${JSON.stringify('go\t' + B + u)})`); await sleep(1000); await find(); }, val = x => ev(V.tab, x), post = async m => { await ev(V.bar, `P(${JSON.stringify(m)})`); await sleep(900); };
const size = k => execFileSync('python', ['-c', 'import sys\nfrom PIL import Image\nprint(*Image.open(sys.argv[1]).size)', at(k + '.jpg')]).toString().trim();
let w = ''; clearInterval(pump);
const pump2 = setInterval(() => { try { let ch = 0; for (const [k, n] of [['want', 'frame'], ['bwant', 'bar'], ['kwant', 'kb']]) { const f = at('scripts', 'browser', `${n}_${w}${st[k]}.jpg`); if (fs.existsSync(f)) { fs.copyFileSync(f, at(n + '.jpg')); st[k]++; ch = 1; } } if (ch) save(); } catch { } }, 20);
const turned = () => log().match(/browser_turn (\{.*\})/g)?.at(-1);
try {
    save(); for (let i = 0; i < 80 && !log().includes('webview ready'); i++) await sleep(250); await sleep(1500); await find(); await go('/a');
    check('upright', size('frame') == '690 1086' && size('bar') == '690 120', size('frame'));
    const see = () => val(`[screen.orientation.type,screen.orientation.angle,window.orientation,screen.width,screen.height,matchMedia('(orientation: landscape)').matches].join()`);
    check('website: upright phone', await see() == 'portrait-primary,0,0,394,689,false', await see());
    await ev(V.tab, `EV=[];screen.orientation.addEventListener('change',()=>EV.push('change'));window.onorientationchange=()=>EV.push('on'+orientation)`);
    cmd('turn 1'); await sleep(700); check('website: told about the turn', await see() == 'landscape-primary,90,90,689,394,true' && await val('EV.sort().join()') == 'change,on90', [await see(), await val('EV.join()')]);
    await ev(V.bar, `P('go\\thttp://127.0.0.1:${PORT}/b')`); await sleep(1200); await find(); check('another site knows it from the start', (await see()).startsWith('landscape-primary,90,90,689'), await see());
    await post('new'); await go('/c'); check('new tab too', (await see()).startsWith('landscape-primary,90,90,689'), await see()); await post('close\t1'); await find();
    cmd('turn 0'); await sleep(700); await find(); check('and back', (await see()).startsWith('portrait-primary,0,0,394'), await see()); await go('/a');
    for (const round of [1, 2]) {
        await tap('w', 'bar'); check('button: event', turned()?.includes('true'), turned()); w = 'w'; await sleep(1200);
        check('sideways pictures', size('frame') == '1206 570' && size('bar') == '1206 120', [size('frame'), size('bar')]); check('page is wide', await val('innerWidth') > 680, await val('innerWidth'));
        fs.copyFileSync(at('frame.jpg'), at('wide_frame.jpg')); fs.copyFileSync(at('bar.jpg'), at('wide_bar.jpg'));
        const was = await val('c.checked'); await tap('c'); check('click hits', await val('c.checked') != was);
        cmd('click 1100 160'); await sleep(900); check('click far right: text field, keyboard opens', log().match(/browser_kb (\{.*\})/g)?.at(-1).includes('"open":true')); await sleep(500); check('keyboard is wide', size('kb') == '1206 300', size('kb')); fs.copyFileSync(at('kb.jpg'), at('wide_kb.jpg'));
        const r = await ev(V.kb, `(()=>{const r=[...document.querySelectorAll('b')].find(b=>b.dataset.a=='=p').getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()`), had = await val('i.value');
        cmd(`key ${Math.round(r[0] * 1.75)} ${Math.round(r[1] * 1.75 + 390)}`); await sleep(400); check('key types', await val('i.value') == had + 'p', await val('i.value'));
        await tap('w', 'bar'); check('back: event', turned()?.includes('false')); w = ''; await sleep(1200); check('upright again', size('frame') == '690 1086' && size('bar') == '690 120', size('frame'));
    }
    const until = async (x, ms = 8000) => { for (const end = Date.now() + ms; Date.now() < end;) { if (await val(x)) break; await sleep(200); } await sleep(900); };  // Chromium has a pause after leaving fullscreen
    for (const on of [0, 1]) {  // fullscreen: no address bar, Back leaves it, the menu brings the bar back
        cmd('turn ' + on); w = on ? 'w' : ''; await sleep(1200); await go('/full'); const [W, H] = on ? [1206, 690] : [690, 1206];
        await ev(V.tab, `b.onclick=()=>document.fullscreenElement?hit=1:document.documentElement.requestFullscreen();hit=0`); await ev(V.tab, `document.body.requestFullscreen().then(()=>free=1,()=>free=0)`); await sleep(300); check('not without a click', await val('free') === 0); await tap('b'); w += 'f'; await until('!!document.fullscreenElement');
        check('fullscreen: event, whole screen', turned()?.includes('"full":true') && size('frame') == `${W} ${H}` && await val('!!document.fullscreenElement'), [turned(), size('frame')]);
        const r = await ev(V.tab, `(()=>{const r=b.getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()`); cmd(`click ${Math.round(r[0] * 1.75)} ${Math.round(r[1] * 1.75)}`); await sleep(600); check('clicks hit without the bar', await val('hit') == 1);
        cmd('home'); w = on ? 'w' : ''; await sleep(1000); await sleep(800); fs.copyFileSync(at('frame.jpg'), at(`menu-${on ? 'side' : 'up'}.jpg`)); for (const t of await pages()) if (await ev(t, 'typeof D') == 'object') check('hub fits, no scrollbar', await ev(t, 'innerWidth==document.documentElement.clientWidth&&document.documentElement.scrollHeight<=innerHeight+1&&bm.offsetWidth==bm.clientWidth&&dock.getBoundingClientRect().bottom<=innerHeight+1')); check('menu has the bar', turned()?.includes('"full":false') && size('frame') == `${W} ${H - 120}`, size('frame')); cmd('home'); w += 'f'; await sleep(1000); check('and back', size('frame') == `${W} ${H}`, size('frame'));
        const url = await val('location.href'); cmd('back'); w = on ? 'w' : ''; await sleep(1000); check('Back leaves fullscreen, same page', size('frame') == `${W} ${H - 120}` && !await val('!!document.fullscreenElement') && await val('location.href') == url, size('frame'));
    }
    await go('/a'); await ev(V.tab, `document.body.insertAdjacentHTML('afterbegin','<b id=run></b>');setInterval(()=>run.textContent=performance.now(),15)`);  // a page that never stands still
    for (const on of [0, 1, 0, 1]) { cmd('turn ' + on); w = on ? 'w' : ''; await sleep(900); const n = st.want; await sleep(500); check('moving page goes on after a turn', st.want > n + 2, st.want - n); }
    if (process.argv[3] != 'offline') {
        await ev(V.bar, `P('go\\thttps://m.youtube.com/watch?v=dQw4w9WgXcQ')`); await sleep(3500); await find();
        await ev(V.tab, `document.cookie='SOCS=CAI;domain=.youtube.com;path=/;secure;max-age=9999'`); await ev(V.tab, 'location.reload()'); await sleep(7000); await find();  // no cookie question
        for (const n of [1, 2]) {
            cmd('click 600 400'); await sleep(800); await tap(`document.querySelector('.fullscreen-icon')`); w = 'wf'; await until('!!document.fullscreenElement');
            check('YouTube fullscreen button ' + n, size('frame') == '1206 690' && await val('!!document.fullscreenElement'), size('frame')); const v = await val(`(()=>{const r=document.querySelector('video').getBoundingClientRect();return [r.left,innerWidth-r.right,r.top,innerHeight-r.bottom].map(Math.round)})()`); check('video fits and is centred', v[0] >= -1 && v[2] >= -1 && Math.abs(v[0] - v[1]) < 8 && Math.abs(v[2] - v[3]) < 8, v); fs.copyFileSync(at('frame.jpg'), at('yt.jpg'));
            cmd('back'); w = 'w'; await sleep(1000); check('Back: still on the video', size('frame') == '1206 570' && (await val('location.href')).includes('watch'));
        }
    }
    cmd('turn 0'); await sleep(500); cmd('turn 1'); await sleep(300); cmd('turn 1'); await sleep(300); check('command sets, does not flip', turned()?.includes('true')); cmd('turn 0'); await sleep(300); check('command off', turned()?.includes('false'));
} finally { clearInterval(pump2); fs.writeFileSync(at('stop'), ''); await Promise.race([new Promise(r => host.on('exit', r)), sleep(8000)]); host.kill(); web.close(); console.log(fails ? fails + ' FAILED' : 'all good'); process.exit(fails ? 1 : 0); }
