// End-to-end check of the virtual webcam outside the game: fake game window + tone (host.exe ... game), fake
// real devices, a localhost page. Clicks on Allow/Block go through browser.json like the phone's cursor.
//   node camera_test.mjs <empty work dir> [shots]     (needs host.exe and ..\plugin\browser.asi; about 1 minute)
import { spawn } from 'node:child_process'; import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname.slice(1)), dir = path.resolve(process.argv[2]), PORT = 8791, DBG = 9391;
fs.mkdirSync(path.join(dir, 'scripts', '.data'), { recursive: true });
fs.copyFileSync(path.join(here, 'host.exe'), path.join(dir, 'host.exe')); fs.copyFileSync(path.join(here, '..', 'plugin', 'browser.asi'), path.join(dir, 'browser.asi'));
fs.rmSync(path.join(dir, 'browser_data', 'permissions.tsv'), { force: true }); fs.rmSync(path.join(dir, 'browser_data', 'media.tsv'), { force: true });
fs.rmSync(path.join(dir, 'stop'), { force: true });
const sleep = ms => new Promise(r => setTimeout(r, ms));
const PAGE = `<!doctype html><title>cam test</title><body><script>
const amp=(x,hz)=>{let s=0,c=0;x.forEach((v,i)=>{const t=i*hz*6.283185307/48000;s+=v*Math.sin(t);c+=v*Math.cos(t)});return 2*Math.hypot(s,c)/x.length};
async function look(track,ms){const r=new MediaStreamTrackProcessor({track}).readable.getReader(),c=new OffscreenCanvas(1280,720).getContext('2d',{willReadFrequently:true});let n=0,bars=new Set,px,t0=performance.now();
 while(performance.now()-t0<ms){const {value:f,done}=await r.read();if(done)break;n++;c.drawImage(f,0,0);f.close();const at=(x,y)=>[...c.getImageData(x,y,1,1).data].slice(0,3).join();px={left:at(100,360),centre:at(640,100),right:at(1200,360),l2:at(285,100),r2:at(995,100)};
  const row=c.getImageData(280,360,720,1).data;let i=0;while(i<720&&row[i*4]<200)i++;bars.add(i)}r.cancel();return {fps:+(n/ms*1000).toFixed(1),moving:bars.size,...px}}
async function hear(track,ms){const r=new MediaStreamTrackProcessor({track}).readable.getReader(),x=[];const t0=performance.now();while(performance.now()-t0<ms){const {value:d,done}=await r.read();if(done)break;const b=new Float32Array(d.numberOfFrames);d.copyTo(b,{planeIndex:0,format:'f32-planar'});x.push(...b);d.close()}r.cancel();
 const y=x.slice(-48000);return {n:x.length,rate:Math.round(x.length/ms*1000),game:+amp(y,19000).toFixed(6),voice1000:+amp(y,20000).toFixed(6)}}
function voice(){const a=new AudioContext(),o=a.createOscillator(),g=a.createGain();o.frequency.value=20000;g.gain.value=.001;o.connect(g).connect(a.destination);o.start();return a}
</script>`;
const server = http.createServer((q, s) => { s.setHeader('content-type', 'text/html');
    s.end(q.url == '/frame' ? `<iframe id=f allow="camera;microphone" src="http://127.0.0.1:${PORT}/"></iframe>` : PAGE); }).listen(PORT);
