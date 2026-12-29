// The camera on the phone: "Take photo" in the camera roll, live picture, shutter, use it (fake game window: host.exe ... game).
//   node eye_test.mjs <empty work dir> <1|2|3|4>      (needs host.exe, ..\plugin\browser.asi and Python with Pillow; about 20 s)
import { spawn, execFileSync } from 'node:child_process'; import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname.slice(1)), dir = path.resolve(process.argv[2]), PART = process.argv[3] || '1', PORT = 8803 + +PART, DBG = 9403 + +PART, at = (...p) => path.join(dir, ...p), sleep = ms => new Promise(r => setTimeout(r, ms));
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
const web = http.createServer((q, s) => { s.setHeader('content-type', 'text/html'); s.end(`<!doctype html><meta name=viewport content="width=device-width"><body style="margin:0"><input id=a type=file accept="image/*" style="display:block;height:100px;width:100%;font-size:30px"><input id=d type=file accept="image/*" capture=environment style="display:block;height:100px;width:100%"><input id=b type=file multiple style="display:block;height:100px;width:100%;font-size:30px"><script>n=0;onchange=()=>n++;
const read=async i=>Promise.all([...i.files].map(async f=>{const b=await createImageBitmap(f),c=new OffscreenCanvas(9,9).getContext('2d');c.drawImage(b,0,0);return [f.name,f.type,b.width,[...c.getImageData(4,4,1,1).data].slice(0,3).map(v=>v>128?1:0).join('')]}))</script>`); }).listen(PORT);
const out = fs.openSync(at('host.log'), 'w');
const host = spawn(at('host.exe'), ['browser.asi', PART == '4' ? '100000' : '60000', 'game'], { cwd: dir, stdio: ['ignore', out, out], env: { ...process.env, BROWSER_ROLL_DIR: at('data'), HOST_TONE: '1000' /* AAC drops 19 kHz */, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${DBG} --remote-allow-origins=*` } });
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
    const tap = async (t, sel) => { const r = await ev(t, `(()=>{const r=document.querySelector('${sel}').getBoundingClientRect();return [r.x+r.width/3,r.y+r.height/2]})()`); cmd(`click ${Math.round(r[0] * 1.75)} ${Math.round(r[1] * 1.75 + (/^#(re|use)$/.test(sel) ? 0 : 120))}`); await sleep(1100); };
    const open = () => ev(roll, `document.querySelector('h2')?.firstChild.textContent=='Camera roll'&&bar?1:document.querySelector('h2')?.firstChild.textContent`).catch(() => ''), title = () => ev(bar, 'last.host');
    const mode = () => ev(roll, `document.querySelector('canvas')?'camera':document.querySelector('h2')?.firstChild.textContent`).catch(() => ''), px = (t, x) => ev(t, `[...document.querySelector('canvas').getContext('2d').getImageData(${x},300,1,1).data].join()`);
    const events = n => fs.readFileSync(at('host.log'), 'utf8').split('\n').filter(l => l.startsWith('EVENT ' + n)), shots = () => fs.existsSync(at('browser_data', 'camera_roll')) ? fs.readdirSync(at('browser_data', 'camera_roll')).filter(f => f.startsWith('CAM_')) : [];
    const size = () => ev(roll, `[c.width,c.height,document.body.className].join()`), aiming = () => events('browser_eye').at(-1)?.includes('"on":true');
    const shoot = async w => { cmd('shot ' + w); for (let i = 0; i < 30 && !(await size()).includes('still'); i++) await sleep(100); };
    if (PART == '1') {
    await tap(tab, '#a'); await sleep(600); await tap(roll, '#cm'); await sleep(1500);
    check('"Take photo" opens the camera', await mode() == 'camera' && await title() == 'Camera', await title());
    check('viewfinder on, looking around allowed', aiming() && /"ratio":1\.77/.test(events('browser_eye').at(-1)) && events('browser_look').at(-1).includes('false'), events('browser_eye').at(-1));
    let t0 = Date.now(); await shoot(0); const ms = Date.now() - t0; check('upright photo = the hole of the frame', await size() == '720,1280,still' && (await Promise.all([3, 360, 716].map(x => px(roll, x)))).every(p => p == '0,128,0,255'), [await size(), ms + ' ms']);
    check('viewfinder off, look lock back, nothing sent yet', !aiming() && events('browser_look').at(-1).includes('true') && await ev(tab, 'n') == 0 && !shots().length);
    check('whole screen, panel like the top bar', await ev(roll, 'innerHeight*1.75>1200&&Math.abs(b.getBoundingClientRect().height*1.75-120)<2&&Math.abs(b.getBoundingClientRect().bottom*1.75-1206)<2') && events('browser_turn').at(-1).includes('"full":true'), await ev(roll, '[innerHeight*1.75,b.getBoundingClientRect().height*1.75]'));
    fs.writeFileSync(at('eye.png'), Buffer.from((await call(roll, 'Page.captureScreenshot', {})).data, 'base64'));
    await tap(roll, '#re'); check('retake', await ev(roll, 'document.body.className') == '' && aiming());
    cmd('filter 6 0'); await sleep(600); await shoot(0); const g = (await px(roll, 360)).split(',').map(Number); check('photo with the filter Black & white', Math.max(...g.slice(0, 3)) - Math.min(...g.slice(0, 3)) < 3 && Math.abs(g[0] - 90) < 8, g);
    check('the filter window works', !fs.readFileSync(at('host.log'), 'utf8').includes('filter not shown')); await tap(roll, '#re'); cmd('filter 0 0'); await sleep(200);
    cmd('turn 1'); await sleep(900); await shoot(1); const w = await Promise.all([20, 640, 1260].map(x => px(roll, x))); const s = await ev(roll, '[re,use].map(x=>{const r=x.getBoundingClientRect(),i=x.querySelector("svg").getBoundingClientRect();return [r.left,r.top,r.right,r.bottom,i.width,innerWidth]})'); fs.writeFileSync(at('sideways.png'), Buffer.from((await call(roll, 'Page.captureScreenshot', { format: 'png' })).data, 'base64'));
    check('sideways: tick above cross in a strip on the right', s[1][3] < s[0][1] && s.every(r => r[5] - r[0] < 70 && r[2] <= r[5] && Math.abs(r[4] - 30) < .1), s);
    check('sideways photo', await size() == '1280,720,still' && w.join(' ') == '255,0,0,255 0,128,0,255 0,0,255,255', w);
    fs.writeFileSync(at('eye2.png'), Buffer.from((await call(roll, 'Page.captureScreenshot', {})).data, 'base64'));
    await tap(roll, '#use'); await sleep(500); cmd('turn 0'); await sleep(900);
    let r = await ev(tab, 'read(a)'); check('"Use photo" gives it to the website', r?.length == 1 && /^CAM_.*jpg$/.test(r[0][0]) && r[0][1] == 'image/jpeg' && r[0][2] == 1280 && await ev(tab, 'n') == 1, r);
    check('the top bar is back', events('browser_turn').at(-1).includes('"full":false')); check('back on the page, look lock back on', await title() == 'localhost:' + PORT && events('browser_look').at(-1).includes('true'), await title());
    await tap(tab, '#b'); await sleep(600); check('the photo is in the camera roll', await mode() == 'Camera roll' && (await ev(roll, 'D.n'))[0].startsWith('CAM_') && (await ev(roll, 'D.n')).length == 6, await ev(roll, 'D.n'));
    await tap(roll, '#cm'); await sleep(800); cmd('back'); await sleep(900); check('back: camera -> roll', await mode() == 'Camera roll'); cmd('back'); await sleep(900); check('back: roll -> page', await title() == 'localhost:' + PORT && await ev(tab, 'b.files.length') == 0);
    } else if (PART == '3') {  // video; ffprobe / ffmpeg in the PATH
    const recs = () => events('browser_rec').length, wait = async (f, ms) => { for (const t = Date.now(); Date.now() - t < ms && !await f();) await sleep(50); return f(); };
    const probe = f => JSON.parse(execFileSync('ffprobe', ['-v', 'error', '-count_frames', '-show_entries', 'stream=codec_name,width,height,avg_frame_rate,nb_read_frames,duration,channels,sample_rate', '-of', 'json', f])).streams, clips = () => shots().filter(f => f.endsWith('.mp4'));
    const file = f => at('browser_data', 'camera_roll', f), film = async (wide, ms) => { const n = recs(); cmd('rec ' + wide); check('recording starts', await wait(() => recs() > n, 5000)); await sleep(ms); cmd('rec -1'); check('the page has the video', await wait(async () => (await size()).includes('clip'), 6000)); };
    await tap(tab, '#d'); await sleep(1500); await film(0, 5000);
    let c = clips(), [v, a] = probe(file(c[0])); check('upright, H.264, 30 per second', v.codec_name == 'h264' && v.width == 720 && v.height == 1280 && v.avg_frame_rate == '30/1' && Math.abs(v.nb_read_frames - 150) < 15, v);
    check('sound as long as the picture', a?.codec_name == 'aac' && a.channels == 2 && a.sample_rate == '48000' && Math.abs(a.duration - v.duration) < .1, a);
    const db = execFileSync(process.execPath, ['-e', `const r=require('child_process').spawnSync('ffmpeg',['-ss','1','-i',process.argv[1],'-af','bandpass=f=1000:w=100,volumedetect','-vn','-f','null','-'],{encoding:'utf8'});console.log(r.stderr.match(/mean_volume: (\\S+)/)?.[1])`, file(c[0])], { encoding: 'utf8' }).trim(); check("the game's tone is in it (dB)", +db > -75, db);
    const raw = execFileSync('ffmpeg', ['-v', 'error', '-i', file(c[0]), '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'], { maxBuffer: 1 << 30 }), F = 720 * 1280 * 3, p0 = 3 * (720 * 200 + 360), n = raw.length / F, col = [...raw.subarray(p0, p0 + 3)];
    let moved = 0; for (let i = 1; i < n; i++) { let d = 0; for (let x = 0; x < 720; x += 4) { const o = 3 * (720 * 640 + x); d += Math.abs(raw[i * F + o] - raw[(i - 1) * F + o]); } if (d > 300) moved++; }
    check('right way up and right colour (0,128,0)', Math.abs(col[0]) < 14 && Math.abs(col[1] - 128) < 14 && Math.abs(col[2]) < 14, col); const low = [...raw.subarray(F - 3 * 360, F - 3 * 360 + 3)]; check('no black line at the lower edge', low[1] > 100, low); check('really moving pictures', moved > 30, moved + ' of ' + n);
    check('it plays on the phone', await wait(() => ev(roll, 'm.videoWidth==720&&m.currentTime>.3'), 4000), await ev(roll, '[m.videoWidth,m.currentTime,m.muted]')); check('with sound', await ev(roll, '!m.muted')); check('viewfinder off', !aiming());
    fs.writeFileSync(at('clip.png'), Buffer.from((await call(roll, 'Page.captureScreenshot', {})).data, 'base64'));
    await tap(roll, '#re'); check('retake: viewfinder again, video deleted', aiming() && await wait(() => !clips().length, 5000), clips());
    await film(1, 1500); await tap(roll, '#use'); await sleep(700); const got = await ev(tab, '[...d.files].map(f=>[f.name,f.type,f.size>20000])'); check('"Use video" gives it to the website', got?.length == 1 && /^CAM_.*mp4$/.test(got[0][0]) && got[0][1] == 'video/mp4' && got[0][2], got);
    [v] = probe(file(clips()[0])); check('sideways', v.width == 1280 && v.height == 720, [v.width, v.height]);
    await tap(tab, '#d'); await sleep(1500); { const n = recs(); cmd('rec 0'); await wait(() => recs() > n, 5000); await sleep(1000); } st.active = false; save(); await sleep(1500);
    check('phone put away: the video is kept', clips().length == 2 && probe(file(clips()[1])).length == 2 && !fs.existsSync(file('rec.mp4')), clips()); st.active = true; save(); await sleep(1000);
    await ev(bar, `P('vid\\tsmall')`); await sleep(300); check('quality choice is kept', /vid\tsmall/.test(fs.readFileSync(at('browser_data', 'media.tsv'), 'utf8')));
    cmd('back'); await sleep(1500); check('videos in the camera roll', (await ev(roll, 'D.n')).filter(x => x.endsWith('.mp4')).length == 2 && await wait(() => ev(roll, `[...document.querySelectorAll('#g video')].every(v=>v.videoWidth)`), 4000)); fs.writeFileSync(at('roll.png'), Buffer.from((await call(roll, 'Page.captureScreenshot', {})).data, 'base64'));
    } else if (PART == '4') {  // about 80 s
    await tap(tab, '#d'); await sleep(1500); const cpu = () => +execFileSync('powershell', ['-NoProfile', '-Command', `(Get-Process -Id ${host.pid}).CPU.ToString([cultureinfo]::InvariantCulture)`], { encoding: 'utf8' }); cmd('rec 0'); await sleep(5000); const c0 = cpu(), t0 = Date.now(); await sleep(20000); console.log('     cores used by game + plugin while recording:', ((cpu() - c0) / (Date.now() - t0) * 1000).toFixed(2));
    for (let i = 0; i < 450 && !(await size()).includes('clip'); i++) await sleep(100);
    const f = shots()[0], s = f && JSON.parse(execFileSync('ffprobe', ['-v', 'error', '-show_entries', 'stream=duration:format=size', '-of', 'json', at('browser_data', 'camera_roll', f)])); check('ends by itself after 60 s', s?.streams.every(x => Math.abs(x.duration - 60) < .2) && !aiming(), s && [s.streams, (s.format.size / 1e6).toFixed(1) + ' MB']);
    } else {
    await tap(tab, '#d'); await sleep(1500); check('<input capture> opens the camera at once', await mode() == 'camera' && aiming(), await mode());
    st.active = false; save(); await sleep(500); st.active = true; save(); await sleep(1500);
    check('phone away and back: viewfinder again', events('browser_eye').length >= 2 && aiming()); await shoot(0); check('photo after that', await size() == '720,1280,still');
    await tap(roll, '#re');
    cmd('home'); await sleep(900); check('the menu button leaves it', await title() == 'localhost:' + PORT && events('browser_look').at(-1).includes('true') && !aiming(), await title());
    }
} catch (e) { check('run', false, String(e.stack)); }
fs.writeFileSync(at('stop'), ''); await Promise.race([new Promise(r => host.on('exit', r)), sleep(8000)]); if (host.exitCode === null) host.kill();
check('clean unload', host.exitCode === 0); web.close(); console.log(fails ? fails + ' FAILED' : 'all ok'); process.exit(fails ? 1 : 0);
