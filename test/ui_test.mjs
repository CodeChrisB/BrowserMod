// Pictures of every screen exactly as the phone gets them, plus typing with a fake keyboard (host.exe: file "keys").
//   node ui_test.mjs <empty work dir>      (needs host.exe and ..\plugin\browser.asi; about 1 minute; own temporary profile)
import { spawn, execFileSync } from 'node:child_process'; import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname.slice(1)), dir = path.resolve(process.argv[2]), PROMO = process.argv[3] == 'promo', PORT = PROMO ? 8794 : 8793, DBG = PORT + 600, B = 'http://localhost:' + PORT;
const at = (...p) => path.join(dir, ...p), sleep = ms => new Promise(r => setTimeout(r, ms));
fs.mkdirSync(at('scripts', '.data'), { recursive: true }); fs.mkdirSync(at('browser_data'), { recursive: true }); fs.rmSync(at('stop'), { force: true });
fs.copyFileSync(path.join(here, 'host.exe'), at('host.exe')); fs.copyFileSync(path.join(here, '..', 'plugin', 'browser.asi'), at('browser.asi'));
fs.writeFileSync(at('browser_data', 'bookmarks.tsv'), `${B}/a\tExample article\n${B}/long\tA bookmark with a very long title that cannot fit\n`);
fs.writeFileSync(at('browser_data', 'history.tsv'), Array.from({ length: 12 }, (_, i) => `${B}/h${i}\tVisited page number ${i}${i % 3 ? '' : ' with a rather long title that has to be cut off'}\n`).join(''));
fs.writeFileSync(at('browser_data', 'permissions.tsv'), `phonecam https://meet.example.com\tallow\nmicrophone https://a-very-long-subdomain.of-some.example.org\tblock\n`);
if (PROMO) {  // pictures for the mod page: real sites, no made-up titles
    fs.writeFileSync(at('browser_data', 'bookmarks.tsv'), ''); fs.writeFileSync(at('browser_data', 'permissions.tsv'), '');
    fs.writeFileSync(at('browser_data', 'history.tsv'), 'https://en.wikipedia.org/wiki/Flamingo\tFlamingo - Wikipedia\nhttps://news.ycombinator.com\tHacker News\nhttps://www.google.com\tGoogle\n');
}
fs.writeFileSync(at('keys'), '');
const web = http.createServer((q, s) => { s.setHeader('content-type', 'text/html'); s.end(q.url == '/type'
    ? '<!doctype html><meta name=viewport content="width=device-width"><title>Typing</title><body style="font:20px system-ui"><input id=i style="font-size:24px;width:90%"><p><textarea id=a rows=5 style="font-size:20px;width:90%"></textarea><p id=o>'
    : '<!doctype html><meta name=viewport content="width=device-width"><title>Example article</title><body style="font:18px system-ui;padding:16px"><h1>Example article</h1>' + '<p>Some text to read on the phone, long enough to wrap over a few lines.</p>'.repeat(12)); }).listen(PORT);