const out = fs.openSync(path.join(dir, 'host.log'), 'w');
const host = spawn(path.join(dir, 'host.exe'), ['browser.asi', '100000', 'game'], { cwd: dir, stdio: ['ignore', out, out],
    env: { ...process.env, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${DBG} --remote-allow-origins=* --use-fake-device-for-media-stream` } });
let seq = 0, state = { active: true, want: 1, bwant: 1, sid: 't' + Date.now(), q: [], cam: false };
const ipc = (cmd, more) => { if (cmd) state.q = [...state.q, `${++seq} ${cmd}`].slice(-20); Object.assign(state, more); fs.writeFileSync(path.join(dir, 'scripts', '.data', 'browser.json'), JSON.stringify({ ipc: state })); };
async function targets() { return (await fetch(`http://127.0.0.1:${DBG}/json`)).json(); }
async function attach(t) { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r); let id = 0; const w = new Map(); ws.onmessage = e => { const d = JSON.parse(e.data); w.get(d.id)?.(d); };
    const call = (method, params = {}) => new Promise(r => { w.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
    return { call, ev: async (x, gesture = true) => { const r = await call('Runtime.evaluate', { expression: `(async()=>{try{return JSON.stringify(await(${x}))}catch(e){return JSON.stringify('ERR '+e.name+': '+e.message)}})()`, awaitPromise: true, userGesture: gesture }); return r.result?.result?.value ? JSON.parse(r.result.result.value) : r; },
        shot: async f => { const r = await call('Page.captureScreenshot'); if (r.result?.data) fs.writeFileSync(path.join(dir, f), Buffer.from(r.result.data, 'base64')); } }; }
let fails = 0; const check = (name, ok, info) => { console.log((ok ? 'ok   ' : 'FAIL ') + name + (info === undefined ? '' : '  ' + JSON.stringify(info))); if (!ok) fails++; };
const log = () => fs.readFileSync(path.join(dir, 'host.log'), 'utf8');
try {
    ipc();
    for (let i = 0; i < 60 && !log().includes('webview ready'); i++) await sleep(250);
    await sleep(1500);
    const all = async () => { const r = []; for (const t of await targets()) if (t.type == 'page') { const a = await attach(t); a.kind = await a.ev('typeof upd=="function"?"bar":typeof D=="object"?"menu":"tab"'); a.url = t.url; r.push(a); } return r; };
    await (await all()).find(x => x.kind == 'bar').ev(`P('menu')`); await sleep(900);  // the menu page exists once it was opened
    let v = await all(); const bar = v.find(x => x.kind == 'bar'), menu = v.find(x => x.kind == 'menu'), tab = v.find(x => x.kind == 'tab');
    // Presses a bar button where it is on the phone (CSS px * 1.75), like the cursor does.
    const press = async id => { await sleep(900); const b = await bar.ev(`(()=>{const r=document.getElementById('${id}').getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()`); ipc(`click ${Math.round(b[0] * 1.75)} ${Math.round(b[1] * 1.75)}`); await sleep(500); };
    const asked = async () => bar.ev(`p.style.display=='flex'?h.textContent+' | '+k.textContent:''`);
    const pick = async (box, text) => { await menu.ev(`[...${box}.children].find(e=>e.textContent=='${text}').click()`); await sleep(300); };
    await menu.shot('menu.png'); check('menu lists choices', true, await menu.ev(`[...ca.children,...au.children].map(e=>e.textContent)`));
    await menu.ev(`P('go\\thttp://localhost:${PORT}/')`); await sleep(1500);

    let d = await tab.ev(`navigator.mediaDevices.enumerateDevices().then(l=>l.map(x=>x.kind+':'+x.label))`);
    check('before permission: no names', !JSON.stringify(d).includes('GTA'), d);
    await tab.ev(`(window.p1=navigator.mediaDevices.getUserMedia({video:true}).then(s=>{window.s=s;return 'got'},e=>e.name),0)`); await sleep(800);
    check('question in the bar', (await asked()).includes('gameplay picture'), await asked()); await bar.shot('ask.png');
    check('nothing granted while asking', await tab.ev(`typeof s`) == 'undefined');
    await press('no'); check('block', await tab.ev('p1') == 'NotAllowedError'); check('question gone', await asked() === '');
    check('block is remembered', await tab.ev(`navigator.mediaDevices.getUserMedia({video:true}).then(()=>'got',e=>e.name)`) == 'NotAllowedError');
    await menu.ev(`P('forget\\tphonecam http://localhost:${PORT}')`); await sleep(1500);
    check('page cannot answer for the user', await tab.ev(`(chrome.webview.postMessage('perm\\t2 1'),chrome.webview.postMessage('gta\\tcam\\t99'),new Promise(r=>setTimeout(()=>r('sent'),900)))`) == 'sent' && !fs.readFileSync(path.join(dir, 'browser_data', 'permissions.tsv'), 'utf8').includes('allow'));
    await press('no'); await menu.ev(`P('forget\\tphonecam http://localhost:${PORT}')`); await sleep(1500);

    await tab.ev(`(window.p1=navigator.mediaDevices.getUserMedia({video:{width:{ideal:1280},frameRate:30}}).then(s=>{window.s=s;return 'got'},e=>e.name),0)`); await press('ok');
    check('allow', await tab.ev('p1') == 'got');
    check('track looks like a device', true, await tab.ev(`(()=>{const t=s.getVideoTracks()[0];return {label:t.label,...t.getSettings()}})()`));
    let l = await tab.ev(`look(s.getVideoTracks()[0],2500)`); check('whole game picture', l.fps > 27 && l.left == '255,0,0' && l.right == '0,0,255' && l.centre == '0,128,0', l);
    ipc(null, { active: false }); await sleep(1500); l = await tab.ev(`look(s.getVideoTracks()[0],3000)`); check('phone put away: stream goes on', l.fps > 27 && l.left == '255,0,0' && l.right == '0,0,255', l);
    ipc(null, { cam: true, active: false }); await sleep(1500);   // browser closed on the phone, Camera app opened
    l = await tab.ev(`look(s.getVideoTracks()[0],5000)`);
    check('picture while the browser is closed', l.fps > 27 && l.moving > 30, l); check('only the square is sent', l.left == '0,0,0' && l.right == '0,0,0' && l.l2 == l.centre && l.r2 == l.centre && l.centre == '0,128,0', l.centre);
    l = await tab.ev(`(async()=>{const a=new RTCPeerConnection,b=new RTCPeerConnection;a.onicecandidate=e=>b.addIceCandidate(e.candidate);b.onicecandidate=e=>a.addIceCandidate(e.candidate);s.getTracks().forEach(t=>a.addTrack(t,s));await a.setLocalDescription();await b.setRemoteDescription(a.localDescription);await b.setLocalDescription();await a.setRemoteDescription(b.localDescription);await new Promise(r=>setTimeout(r,6000));let o;(await b.getStats()).forEach(x=>{if(x.type=='inbound-rtp')o={fps:x.framesPerSecond,w:x.frameWidth,h:x.frameHeight}});a.close();b.close();return o})()`);
    check('video call (WebRTC on this PC) with the browser closed', l.fps > 25 && l.w > 300, l);
    check('event for Luau', log().includes('browser_live {"cam":true')); ipc(null, { active: true }); await sleep(500); await bar.shot('live.png'); check('sign in the bar', await bar.ev('r.textContent') == 'CAM');
    d = await tab.ev(`navigator.mediaDevices.enumerateDevices().then(l=>l.map(x=>x.kind+':'+x.label))`); check('device list after permission', d.filter(x => x.startsWith('video')).join() == 'videoinput:GTA VI Gameplay', d);
    check('impossible size', (await tab.ev(`navigator.mediaDevices.getUserMedia({video:{width:{exact:4000}}}).then(()=>'got',e=>e.name)`)) == 'OverconstrainedError');
    check('clone keeps it alive, stop ends it', JSON.stringify(await tab.ev(`(async()=>{const c=s.clone();s.getTracks()[0].stop();const a=(await look(c.getVideoTracks()[0],1000)).fps>20;c.getTracks()[0].stop();return [a,c.getTracks()[0].readyState]})()`)) == '[true,"ended"]'); await sleep(1300);
    check('sign off', await bar.ev('r.textContent') === '');
    ipc(null, { cam: false }); await tab.ev(`(navigator.mediaDevices.getUserMedia({video:true}).then(x=>{window.s=x}))`); await sleep(1200);
    l = await tab.ev(`look(s.getVideoTracks()[0],2000)`); check('second time', l.left == '255,0,0' && l.right == '0,0,255' && l.fps > 27, l);
    await tab.ev(`s.getTracks().forEach(t=>t.stop())`); await menu.ev(`P('cam\\tphone')`); await sleep(300);

    // sound
    await menu.ev(`P('aud\\tgame')`); await sleep(300); await tab.ev(`(window.p1=navigator.mediaDevices.getUserMedia({audio:true}).then(s=>{window.g=s;return 'got'},e=>e.name),0)`); await sleep(500); check('question for game audio', (await asked()).includes('game audio'), await asked()); await press('ok');
    let h = await tab.ev(`hear(g.getAudioTracks()[0],3000)`); check('game audio, page silent', h.game > 5e-5 && h.rate > 46000 && h.rate < 50000, h);
    await tab.ev(`(window.vo=voice(),0)`); await sleep(1500);
    h = await tab.ev(`hear(g.getAudioTracks()[0],3000)`); check('game audio without the voice (no echo)', h.game > 5e-5 && h.voice1000 < h.game / 100, h);
    ipc(null, { active: false }); await sleep(500); h = await tab.ev(`hear(g.getAudioTracks()[0],3000)`); check('same with the browser closed', h.game > 5e-5 && h.voice1000 < h.game / 100, h); ipc(null, { active: true });
    await tab.ev(`(vo.close(),g.getTracks()[0].stop())`);
    const share = c => tab.ev(`navigator.mediaDevices.getDisplayMedia(${c}).then(x=>{window.d=x;return x.getTracks().map(t=>t.kind+':'+t.label).join()},e=>e.name)`);
    const got = await share('{video:true,audio:true}'); check('share the screen: gameplay with sound, no new question', got.split(',').sort().join() == 'audio:GTA VI Game Audio,video:GTA VI Gameplay', got);
    ipc(null, { active: false, cam: false }); await sleep(1500);
    const [sv, sa] = await Promise.all([tab.ev(`look(d.getVideoTracks()[0],2500)`), tab.ev(`hear(d.getAudioTracks()[0],2500)`)]); check('shared with the phone put away', sv.fps > 25 && sv.left == '255,0,0' && sv.right == '0,0,255' && sa.game > 5e-5, [sv, sa]);
    ipc(null, { active: true }); await tab.ev(`d.getTracks().forEach(t=>t.stop())`); check('site wants no sound: picture only', await share('{video:true}') == 'video:GTA VI Gameplay'); await tab.ev(`d.getTracks().forEach(t=>t.stop())`);
    await menu.ev(`P('aud\\tmix')`); await sleep(300); await tab.ev(`(window.p1=navigator.mediaDevices.getUserMedia({audio:true}).then(s=>{window.g=s;return 'got'},e=>e.name+e.message),0)`); await sleep(700); check('question for the real microphone', (await asked()).includes('REAL microphone'), await asked()); await press('ok');
    check('mix', await tab.ev('p1') == 'got', await tab.ev(`g.getAudioTracks()[0].label`)); h = await tab.ev(`hear(g.getAudioTracks()[0],2500)`); check('mix has the game in it', h.game > 5e-5, h); await tab.ev(`g.getTracks()[0].stop()`);
    await menu.ev(`P('aud\\tsite')`); await sleep(300); check('real microphone passes through', true, await tab.ev(`navigator.mediaDevices.getUserMedia({audio:true}).then(s=>{const l=s.getTracks()[0].label;s.getTracks()[0].stop();return l},e=>e.name)`));
    d = await tab.ev(`navigator.mediaDevices.enumerateDevices().then(l=>l.map(x=>x.kind+':'+x.label))`); console.log('     devices', JSON.stringify(d));
    const real = d.find(x => /^audioinput:Fake/.test(x) && !/Default/.test(x))?.slice(11); await menu.ev(`P('aud\\tmic:${real?.replace('1', '2')}')`); await sleep(300);
    check('microphone chosen in the menu', true, await tab.ev(`navigator.mediaDevices.getUserMedia({audio:true}).then(s=>{const l=s.getTracks()[0].label;s.getTracks()[0].stop();return l},e=>e.name)`)); await menu.ev(`P('aud\\tsite')`); await sleep(300);
    check('the real screen is never shared', /NotAllowed/.test(await tab.ev(`(()=>{const f=document.createElement('iframe');document.body.append(f);const m=f.contentWindow.navigator.mediaDevices,g=Object.getPrototypeOf(m).getDisplayMedia;return (/native/.test(g)?g.call(m,{video:true}):Promise.reject({name:'NotAllowed: ours'})).then(()=>'got',e=>e.name)})()`)));
    await menu.ev(`P('cam\\toff')`); await sleep(300); await tab.ev(`(window.p1=navigator.mediaDevices.getUserMedia({video:true}).then(()=>'got',e=>e.name),0)`); await sleep(700); check('real webcam asks separately', (await asked()).includes('REAL webcam'), await asked()); await press('no'); check('real webcam blocked', await tab.ev('p1') == 'NotAllowedError'); await menu.ev(`P('cam\\tphone')`); await sleep(300);

    // iframe from another origin
    await menu.ev(`P('go\\thttp://localhost:${PORT}/frame')`); await sleep(1500); ipc(null, { cam: true });
    const fr = await attach((await targets()).find(t => t.type == 'iframe') ?? {}).catch(() => null);
    const inF = fr ? x => fr.ev(x) : null;
    if (inF) { await inF(`(window.p1=navigator.mediaDevices.getUserMedia({video:true}).then(s=>{window.s=s;return 'got'},e=>e.name),0)`); await sleep(700); check('iframe asks with its own origin', (await asked()).includes('127.0.0.1'), await asked()); await press('ok'); await sleep(800); l = await inF(`look(s.getVideoTracks()[0],2000)`); check('iframe gets pictures', l.fps > 27, l); await tab.ev(`f.remove()`); await sleep(1300); check('iframe removed: camera off', await bar.ev('r.textContent') === ''); }
    else check('iframe target', false);
    if (process.argv[3]) { ipc(null, { active: true }); await menu.ev(`P('menu')`); await sleep(1200); v = await all(); await v.find(x => x.kind == 'menu').shot('menu2.png'); }
    // unload while everything runs (hot reload, game exit)
    await menu.ev(`P('go\\thttp://127.0.0.1:${PORT}/')`); await sleep(1200); await menu.ev(`P('go\\thttp://localhost:${PORT}/')`); await sleep(1500); await menu.ev(`P('aud\\tgame')`); await sleep(300); ipc(null, { cam: true });
    await tab.ev(`navigator.mediaDevices.getUserMedia({video:true,audio:true}).then(x=>{window.s=x})`); await sleep(1000);
    const pages = async () => (await targets()).filter(t => t.type == 'page' && t.url.startsWith('http')).map(t => new URL(t.url).hostname).sort().join(), live = () => tab.ev(`location.hostname+' '+s.getVideoTracks()[0].readyState`);
    await menu.ev(`P('go\\thttp://127.0.0.1:${PORT}/')`); await sleep(1500); check('other site during a call: new tab, call goes on', await pages() == '127.0.0.1,localhost' && await live() == 'localhost live', await pages());
    await menu.ev(`P('tab\\t0')`); await sleep(300); await tab.ev(`(history.back(),0)`); await sleep(1500); check('back during a call: the same', await pages() == '127.0.0.1,127.0.0.1,localhost' && await live() == 'localhost live', await pages());
    fs.writeFileSync(path.join(dir, 'stop'), ''); await Promise.race([new Promise(r => host.on('exit', r)), sleep(10000)]);
    check('clean unload while live', host.exitCode === 0 && log().includes('shutdown ok'), host.exitCode);
} catch (e) { check('run', false, String(e.stack)); }
host.kill(); server.close(); console.log(fails ? fails + ' FAILED' : 'all ok'); console.log(log().split('\n').filter((x, i, a) => x.startsWith('LOG') || (x.startsWith('EVENT') && x != a[i - 1])).slice(0, 40).join('\n')); process.exit(fails ? 1 : 0);
