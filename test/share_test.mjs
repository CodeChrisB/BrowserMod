// Microphone names on a fresh page (Discord finds no microphone without them) and the phone screen as screen sharing.
//   node share_test.mjs <empty work dir>      (needs host.exe and ..\plugin\browser.asi; fake devices, own profile; about 35 s)
import { spawn } from 'node:child_process'; import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname.slice(1)), dir = path.resolve(process.argv[2]), PORT = 8797, DBG = 9397, B = 'http://localhost:' + PORT, at = (...p) => path.join(dir, ...p), sleep = ms => new Promise(r => setTimeout(r, ms));
fs.mkdirSync(at('scripts', '.data'), { recursive: true }); fs.mkdirSync(at('browser_data'), { recursive: true }); fs.rmSync(at('stop'), { force: true }); fs.writeFileSync(at('keys'), '');
fs.copyFileSync(path.join(here, 'host.exe'), at('host.exe')); fs.copyFileSync(path.join(here, '..', 'plugin', 'browser.asi'), at('browser.asi'));
fs.writeFileSync(at('browser_data', 'permissions.tsv'), `microphone ${B}\tallow\nmicrophone https://other.example\tallow\n`); fs.rmSync(at('browser_data', 'media.tsv'), { force: true });
const PAGE = `<!doctype html><meta name=viewport content="width=device-width"><title>share</title><body style="margin:0;background:#00f;height:3000px"><div id=m style="position:fixed;left:0;top:300px;width:60px;height:60px;background:#fff"></div><script>
let run=0;setInterval(()=>{if(run)m.style.left=(run++*7)%300+'px'},33);
async function look(track,ms){const r=new MediaStreamTrackProcessor({track}).readable.getReader(),c=new OffscreenCanvas(690,1206).getContext('2d',{willReadFrequently:true});let n=0,px,seen=new Set,t0=performance.now();
 while(performance.now()-t0<ms){const {value:f,done}=await r.read();if(done)break;n++;c.drawImage(f,0,0);px={w:f.displayWidth,h:f.displayHeight};f.close();const p=(x,y)=>[...c.getImageData(x,y,1,1).data].slice(0,3);px.bar=p(345,6);px.page=p(345,900);px.top=p(345,300);px.middle=p(345,480);
  const row=c.getImageData(0,120+330*1.75|0,690,1).data;let i=0;while(i<690&&row[i*4]<200)i++;seen.add(i)}r.cancel();return {fps:+(n/ms*1000).toFixed(1),moving:seen.size,...px}}
const mics=async()=>(await navigator.mediaDevices.enumerateDevices()).filter(d=>d.kind=='audioinput').map(d=>d.deviceId&&d.label);
</script>`;
const web = http.createServer((q, s) => { s.setHeader('content-type', 'text/html'); s.end(PAGE); }).listen(PORT);
const out = fs.openSync(at('host.log'), 'w'), log = () => fs.readFileSync(at('host.log'), 'utf8');
const host = spawn(at('host.exe'), ['browser.asi', '80000', 'game'], { cwd: dir, stdio: ['ignore', out, out], env: { ...process.env, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${DBG} --remote-allow-origins=* --use-fake-device-for-media-stream` } });
let seq = 0, fails = 0; const st = { active: true, want: 1, bwant: 1, sid: 't' + Date.now(), q: [], cam: false };
const save = () => fs.writeFileSync(at('scripts', '.data', 'browser.json'), JSON.stringify({ ipc: st })), cmd = c => { st.q = [...st.q, `${++seq} ${c}`].slice(-20); save(); }, set = x => { Object.assign(st, x); save(); };
const pump = setInterval(() => { let ch = 0; if (st.active) for (const [k, n] of [['want', 'frame'], ['bwant', 'bar']]) while (fs.existsSync(at('scripts', 'browser', `${n}_${st[k]}.jpg`))) { st[k]++; ch = 1; } if (ch) save(); }, 20);
const check = (n, ok, i) => { console.log((ok ? 'ok   ' : 'FAIL ') + n + (i === undefined ? '' : '  ' + JSON.stringify(i))); if (!ok) fails++; };
const near = (a, b) => a && a.every((v, i) => Math.abs(v - b[i]) < 14);
const ev = async (t, x, userGesture = true) => { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r); const p = new Promise(r => ws.onmessage = e => r(JSON.parse(e.data))); ws.send(JSON.stringify({ id: 1, method: 'Runtime.evaluate', params: { expression: x, awaitPromise: true, returnByValue: true, userGesture } })); const r = await Promise.race([p, sleep(12000)]); ws.close(); return r?.result?.result?.value; };
try {
    save(); for (let i = 0; i < 60 && !log().includes('webview ready'); i++) await sleep(250); await sleep(1500);
    let bar, tab, menu; const find = async () => { for (const t of await (await fetch(`http://127.0.0.1:${DBG}/json`)).json()) if (t.type == 'page') { const k = await ev(t, 'typeof upd=="function"?1:typeof D=="object"?2:location.host?3:0'); if (k == 1) bar = t; if (k == 2) menu = t; if (k == 3) tab = t; } }; await find();
    const press = async id => { await sleep(900); const b = await ev(bar, `(()=>{const r=document.getElementById('${id}').getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()`); cmd(`click ${Math.round(b[0] * 1.75)} ${Math.round(b[1] * 1.75)}`); await sleep(500); };
    const asked = () => ev(bar, `p.style.display=='flex'?h.textContent+' | '+k.textContent:''`), sign = () => ev(bar, 'r.textContent');
    const go = async () => { await ev(bar, `P(${JSON.stringify('go\t' + B + '/')})`); await sleep(1800); };

    // microphone
    await go(); let d = await ev(tab, 'mics()');
    check('allowed earlier: a fresh page sees the microphones by name', d?.filter(x => /^Fake/.test(x)).length > 1, d);
    check('the page knows it may record', await ev(tab, `navigator.permissions.query({name:'microphone'}).then(x=>x.state)`) == 'granted');
    check('microphone opens without a question', await ev(tab, `navigator.mediaDevices.getUserMedia({audio:true}).then(s=>{window.s=s;return s.getTracks()[0].readyState},e=>e.name)`) == 'live');
    await ev(tab, 'window.old=1'); await ev(bar, `P('forget\\tmicrophone https://other.example')`); await sleep(1800);  // reloads tabs that count as being in a call
    check('the tab counts as in a call (sound goes on when the browser closes)', await ev(tab, 'typeof old') == 'undefined');
    await ev(bar, `P('forget\\tmicrophone ${B}')`); await sleep(2000); d = await ev(tab, 'mics()');
    check('permission removed: no names', d?.length > 0 && d.every(x => !x), d);
    await ev(tab, `(window.p1=navigator.mediaDevices.getUserMedia({audio:true}).then(()=>'got',e=>e.name),window.ch=0,navigator.mediaDevices.addEventListener('devicechange',()=>ch++),0)`); await sleep(600);
    check('and it asks again', (await asked())?.includes('REAL microphone'), await asked()); await press('ok'); await sleep(500);
    d = await ev(tab, 'mics()'); check('allowed: names are there and the site is told', await ev(tab, 'p1') == 'got' && d.some(x => /^Fake/.test(x)) && await ev(tab, 'ch') > 0, d);

    // phone screen
    await ev(bar, `P('scr\\tphone')`); await sleep(300); await go(); const share = () => ev(tab, `(window.p2=navigator.mediaDevices.getDisplayMedia({video:true,audio:true}).then(s=>{window.g=s;return 'got'},e=>e.name),0)`);
    check('sharing needs a click', await ev(tab, `navigator.mediaDevices.getDisplayMedia({video:true}).then(()=>'got',e=>e.name)`, false) == 'InvalidStateError');
    await share(); await sleep(600); check('question in the bar', (await asked())?.includes('your phone screen'), await asked()); await press('no'); check('block', await ev(tab, 'p2') == 'NotAllowedError');
    await share(); await sleep(600); check('asks every time', (await asked())?.includes('your phone screen')); await press('ok'); check('allow', await ev(tab, 'p2') == 'got');
    check('not remembered', !fs.readFileSync(at('browser_data', 'permissions.tsv'), 'utf8').includes('phonescreen'));
    check('track', true, await ev(tab, `(()=>{const t=g.getVideoTracks()[0];return {label:t.label,...t.getSettings()}})()`)); await sleep(500);
    let l = await ev(tab, 'look(g.getVideoTracks()[0],2500)');
    check('still page: bar on top, page below, picture is repeated', l?.w == 690 && l.h == 1206 && near(l.bar, [27, 30, 35]) && near(l.page, [0, 0, 255]) && l.fps >= 1.2, l); check('sign in the bar', await sign() == 'LIVE', await sign());
    await ev(tab, 'run=1'); l = await ev(tab, 'look(g.getVideoTracks()[0],3000)'); check('moving page', l?.fps > 12 && l.moving > 10, l);
    l = await ev(tab, `(async()=>{const a=new RTCPeerConnection,b=new RTCPeerConnection;a.onicecandidate=e=>b.addIceCandidate(e.candidate);b.onicecandidate=e=>a.addIceCandidate(e.candidate);g.getTracks().forEach(t=>a.addTrack(t,g));await a.setLocalDescription();await b.setRemoteDescription(a.localDescription);await b.setLocalDescription();await a.setRemoteDescription(b.localDescription);await new Promise(r=>setTimeout(r,5000));let o;(await b.getStats()).forEach(x=>{if(x.type=='inbound-rtp')o={fps:x.framesPerSecond,w:x.frameWidth,h:x.frameHeight}});a.close();b.close();return o})()`);
    check('goes through a WebRTC call', l?.fps > 8 && l.h > l.w, l);
    await ev(tab, 'run=0'); await ev(bar, `P('menu')`); await sleep(1200); l = await ev(tab, 'look(g.getVideoTracks()[0],1200)'); check('the menu is shown too', near(l?.top, [16, 19, 23]) || near(l?.page, [27, 30, 35]) || near(l?.page, [34, 38, 45]), l); await ev(bar, `P('menu')`); await sleep(800);
    set({ active: false }); await sleep(900); l = await ev(tab, 'look(g.getVideoTracks()[0],1500)'); check('browser closed: card', near(l?.page, [16, 19, 23]) && near(l.bar, [16, 19, 23]), l);
    set({ cam: true }); await sleep(1500); l = await ev(tab, 'look(g.getVideoTracks()[0],2000)'); check('Camera app open: its picture', l?.fps > 20 && near(l.middle, [0, 128, 0]) && near(l.bar, [0, 0, 0]), l);
    set({ cam: false, active: true }); await sleep(1500); l = await ev(tab, 'look(g.getVideoTracks()[0],1500)'); check('browser open again', near(l?.page, [0, 0, 255]) && near(l.bar, [27, 30, 35]), l);
    await ev(tab, 'g.getTracks()[0].stop()'); await sleep(1200); check('stopped: sign off', await sign() === '', await sign());
} catch (e) { check('run', false, String(e.stack)); }
clearInterval(pump); fs.writeFileSync(at('stop'), ''); await Promise.race([new Promise(r => host.on('exit', r)), sleep(8000)]); if (host.exitCode === null) host.kill();
check('clean unload', host.exitCode === 0); console.log(fails ? fails + ' FAILED' : 'all ok'); process.exit(fails ? 1 : 0);