const out = fs.openSync(at('host.log'), 'w');
const host = spawn(at('host.exe'), ['browser.asi', '150000'], { cwd: dir, stdio: ['ignore', out, out], env: { ...process.env, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${DBG} --remote-allow-origins=*` } });
let seq = 0; const st = { active: true, want: 1, bwant: 1, sid: 't' + Date.now(), q: [], cam: false };
const save = () => fs.writeFileSync(at('scripts', '.data', 'browser.json'), JSON.stringify({ ipc: st }));
const cmd = c => { st.q = [...st.q, `${++seq} ${c}`].slice(-20); save(); };
const pump = setInterval(() => { let ch = 0; for (const [k, n] of [['want', 'frame'], ['bwant', 'bar']]) while (fs.existsSync(at('scripts', 'browser', `${n}_${st[k]}.jpg`))) { fs.copyFileSync(at('scripts', 'browser', `${n}_${st[k]}.jpg`), at(n + '.jpg')); st[k]++; ch = 1; } if (ch) save(); }, 20);
const targets = async () => (await fetch(`http://127.0.0.1:${DBG}/json`)).json();
async function attach(t) { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r); let id = 0; const w = new Map(); ws.onmessage = e => { const d = JSON.parse(e.data); w.get(d.id)?.(d); };
    return async x => { const r = await new Promise(f => { w.set(++id, f); ws.send(JSON.stringify({ id, method: 'Runtime.evaluate', params: { expression: x, awaitPromise: true, returnByValue: true, userGesture: true } })); }); return r.result?.result?.value; }; }
let fails = 0; const check = (name, ok, info) => { console.log((ok ? 'ok   ' : 'FAIL ') + name + (info === undefined ? '' : '  ' + JSON.stringify(info))); if (!ok) fails++; };
const shot = async n => { await sleep(900); execFileSync('python', ['-c', 'import sys\nfrom PIL import Image\nd=sys.argv[1];i=Image.new("RGB",(690,1206));i.paste(Image.open(d+"/bar.jpg"),(0,0));i.paste(Image.open(d+"/frame.jpg"),(0,120));i.save(sys.argv[2])', dir, at(n + '.png')]); };
try {
    save(); for (let i = 0; i < 80 && !fs.readFileSync(at('host.log'), 'utf8').includes('webview ready'); i++) await sleep(250);
    await sleep(2000);
    const v = {}; for (const t of await targets()) if (t.type == 'page') { const e = await attach(t); v[await e('typeof upd=="function"?"bar":typeof hit=="function"?"kb":/google/.test(location.host)?"tab":"menu"')] = e; }
    const go = u => v.bar(`P(${JSON.stringify('go\t' + u)})`), post = m => v.bar(`P(${JSON.stringify(m)})`);
    const tap = async (e, id, z = 1.75, y0 = 0) => { const r = await e(`(()=>{const r=${id}.getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()`); cmd(`click ${Math.round(r[0] * z)} ${Math.round(r[1] * z + y0)}`); await sleep(500); };
    if (PROMO) {
        post('menu'); await sleep(900); await shot('p1-home');
        await go('https://en.m.wikipedia.org/wiki/Flamingo'); await sleep(4000); await shot('p2-wikipedia');
        await tap(v.bar, 'u'); await shot('p3-address');
        await go('https://news.ycombinator.com'); await sleep(3500); await shot('p4-news');
        post('new'); await sleep(1500); await go('https://www.nasa.gov'); await sleep(6000); await shot('p5-nasa');
        post('menu'); await sleep(1200); await shot('p6-tabs');
    } else {
    await shot('0-start'); check('starts on Google', /google/.test(await v.bar('u.value')), await v.bar('u.value')); post('menu'); await sleep(900); await shot('1-menu');
    check('no second input field', await v.menu("document.querySelectorAll('input').length") === 0); check('the bar invites to search', await v.bar("u.value==''&&u.placeholder") == 'Search Google or type a URL');
    const open = () => v.menu("[...document.querySelectorAll('section')].filter(s=>!s.hidden).map(s=>s.id).join()");
    for (const [i, id] of ['past', 'media', 'perms', 'keys'].entries()) {
        await tap(v.menu, `mo.children[${i}]`, 1.75, 120); check('opens ' + id, await open() == id, await open()); await shot(`2-${id}`); check('the bar has only Back and the name', await v.bar("[g.textContent!='',[s,w,t].every(e=>!e.offsetWidth),getComputedStyle(u).opacity,!!b.offsetWidth].join()") == 'true,true,0,true', await v.bar('g.textContent'));
        cmd('back'); await sleep(400); check('back to the hub', await open() == 'hub' && await v.bar('last.menu') == 1 && await v.bar('!!t.offsetWidth&&!g.offsetWidth'), await open());
    }
    const still = () => /still\ton/.test(fs.readFileSync(at('browser_data', 'media.tsv'), 'utf8')), said = () => fs.readFileSync(at('host.log'), 'utf8').match(/browser_still .*/g)?.pop();
    await v.menu("page('keys')"); await sleep(300); check('walking is allowed at first', !still() && /false/.test(said()), said());
    await tap(v.menu, 'st', 1.75, 120); check('stand still: on, saved, told to the script', still() && /true/.test(said()) && await v.menu("st.classList.contains('yes')"), said()); await shot('2-still');
    await tap(v.menu, 'st', 1.75, 120); check('and off again', !still() && /false/.test(said()), said()); cmd('back'); await sleep(400);
    const looks = () => fs.readFileSync(at('host.log'), 'utf8').match(/browser_look .*/g)?.pop(), isYes = () => v.menu("lk.classList.contains('yes')");
    await v.menu("page('keys')"); await sleep(300); check("don't look around: on at first", /true/.test(looks()) && await isYes(), looks());
    await tap(v.menu, 'lk', 1.75, 120); check('off, saved, told to the script', /look\toff/.test(fs.readFileSync(at('browser_data', 'media.tsv'), 'utf8')) && /false/.test(looks()) && !await isYes(), looks());
    await tap(v.menu, 'lk', 1.75, 120); check('on again', /true/.test(looks()) && await isYes(), looks()); await shot('2-look'); cmd('back'); await sleep(400);
    check('controller controls after A', await v.menu("''+/LB/.test(ct.textContent)+/Ctrl/.test(ct.textContent)") == 'truefalse');
    const kr = await v.menu("(()=>{const r=mo.children[3].getBoundingClientRect();return [r.x+r.width/2,r.y+r.height/2]})()"); cmd(`enter ${Math.round(kr[0] * 1.75)} ${Math.round(kr[1] * 1.75 + 120)}`); await sleep(500);
    check('keyboard controls after Enter', await open() == 'keys' && await v.menu("''+/LB/.test(ct.textContent)+/Ctrl/.test(ct.textContent)") == 'falsetrue'); await shot('3-keyboard');
    const scheme = () => v.menu("/LB/.test(ct.textContent)?'pad':'keys'"), press = async k => { fs.writeFileSync(at('keys'), String(k)); await sleep(150); fs.writeFileSync(at('keys'), ''); await sleep(400); };
    for (const [k, what] of [[39, 'arrow key'], [34, 'Page Down'], [16, 'Shift']]) { cmd('click 345 1150'); await sleep(500); const was = await scheme(); await press(k); check(`${what} switches to keyboard`, was == 'pad' && await scheme() == 'keys', [was, await scheme()]); }
    const stick = async s => { fs.writeFileSync(at('pad'), s); await sleep(500); return scheme(); };
    check('a resting stick changes nothing', await stick('0 3000') == 'keys'); check('moving the stick switches to controller', await stick('0 -20000') == 'pad'); await stick('0 0');
    await press(39); check('and back', await scheme() == 'keys'); check('a button does it too', await stick('32768 0') == 'pad'); fs.rmSync(at('pad'));
    cmd('back'); await sleep(400);
    const bar_w = () => v.menu('bm.offsetWidth-bm.clientWidth'), saved = () => fs.readFileSync(at('browser_data', 'history.tsv'), 'utf8').length;
    check('no scrollbar when everything fits', await bar_w() === 0, await bar_w()); await v.menu("for(let i=0;i<20;i++)bm.append(bm.firstChild.cloneNode(true))"); check('thin scrollbar when needed', await bar_w() == 4, await bar_w()); const dock = () => v.menu('[dock.getBoundingClientRect().bottom-innerHeight,top1.getBoundingClientRect().top,scrollY].map(Math.round).join()'), dock0 = await dock(); for (let i = 0; i < 8; i++) { cmd('scroll 600 345 600'); await sleep(120); } await sleep(500); check('only the icons scroll, the bottom bar stays at the edge', await v.menu('bm.scrollTop') > 100 && await dock() == dock0 && /^[01],12,0$/.test(dock0), [dock0, await dock()]); await shot('3-many');
    const marks = () => fs.readFileSync(at('browser_data', 'bookmarks.tsv'), 'utf8').trim().split('\n').map(l => l.split('\t')[1]).join(), names = () => v.menu("[...bm.querySelectorAll('.site .nm')].map(e=>e.textContent).join()");
    post('menu'); await sleep(400); post('menu'); await sleep(900); check('default bookmarks', /,Google,YouTube,Wikipedia,Reddit,GitHub$/.test(await marks()) && await names() == marks(), await names());
    await tap(v.menu, 'ed', 1.75, 120); await shot('3-edit');
    await tap(v.menu, 'bm.children[4]', 1.75, 120); check('a default bookmark can be removed', /,Google,YouTube,Reddit,GitHub$/.test(marks()) && await names() == marks() && await open() == 'hub', marks());
    post('menu'); await sleep(400); post('menu'); await sleep(900); check('it stays away', await names() == marks() && /bookmarks\tadded/.test(fs.readFileSync(at('browser_data', 'media.tsv'), 'utf8')), await names());
    await tap(v.menu, 'mo.children[0]', 1.75, 120); if (await open() != 'past') { await v.menu('page("past")'); await sleep(400); }
    await tap(v.menu, 'dh', 1.75, 120); check('delete asks first', saved() > 0 && await v.menu('dh.textContent') == 'Really delete all?', await v.menu('dh.textContent')); await shot('3-delete');
    await tap(v.menu, 'dh', 1.75, 120); check('history deleted', saved() === 0 && await v.menu('hi.textContent') == 'Nothing yet'); cmd('back'); await sleep(400);
    await tap(v.bar, 'u'); check('address bar starts empty in the menu', await v.bar('u.value') === '');
    cmd('back'); await sleep(400); check('back closes the keyboard first', await v.bar('last.menu') == 1); cmd('back'); await sleep(400); check('back on the hub closes the browser', /browser_close/.test(fs.readFileSync(at('host.log'), 'utf8'))); cmd('home'); await sleep(400); check('Y goes back to the page', await v.bar('last.menu') == 0);
    await go(B + '/a'); await sleep(800); await shot('5-page');
    await go(B + '/some/long/path/that/does/not/fit?in=the&address=bar'); await sleep(600); await tap(v.bar, 'u'); await shot('6-address');
    await go('http://localhost:1/'); await sleep(2500); await shot('7-error');
    await go('https://no-such-host.invalid/'); await sleep(2500); await shot('8-error-dns');
    await go(B + '/a'); await sleep(500); await v.bar(`ask(9,'a-very-long-subdomain.of-some.example.org','your REAL microphone')`); await v.bar('0'); cmd('scroll 1 300 600'); post('nothing'); await sleep(300); fs.writeFileSync(at('bar-ask.json'), '');
    await shot('9-ask'); await v.bar(`ask(0,'','')`);
    const keys = (...k) => fs.writeFileSync(at('keys'), k.join(' ')), hold = async (k, ms) => { keys(k); await sleep(ms); keys(); await sleep(250); };
    await go(B + '/type'); await sleep(1000); await tap(v.tab, 'i', 1.75, 120); await sleep(500);
    const val = () => v.tab('i.value'), len = async () => (await val())?.length; let n;
    await hold(65, 60); check('a tap types one', (await val())?.toLowerCase() === 'a', await val());
    await hold(65, 1500); n = await len(); check('holding types about every 100 ms', n >= 11 && n <= 15, n);
    await hold(8, 900); let m = await len(); check('Backspace repeats', n - m >= 5 && n - m <= 8, [n, m]);
    await hold(66, 1500); await v.tab('i.setSelectionRange(0, 0)'); n = await len(); await hold(46, 900); m = await len(); check('Delete repeats', n - m >= 5 && n - m <= 8, [n, m]);
    const host = () => v.bar('u.value'), google = async what => { const t0 = Date.now(); while (Date.now() - t0 < 6000 && !/google/.test(await host())) await sleep(50); check(what + ' opens Google', /google/.test(await host()), [Date.now() - t0 + ' ms', await host()]); };
    post('new'); await google('new tab'); check('two tabs', await v.bar('n.textContent') == '2');
    await go(B + '/a'); await sleep(700); await v.bar("u.focus();u.value='';f.requestSubmit()"); await google('empty address');
    post('close\t1'); await sleep(300); post('close\t0'); await sleep(300); await google('closing the last tab'); await sleep(800);
    await tap(v.bar, 'u'); await hold(8, 60); await hold(67, 1500); n = (await v.bar('u.value'))?.length; check('address bar repeats', n >= 10 && n <= 15, n);
    await hold(46, 60); keys(67); await sleep(300); keys(67, 0); await sleep(900); keys(); m = (await v.bar('u.value'))?.length; check('stops when the game is not in front', m - n <= 2, [n, m]);
    }
} catch (e) { check('run', false, String(e.stack)); }
clearInterval(pump); fs.writeFileSync(at('stop'), ''); await Promise.race([new Promise(r => host.on('exit', r)), sleep(8000)]); if (host.exitCode === null) host.kill();
check('clean unload', host.exitCode === 0); console.log(fails ? fails + ' FAILED' : 'all ok'); process.exit(fails ? 1 : 0);
