#define UNICODE
#define _UNICODE
// browser.asi: real Edge (WebView2) browser for the in-game phone.
// Hidden WebViews (never on screen): a 690x120 address bar, the tabs and a menu page (tabs, bookmarks,
// history), each 690x1086 below the bar. browser.luau shows them on the handset.
// Luau -> plugin: scripts\.data\browser.json (vise.storage key "ipc"):
//   active, want (page frame wanted), bwant (bar frame wanted), sid (script session), q ("<seq> <cmd> [args]")
// Plugin -> Luau: scripts\browser\frame_<n>.jpg and bar_<n>.jpg. Luau polls picture_load for the number it wants.
// Page frames are written ahead (up to want+2) and only when the picture changed.
// While active the plugin types (GetAsyncKeyState + ToUnicodeEx, real layout) into the view that was clicked last.
// Bookmarks and history: browser_data\bookmarks.tsv / history.tsv ("url<TAB>title" per line, UTF-8).
// Virtual webcam: camera.h (sources) + CAM_JS (page side) + the "camera and microphone" section below.
//   browser_data\media.tsv = menu choices, permissions.tsv = "<kind> <origin>" -> allow / block.
//   Luau -> plugin: ipc "cam" (phone's Camera app is open). Plugin -> Luau: event "browser_live" {cam, mic}.
// Arrow keys move the text cursor while typing and the phone cursor otherwise: event "browser_keys" {arrows}.
#include <windows.h>
#include <shlwapi.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <string>
#include <string_view>
#include <vector>
#include <algorithm>
#include <regex>
#include <functional>
#include "WebView2.h"
#include "camera.h"
#include "key_repeat.h"

extern "C" {
typedef struct { const char* ptr; size_t len; } vise_sv;
typedef int32_t vise_status;
typedef struct {
    uint32_t size; uint16_t abi_major, abi_minor; void* ctx;
    vise_status (*log)(void*, int level, const vise_sv*);
    void* skip[12];                                                                              // +0x18
    vise_status (*emit_event)(void*, const vise_sv* name, const vise_sv* json, uint32_t flags);  // +0x78, ABI 1.3
} vise_host_api_v1;
typedef struct { uint32_t size; uint16_t abi_major, abi_minor; vise_sv name, version, author; } vise_plugin_info_v1;
}

static const int W = 690, H = 1206, BAR = 120, PH = H - BAR;
static const double ZOOM = 1.75;  // 690 px / 1.75 = ~394 CSS px wide: sites serve their phone layout
static const int MAX_TABS = 8;
static const wchar_t* UA = L"Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36";

struct Tab { ICoreWebView2Controller* c = nullptr; ICoreWebView2* v = nullptr; double zoom = ZOOM; bool loading = false;
             bool mic = false, webcam = false, desktop = false, muted = false; };  // real devices allowed since this page loaded; desktop user agent
struct Entry { std::wstring u, t; };

static const vise_host_api_v1* g_host;
static HANDLE g_thread; static DWORD g_tid;
static HWND g_win;
static ICoreWebView2Environment* g_env;
static ICoreWebView2Controller *g_barc, *g_menuc;
static ICoreWebView2 *g_bar, *g_menu;
static std::vector<Tab*> g_tabs;
static int g_active = 0;
static bool g_pad = true;  // controller used last, not the keyboard (see use_pad)
static bool g_menu_open, g_sub;  // g_sub: a sub page of the menu (history, controls...) is open
static ICoreWebView2* g_focus;  // where typing goes (change it with set_focus)
static KeyRepeat g_rep;  // not for Y: holding it leaves the phone
static std::vector<Entry> g_bm, g_hist;
static std::wstring g_root, g_data;  // runner dir / browser_data dir, both end with '\'
static bool g_on;  // phone app open
static long long g_want = -1, g_bwant = -1, g_last_seq = -1;
static std::string g_sid;

static void logs(const char* s) {
    if (g_host && g_host->size >= offsetof(vise_host_api_v1, skip) && g_host->log) { vise_sv m{s, strlen(s)}; g_host->log(g_host->ctx, 2, &m); }
}

// One COM handler class for every WebView2 callback: Invoke forwards to a lambda.
template <class I, class... A> struct Cb : I {
    std::function<HRESULT(A...)> f; ULONG rc = 1;
    explicit Cb(std::function<HRESULT(A...)> fn) : f(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** p) override { *p = this; AddRef(); return S_OK; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++rc; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --rc; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(A... a) override { return f(a...); }
};

static const wchar_t* GO_JS = LR"JS(function toUrl(s){s=s.trim();return !s?'https://www.google.com/':/:\/\//.test(s)?s:(/\./.test(s)&&!/ /.test(s))?'https://'+s:'https://www.google.com/search?q='+encodeURIComponent(s)}
const P=x=>chrome.webview.postMessage(x);)JS";

static const wchar_t* BAR_HTML = LR"HTML(<!doctype html><meta name=viewport content="width=device-width"><body>
<style>html,body{margin:0;height:100%;background:#1b1e23;overflow:hidden;font:15px system-ui;color:#eee}
form{display:flex;align-items:center;gap:6px;height:100%;padding:0 8px;box-sizing:border-box}
button,input{font-family:inherit}button{display:flex;align-items:center;justify-content:center;background:#2a2e35;color:#fff;border:0;border-radius:10px;height:42px;min-width:42px;padding:0}
svg{width:22px;height:22px;fill:none;stroke:currentColor;stroke-width:2;stroke-linecap:round;stroke-linejoin:round}#s.on{color:#ffcc33}#s.on svg{fill:currentColor}#s:disabled{color:#6d757f}
#u::placeholder{color:#a3abb5}#u:placeholder-shown{text-overflow:ellipsis}
#u{flex:1;min-width:0;height:42px;border:0;border-radius:21px;background:#2a2e35;color:#fff;padding:0 14px;font-size:15px;outline:none}
#u:focus{box-shadow:0 0 0 2px #4c8dff}
#t b{box-sizing:border-box;min-width:24px;height:24px;border:2px solid #fff;border-radius:6px;font-size:13px;line-height:20px;text-align:center}
#l{position:fixed;left:0;bottom:0;height:3px;width:0;background:#4c8dff}
#r{background:#e02b2b;color:#fff;border-radius:6px;padding:3px 5px;font-size:11px;font-weight:700;display:none}
#p{position:fixed;inset:0;background:#2b3a55;display:none;align-items:center;gap:6px;padding:0 8px}
#p div{flex:1;min-width:0;line-height:1.25;font-size:13px}#h{word-break:break-all}#p button{font-size:14px;padding:0 11px}#ok{background:#4c8dff}</style>
<form id=f><button type=button id=b><svg viewBox="0 0 24 24"><path d="M15 5l-7 7 7 7"/></svg></button><span id=r></span><input id=u autocomplete=off spellcheck=false placeholder="Search Google or type a URL"><button type=button id=s><svg viewBox="0 0 24 24"><path d="M12 3l2.8 5.8 6.2.9-4.5 4.4 1.1 6.3L12 17.4l-5.6 3 1.1-6.3L3 9.7l6.2-.9z"/></svg></button><button type=button id=t><b id=n>1</b></button></form><div id=l></div>
<div id=p><div><b id=h></b> wants to use <span id=k></span></div><button id=no>Block</button><button id=ok>Allow</button></div>
<script>%GO%
let last={url:'',host:'',star:0,tabs:1,load:0};
b.onclick=()=>P('back');s.onclick=()=>P('star');t.onclick=()=>P('menu');
u.onfocus=()=>{u.value=last.menu?'':last.url;u.select()};u.onblur=()=>upd(last);
f.onsubmit=e=>{e.preventDefault();const v=u.value.trim();u.blur();P('go\t'+toUrl(v))};
function upd(d){last=d;if(document.activeElement!==u)u.value=d.host;s.disabled=d.menu||!d.url;s.className=d.star&&!s.disabled?'on':'';n.textContent=d.tabs;l.style.width=d.load?'65%':'0';r.textContent=d.live;r.style.display=d.live?'block':'none'}
// Permission question; answers in the first 0.7 s are ignored (a click meant for something else).
let pid=0,since=0;
function ask(id,host,what){if(id!==pid)since=Date.now();pid=id;p.style.display=id?'flex':'none';h.textContent=host.length>48?String.fromCharCode(8230)+host.slice(-47):host;k.textContent=what}
const ans=y=>{if(pid&&Date.now()-since>700)P('perm\t'+pid+' '+y)};ok.onclick=()=>ans(1);no.onclick=()=>ans(0);
</script>)HTML";

// Camera roll: opens instead of the Windows file dialog when a website asks for a file.
static const wchar_t* ROLL_HTML = LR"HTML(<!doctype html><meta name=viewport content="width=device-width"><body>
<style>body{margin:0;font:16px system-ui;background:#101317;color:#eee;padding:0 0 80px}h2{font-size:18px;margin:16px}p{color:#a3abb5;margin:16px;line-height:1.4}
#g{display:grid;grid-template-columns:1fr 1fr 1fr;gap:3px}#g img{width:100%;aspect-ratio:1;object-fit:cover;display:block;background:#22262d;box-sizing:border-box}#g img.on{border:5px solid #4c8dff}
#b{position:fixed;left:0;right:0;bottom:0;display:flex;gap:8px;padding:12px 16px;background:#1b1e23}button{flex:1;height:46px;border:0;border-radius:10px;background:#2a2e35;color:#fff;font:16px system-ui}#ok{background:#4c8dff}#ok:disabled{background:#22262d;color:#a3abb5}</style>
<h2>Camera roll</h2><div id=g></div><div id=b><button id=no>Cancel</button><button id=ok disabled>Add</button></div>
<script>%GO%
const D=%DATA%,on=new Set(),t0=Date.now();  // taps in the first 0.7 s were meant for the website
if(!D.n.length)g.outerHTML='<p>No photos yet. Take some with the Camera app on the phone.</p>';
if(!D.multi)ok.style.display='none';
D.n.forEach((n,i)=>{const e=new Image;e.loading='lazy';e.src='https://camera-roll.invalid/'+n;e.onclick=()=>{if(Date.now()-t0<700)return;if(!D.multi)return P('roll\t'+i);
 on.has(i)?on.delete(i):on.add(i);e.className=on.has(i)?'on':'';ok.disabled=!on.size;ok.textContent=on.size?'Add '+on.size:'Add'};g.append(e)});
no.onclick=()=>P('menu');ok.onclick=()=>P('roll\t'+[...on].join(' '));
</script>)HTML";

static const wchar_t* MENU_HTML = LR"HTML(<!doctype html><meta name=viewport content="width=device-width"><body>
<style>button{font-family:inherit}body{margin:0;font:16px system-ui;background:#101317;color:#eee;padding:12px 16px}
h2{font-size:14px;text-transform:uppercase;letter-spacing:.08em;color:#a3abb5;margin:16px 0 6px}h2:first-child{margin-top:4px}.hd{display:flex;align-items:center;justify-content:space-between}
.row{display:flex;align-items:center;gap:8px;background:#1b1e23;border-radius:10px;min-height:46px;box-sizing:border-box;padding:0 12px;margin-bottom:6px}
.row.on{box-shadow:inset 0 0 0 2px #4c8dff}.row span{flex:1;min-width:0;display:block;overflow:hidden;white-space:nowrap;text-overflow:ellipsis}
small{color:#a3abb5}.row div{flex:1;min-width:0}.row div small{display:block;margin-top:1px}
.row .x{flex:none;display:flex;align-items:center;justify-content:center;align-self:stretch;width:46px;margin-right:-12px;color:#a3abb5}.x svg{width:16px;height:16px;fill:none;stroke:currentColor;stroke-width:2;stroke-linecap:round}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:6px}.card{background:#22262d;border-radius:10px;line-height:38px;padding:0 14px;overflow:hidden;white-space:nowrap;text-overflow:ellipsis}
.card img,.card svg{width:20px;height:20px;border-radius:4px;vertical-align:-4px;margin-right:8px}.card svg{fill:none;stroke:#a3abb5;stroke-width:2;stroke-linecap:round;stroke-linejoin:round}
.new{background:#22262d;color:#fff;border:0;border-radius:10px;height:34px;padding:0 14px;font-size:15px}.new:disabled{color:#a3abb5}
.help{color:#a3abb5;font-size:13px;line-height:1.4;margin:8px 0 0}
/* Key caps like the game's own button hints */
#ct{display:grid;grid-template-columns:auto 1fr;font-size:15px}#ct>*{display:flex;align-items:center;min-height:36px;border-bottom:1px solid #2a2e35}#ct>:nth-last-child(-n+2){border:0}
#ct span{justify-content:flex-end;gap:3px;font:600 12px Bahnschrift,system-ui;font-stretch:75%;text-transform:uppercase}
kbd{box-sizing:border-box;min-width:23px;height:23px;padding:0 6px;border-radius:5px;background:#fff;color:#000;font:700 14px/24px Bahnschrift,system-ui;font-stretch:75%;text-align:center}kbd.o{border-radius:12px;padding:0}
/* Thin scrollbar, only there when the page is too long (body: stronger than the rule in HELPERS that hides it on websites) */
body::-webkit-scrollbar{width:4px}body::-webkit-scrollbar-thumb{background:#5a6472;border-radius:2px}
.edit .card{position:relative;padding-right:34px}.edit .card::after{content:'\00d7';position:absolute;right:12px;top:0;color:#ff6b6b;font-size:22px}
#ed{padding:0 10px}#ed[hidden]{display:none}#ed.on{background:#4c8dff}#ed svg{display:block;width:18px;height:18px;fill:none;stroke:currentColor;stroke-width:2;stroke-linecap:round;stroke-linejoin:round}
#tabs .row{min-height:40px;margin-bottom:5px}</style>
<section id=hub><h2 class=hd>Tabs<button class=new id=nt>+ New tab</button></h2><div id=tabs></div>
<h2 class=hd>Bookmarks<button class=new id=ed aria-label="Edit bookmarks"><svg viewBox="0 0 24 24"><path d="M4 20l1-5L16 4l4 4L9 19zM13 7l4 4"/></svg></button></h2><div id=bm class=grid></div>
<h2>More</h2><div id=mo class=grid></div></section>
<section id=media hidden><h2>Camera for websites</h2><div id=ca></div>
<p class=help>While the phone's Camera app is open, websites get its picture instead.</p>
<h2>Screen sharing</h2><div id=sh></div>
<h2>Audio input for websites</h2><div id=au></div>
<p class=help>Used the next time a website turns its camera or microphone on.</p></section>
<section id=perms hidden><h2>Site permissions</h2><div id=pe></div></section>
<section id=past hidden><h2 class=hd>History<button class=new id=dh>Delete all</button></h2><div id=hi></div></section>
<section id=keys hidden><h2>Controls</h2><div id=ct></div></section>
<script>%GO%
const D=%DATA%;
// Sub pages; the plugin has to know when one is open, because Back then returns to the hub.
function page(id){for(const s of document.querySelectorAll('section'))s.hidden=s.id!=id;scrollTo(0,0);P('sub\t'+(id=='hub'?'':id))}
[['past','History','M12 7v5l3 2M21 12a9 9 0 1 1-3-6.7M21 3v5h-5'],['media','Camera, sound','M3 7h12v10H3zM15 11l6-3v8l-6-3'],['perms','Permissions','M6 11h12v9H6zM8 11V8a4 4 0 0 1 8 0v3'],['keys','Controls','M7 7h10a5 5 0 0 1 0 10H7A5 5 0 0 1 7 7zM8 10v4M6 12h4M16 12h.01']].forEach(([id,txt,d])=>{
 const c=el('div','card',txt,()=>page(id));c.insertAdjacentHTML('afterbegin','<svg viewBox="0 0 24 24"><path d="'+d+'"/></svg>');mo.append(c)});
const X=fn=>{const e=el('div','x','',fn);e.innerHTML='<svg viewBox="0 0 16 16"><path d="M3 3l10 10M13 3L3 13"/></svg>';return e};
function el(tag,cls,txt,fn){const e=document.createElement(tag);if(cls)e.className=cls;if(txt)e.textContent=txt;if(fn)e.onclick=fn;return e}
D.tabs.forEach((t,i)=>{const r=el('div','row'+(i==D.active?' on':''),'',()=>P('tab\t'+i));
 r.append(el('span','',t[0]||t[1]||'New tab'),X(e=>{e.stopPropagation();P('close\t'+i)}));tabs.append(r)});
nt.onclick=()=>P('new');if(D.tabs.length>7){nt.disabled=true;nt.textContent='Limit: 8 tabs'}
function pick(box,list,cur,cmd){list.forEach(([v,txt])=>{const e=el('div','row'+(v==cur?' on':''),'',()=>{for(const x of box.children)x.className='row';e.className='row on';P(cmd+'\t'+v)});e.append(el('span','',txt));box.append(e)})}
pick(ca,[['phone','Gameplay'],['off','Off (real webcams only)']],D.cam,'cam');
pick(sh,[['game','Gameplay with sound'],['phone','Phone screen, no sound']],D.scr,'scr');
pick(au,[['site','Website decides'],...D.mics.map(m=>['mic:'+m[0],m[0]]),['game','Game audio'],['mix','Microphone + game audio']],D.aud,'aud');
if(!D.perms.length)pe.append(el('small','','No website has asked yet'));
D.perms.forEach(x=>{const e=el('div','row');const [k,o]=x[1].split(' '),w=el('div');w.append(el('span','',o.replace('https://','')),el('small','',({phonecam:'Gameplay camera',gameaudio:'Game audio',microphone:'Real microphone',webcam:'Real webcam'})[k]));
 e.append(w,el('small','',x[0]=='allow'?'Allowed':'Blocked'),X(()=>{e.remove();P('forget\t'+x[1])}));pe.append(e)});
const nobm=()=>{if(!bm.children.length){ed.hidden=true;bm.append(el('small','','Nothing yet'))}};
ed.onclick=()=>ed.classList.toggle('on',bm.classList.toggle('edit'));
D.bm.forEach(b=>{const c=el('div','card',b[0]||b[1],()=>{if(!bm.classList.contains('edit'))return P('go\t'+b[1]);P('unbm\t'+b[1]);c.remove();nobm()}),h=(b[1].match(/^https?:\/\/([^\/:?#]+\.[a-z]{2,})(?=[\/:?#]|$)/i)||[])[1];
 // Many sites have no usable /favicon.ico (Discord, Instagram), so Google's icon service gets the host name; never localhost or an IP.
 if(h){const i=new Image;i.onerror=()=>i.remove();i.src='https://www.google.com/s2/favicons?sz=64&domain='+h;c.prepend(i)}bm.append(c)});nobm();
const none=()=>{dh.hidden=true;hi.replaceChildren(el('small','','Nothing yet'))};if(!D.hist.length)none();
let sure=false;dh.onclick=()=>{if(sure){P('clearhist');return none()}sure=true;dh.textContent='Really delete all?'};
// (x) = round button, [x] = key
const KEYS=[['Cursor','Stick(L)','[&larr;][&uarr;][&darr;][&rarr;]'],['Click','(A)','[Enter]'],['Select text','Hold(A)Stick(L)',''],['Scroll','Stick(R)','[PgUp][PgDn]'],['Zoom','[LB][RB]','[Ctrl][+][-]'],
['Back','(B)','[Backspace]'],['Menu','(Y)','[Home]'],['Reload','','[F5]'],['New tab','','[Ctrl][T]'],['Close tab','','[Ctrl][W]'],['Address bar','','[Ctrl][L]'],['Leave text field','','[&uarr;][&darr;]'],['Close browser','Hold(B)','[End]'],['Leave, keep running','Hold(Y)','Hold[Y]']]
;
// Only the controls of the device in use (pad = 1 controller, 0 keyboard); the plugin calls this again when it changes.
function scheme(pad){ct.replaceChildren();for(const k of KEYS){const x=k[pad?1:2];if(!x)continue;const e=el('span');e.innerHTML=x.replace(/\[(.+?)\]/g,'<kbd>$1</kbd>').replace(/\((.+?)\)/g,'<kbd class=o>$1</kbd>');ct.append(el('div','',k[0]),e)}}
scheme(D.pad);
D.hist.forEach(h=>{const r=el('div','row','',()=>P('go\t'+h[1]));r.append(el('span','',h[0]||h[1]));hi.append(r)});
</script>)HTML";

// Injected into every document. Clicks, wheel and typing are real input (DevTools protocol, see below);
// these helpers only answer questions and handle the selection. ca() = arrow keys the text field can use:
// 1 = left and right, 2 = up, 4 = down (not in an empty field, nor up / down where the text ends).
static const wchar_t* HELPERS = LR"JS(addEventListener('DOMContentLoaded',()=>{const s=document.createElement('style');s.textContent='::-webkit-scrollbar{width:0;height:0}input,textarea,[contenteditable]{caret-color:#4c8dff!important}';document.head&&document.head.append(s)});
window.__vb={
ed(e){e=e||document.activeElement;while(e&&e.shadowRoot&&e.shadowRoot.activeElement)e=e.shadowRoot.activeElement;return !!e&&(e.isContentEditable||/^(INPUT|TEXTAREA|SELECT)$/.test(e.tagName))},
sel(){const a=document.activeElement;if(this.ed(a)&&a.selectionStart!=null)return a.value.substring(a.selectionStart,a.selectionEnd);return String(getSelection())},
ca(){let e=document.activeElement;while(e&&e.shadowRoot&&e.shadowRoot.activeElement)e=e.shadowRoot.activeElement;if(!e)return 0;
if(e.isContentEditable)return e.textContent?1:0;if(!e.value)return 0;if(e.tagName=='TEXTAREA')return 1|(e.selectionStart>0?2:0)|(e.selectionEnd<e.value.length?4:0);
return e.tagName=='INPUT'&&/^(text|search|url|tel|password|email|number)$/.test(e.type)?1:0},
copy(cut){const s=this.sel();if(cut&&s)document.execCommand('delete');return s||(cut?'':location.href)},
all(){const a=document.activeElement;if(this.ed(a)&&a.select)a.select();else document.execCommand('selectAll')},
// Instagram reels, d = 1 next, -1 previous, 0 only ask. 0 = no reel here (scroll normally), 1 = done, 2 = needs a finger swipe.
reel(d){if(!/(^|\.)instagram\.com$/.test(location.hostname)||!/^\/(reels?|direct)\b/.test(location.pathname))return 0;
const H=innerHeight,vs=[...document.querySelectorAll('video')].map(v=>[v,v.getBoundingClientRect()]).filter(([v,r])=>r.width>=innerWidth*.6&&r.height>=H*.6).sort((a,b)=>a[1].top-b[1].top);
let c=-1;vs.forEach(([v,r],i)=>{if(r.bottom>0&&r.top<H&&(c<0||Math.abs(r.top)<Math.abs(vs[c][1].top)))c=i});if(c<0)return 0;if(!d)return 1;
let s=vs[c][0].parentElement;while(s&&!(s.scrollHeight>s.clientHeight+20&&/auto|scroll/.test(getComputedStyle(s).overflowY)))s=s.parentElement;s=s||document.scrollingElement;
const top=s===document.scrollingElement?0:Math.max(0,s.getBoundingClientRect().top),n=vs[c+d],y=s.scrollTop;
s.scrollBy({top:n?n[1].top-top:d*vs[c][1].height,behavior:'instant'});return s.scrollTop!==y||d<0&&y<=0?1:2}};)JS";

// Video sites start every clip muted. Unmute the one in the middle of the screen, until the user mutes one with the
// site's own button; every other clip on the page is muted, so the last reel is not heard under the new one.
// Chromium pauses a clip that is unmuted before the first click on the page, so wait for that click.
static const wchar_t* SOUND_JS = LR"JS((()=>{const h=location.hostname;if(top!==window||!/(^|\.)(instagram|tiktok|youtube|facebook)\.com$/.test(h))return;
let off=false,tap=0,last=null,n=0;const heard=new WeakSet(),mine=new WeakSet();
const set=(v,m)=>{mine.add(v);v.muted=m};
const sync=()=>{if(/youtube|facebook/.test(h)&&!/^\/(shorts|watch|reel)/.test(location.pathname)||!navigator.userActivation.hasBeenActive)return;
let best=null,d=1e9;const vs=[...document.querySelectorAll('video')].filter(v=>!v.paused);
for(const v of vs){const r=v.getBoundingClientRect(),y=(r.top+r.bottom)/2;if(r.width<innerWidth/3||r.bottom<=0||r.top>=innerHeight||r.right<=0||r.left>=innerWidth)continue;const k=Math.abs(y-innerHeight/2);if(k<d){d=k;best=v}}
if(!best)return;for(const v of vs)if(v!==best&&!v.muted)set(v,true);
if(best!==last){last=best;n=0}if(!best.muted)heard.add(best);else if(!off&&Date.now()-tap>600&&n++<20){heard.add(best);set(best,false)}};
addEventListener('pointerdown',()=>{tap=Date.now()},true);
addEventListener('volumechange',e=>{const v=e.target;if(v.tagName!='VIDEO'||mine.delete(v)||Date.now()-tap>600)return;if(!v.muted)off=false;else if(heard.has(v)&&!v.paused)off=true},true);
addEventListener('playing',()=>setTimeout(sync),true);setInterval(sync,150)})();)JS";

// Instagram sizes a reel opened from a chat as 9:16 from its height. This phone is shorter than a real one, so the box
// ends before the right edge and cuts off the buttons there: stretch such boxes to the whole width, same height.
static const wchar_t* WIDE_JS = LR"JS((()=>{if(top!==window||!/(^|\.)instagram\.com$/.test(location.hostname))return;
setInterval(()=>{const W=innerWidth;document.querySelectorAll('video').forEach(v=>{for(let e=v;e&&e!==document.body;e=e.parentElement){
const a=e.getBoundingClientRect();if(a.width>W-3||a.width<W*.6||Math.abs(a.left)>2||a.height<innerHeight*.6)continue;
const s=(k,x)=>e.style.setProperty(k,x,'important');s('width',W+'px');s('min-width',W+'px');s('max-width','none');
if(Math.abs(e.getBoundingClientRect().height-a.height)>2)s('height',a.height+'px')}})},300)})();)JS";

// Adds a camera with the gameplay picture and the game's sound to navigator.mediaDevices. Runs in every document before the
// page's own code. It can only ask: the plugin takes the origin from WebView2 and the answer from the user.
// Pictures and sound come through one shared buffer: 3 pictures (BGRX), 100 packets of 10 ms stereo float, 4 JPEGs of
// the phone screen. Screen sharing (getDisplayMedia) is the gameplay with its
// sound or the phone's display (menu), never the PC's desktop or windows.
static const wchar_t* CAM_JS = LR"JS((()=>{
const W=window.chrome&&chrome.webview,md=navigator.mediaDevices,MD=window.MediaDevices&&MediaDevices.prototype,G=window.MediaStreamTrackGenerator,VF=window.VideoFrame,AD=window.AudioData;
if(!W||!md||!G||!VF||!AD)return;
delete window.showOpenFilePicker;  // would open Windows Explorer; websites then use <input type=file> = the camera roll
const post=W.postMessage.bind(W),realGum=MD.getUserMedia,realEnum=MD.enumerateDevices;
const CW=1280,CH=720,PIC=CW*CH*4,SND=3840,SW=690,SH=1206,SBAR=120,SHOT=1<<20,CAM='gta-vi-gameplay',SCREEN='gta-vi-phone-screen',GAME='gta-vi-game-audio',MIX='gta-vi-mic-and-game';
const LABEL={[CAM]:'GTA VI Gameplay',[SCREEN]:'GTA VI Phone Screen',[GAME]:'GTA VI Game Audio',[MIX]:'Microphone + GTA VI Game Audio'};
let buf=null,ids=0,snd=0,card=null;
const wait=new Map(),sinks={cam:new Set(),game:new Set(),screen:new Set()},opening={cam:0,game:0,screen:0};
const req=verb=>new Promise(r=>{wait.set(++ids,r);post('gta\t'+verb+'\t'+ids)});
const put=(kind,make)=>{let d;for(const w of sinks[kind])if(w.desiredSize>0){d=d||make();w.write(d.clone()).catch(()=>{})}if(d)d.close()};
const closed=()=>{if(!card){card=new OffscreenCanvas(CW,CH);const c=card.getContext('2d');c.fillStyle='#101317';c.fillRect(0,0,CW,CH);c.fillStyle='#fff';c.textAlign='center';
 c.font='600 44px system-ui';c.fillText('No picture',CW/2,CH/2-10);c.font='28px system-ui';c.fillStyle='#8a929c';c.fillText('The game is minimized',CW/2,CH/2+44)}return card};
const now=()=>Math.round(performance.now()*1000);
let sc=null,chain=Promise.resolve();
const paint=f=>{if(!sc){sc=new OffscreenCanvas(SW,SH).getContext('2d',{alpha:false});sc.fillStyle='#101317';sc.fillRect(0,0,SW,SH)}f(sc)};
const show=()=>{if(sc)put('screen',()=>new VF(sc.canvas,{timestamp:now()}))};
const text=(c,a,b)=>{c.fillStyle='#101317';c.fillRect(0,0,SW,SH);c.textAlign='center';c.fillStyle='#fff';c.font='600 44px system-ui';c.fillText(a,SW/2,SH/2-10);c.fillStyle='#8a929c';c.font='26px system-ui';c.fillText(b,SW/2,SH/2+44)};
W.addEventListener('sharedbufferreceived',e=>{buf=e.getBuffer()});
W.addEventListener('message',e=>{const d=e.data;if(!d||!d.gta)return;
 if(d.gta=='r'){const f=wait.get(d.id);wait.delete(d.id);if(f)f(d)}
 else if(d.gta=='s'){  // phone screen: a new JPEG of the page or the bar, or (i<0) twice a second "still the same" / "closed"
  const j=d.i<0||!buf?null:new Blob([new Uint8Array(buf,3*PIC+100*SND+d.i*SHOT,d.n).slice()],{type:'image/jpeg'});
  chain=chain.then(async()=>{if(j){const b=await createImageBitmap(j);paint(c=>c.drawImage(b,0,d.bar?0:SBAR));b.close()}else if(!d.on)paint(c=>text(c,'Phone screen is off','Open the Browser or Camera app'));show()}).catch(()=>{})}
 else if(d.gta=='v'&&d.s&&buf){const f=new VF(new Uint8Array(buf,d.i*PIC,PIC),{format:'BGRX',codedWidth:CW,codedHeight:CH,timestamp:now()});
  paint(c=>{c.fillStyle='#000';c.fillRect(0,0,SW,SH);c.drawImage(f,(CW-CH)/2,0,CH,CH,0,(SH-SW)/2,SW,SW)});show();if(d.c)put('cam',()=>f.clone());f.close()}
 else if(d.gta=='v')put('cam',()=>d.i<0||!buf?new VF(closed(),{timestamp:now()}):new VF(new Uint8Array(buf,d.i*PIC,PIC),{format:'BGRX',codedWidth:CW,codedHeight:CH,timestamp:now()}));
 else if(d.gta=='a'&&buf)put('game',()=>new AD({format:'f32',sampleRate:48000,numberOfChannels:2,numberOfFrames:480,timestamp:snd+=10000,data:new Float32Array(buf,3*PIC+d.i*SND,SND/4)}));
 else if(d.gta=='c')md.dispatchEvent(new Event('devicechange'))});
// A track that looks like a device: name, settings, and `done` once it and all its clones are stopped.
function own(t,id,set,done,n={c:0}){n.c++;let live=true;const stop=t.stop.bind(t),clone=t.clone.bind(t),get=t.getSettings.bind(t);
 const def=(k,v)=>Object.defineProperty(t,k,{value:v,configurable:true,writable:true});
 def('label',LABEL[id]);def('stop',()=>{stop();if(live){live=false;if(!--n.c)done()}});def('clone',()=>{const c=own(clone(),id,set,done,n);c.enabled=t.enabled;return c});
 def('getSettings',()=>({...get(),...set,deviceId:id,groupId:'gta-vi'}));
 def('getCapabilities',()=>id==CAM||id==SCREEN?{deviceId:id,groupId:'gta-vi',width:{min:1,max:set.width},height:{min:1,max:set.height},frameRate:{min:1,max:30}}:{deviceId:id,groupId:'gta-vi'});
 def('applyConstraints',()=>Promise.resolve());return t}
const realClone=MediaStream.prototype.clone;
MediaStream.prototype.clone=function(){return this.getTracks().some(t=>Object.values(LABEL).includes(t.label))?new MediaStream(this.getTracks().map(t=>t.clone())):realClone.call(this)};
async function open(kind,id,set){opening[kind]++;try{
 const r=await req(kind);if(!r.ok)throw new DOMException('Permission denied','NotAllowedError');
 const g=new G({kind:kind=='game'?'audio':'video'}),w=g.writable.getWriter();w.closed.catch(()=>{});sinks[kind].add(w);
 return own(g.clone(),id,set,()=>{sinks[kind].delete(w);g.stop();if(!sinks[kind].size&&!opening[kind])post('gta\tstop '+kind+'\t0')})
 }finally{opening[kind]--}}
)JS" LR"JS(const list=x=>{const d=x&&x.deviceId;return d==null?[]:[].concat(typeof d=='object'&&!Array.isArray(d)?d.exact??d.ideal??[]:d).filter(i=>i&&i!='default')};
const plain=x=>{const y={...Object(x)};delete y.deviceId;return y};
async function mic(want,pick){  // the microphone chosen in the browser menu, found by its name
 let s=await realGum.call(md,{audio:want});post('gta\tmic\t0');if(!pick)return s;
 const name=(await req('q')).aud.slice(4);if(!name)return s;
 const d=(await realEnum.call(md)).find(d=>d.kind=='audioinput'&&d.deviceId!='default'&&d.deviceId!='communications'&&d.label.startsWith(name));
 if(!d||s.getAudioTracks()[0].getSettings().deviceId==d.deviceId)return s;
 s.getTracks().forEach(t=>t.stop());return realGum.call(md,{audio:{...plain(want),deviceId:{exact:d.deviceId}}})}
MD.getUserMedia=async function getUserMedia(c){
 const V=c&&c.video,A=c&&c.audio;if(!V&&!A)return realGum.call(md,c);
 const s=await req('q'),vi=list(V),ai=list(A),out=[];
 const cam=V&&s.cam!='off'&&(!vi.length||vi.includes(CAM));
 let a=!A?'':s.aud!='site'?s.aud:ai.includes(GAME)?'game':ai.includes(MIX)?'mix':'site';
 // ponytail: always 1280x720; smaller exact sizes are not cut down, only impossible ones are refused
 if(cam)for(const [k,m] of [['width',CW],['height',CH],['frameRate',30]]){const q=V[k];if(q&&(q.exact>m||q.min>m))throw new OverconstrainedError(k,'')}
 try{
  if(cam)out.push(await open('cam',CAM,{width:CW,height:CH,aspectRatio:CW/CH,frameRate:30}));
  const g=a=='game'||a=='mix'?await open('game',GAME,{sampleRate:48000,channelCount:2,echoCancellation:false}):null;
  if(g)out.push(g);
  if(a=='mix'){
   const m=await mic(ai.includes(MIX)||ai.includes(GAME)?plain(A):A,false),x=new AudioContext({sampleRate:48000}),d=x.createMediaStreamDestination();
   x.createMediaStreamSource(m).connect(d);x.createMediaStreamSource(new MediaStream([g])).connect(d);x.resume();
   out[out.indexOf(g)]=own(d.stream.getAudioTracks()[0],MIX,{},()=>{m.getTracks().forEach(t=>t.stop());g.stop();x.close()});
  }else if(a&&a!='game')out.push(...(await mic(A,a.startsWith('mic:'))).getTracks());
  if(V&&!cam)out.push(...(await realGum.call(md,{video:V})).getTracks());
 }catch(e){out.forEach(t=>t.stop());throw e}
 return new MediaStream(out)};
MD.getDisplayMedia=async function getDisplayMedia(c){
 if(c&&c.video===false)throw new TypeError('video is required');
 if(!navigator.userActivation.isActive)throw new DOMException('getDisplayMedia needs a click','InvalidStateError');
 const s=await req('q'),as={displaySurface:'monitor',logicalSurface:true,cursor:'always'};
 if(s.scr=='game'&&s.cam!='off'){
  const out=[await open('cam',CAM,{width:CW,height:CH,aspectRatio:CW/CH,frameRate:30,...as})];
  if(c&&c.audio)try{out.push(await open('game',GAME,{sampleRate:48000,channelCount:2,echoCancellation:false}))}catch(e){}  // sound refused: picture only
  return new MediaStream(out)}
 return new MediaStream([await open('screen',SCREEN,{width:SW,height:SH,aspectRatio:SW/SH,frameRate:30,...as})])};
MD.enumerateDevices=async function enumerateDevices(){
 const s=await req('q'),r=await realEnum.call(md),add=(id,kind,ok)=>{if(!ok&&r.some(d=>d.kind==kind))return null;
  const d=Object.create(InputDeviceInfo.prototype),v={deviceId:ok?id:'',groupId:ok?'gta-vi':'',kind,label:ok?LABEL[id]:''};
  for(const k in v)Object.defineProperty(d,k,{value:v[k],enumerable:true});Object.defineProperty(d,'toJSON',{value:()=>v});return d};
 // a real webcam that was never allowed has no name and no id: nobody can choose it, so it is not listed
 return [...(s.cam=='off'?[]:[add(CAM,'videoinput',s.okcam)]),...r.filter(d=>!(s.cam!='off'&&s.okcam&&d.kind=='videoinput'&&!d.deviceId)),s.okgame&&add(GAME,'audioinput',1),s.okgame&&add(MIX,'audioinput',1)].filter(Boolean)};
})();)JS";

static std::wstring repl(std::wstring s, const std::wstring& from, const std::wstring& to) {
    size_t i = s.find(from);
    return i == std::wstring::npos ? s : s.replace(i, from.size(), to);
}

// Any text as a JS string literal (everything but ASCII letters/digits/space as \uXXXX).
static std::wstring js_str(const std::wstring& s) {
    std::wstring r = L"'";
    for (wchar_t c : s) {
        if (iswalnum(c) && c < 128 || c == L' ') r += c;
        else { wchar_t b[8]; swprintf(b, 8, L"\\u%04x", (unsigned)c); r += b; }
    }
    return r + L"'";
}

// Text as a JSON string literal (everything but ASCII letters/digits/space escaped).
static std::wstring json_q(const std::wstring& s) {
    std::wstring r = js_str(s);
    r.front() = r.back() = L'"';
    return r;
}

// ExecuteScript returns JSON; decode a JSON string result.
static std::wstring json_str(const wchar_t* j) {
    std::wstring r;
    if (!j || *j != L'"') return r;
    for (const wchar_t* p = j + 1; *p && *p != L'"'; p++) {
        if (*p != L'\\') { r += *p; continue; }
        switch (*++p) {
        case L'n': r += L'\n'; break; case L't': r += L'\t'; break; case L'r': r += L'\r'; break;
        case L'b': r += L'\b'; break; case L'f': r += L'\f'; break;
        case L'u': { wchar_t h[5] = {}; wcsncpy_s(h, p + 1, 4); r += (wchar_t)wcstoul(h, nullptr, 16); p += 4; break; }
        case 0: return r;
        default: r += *p;
        }
    }
    return r;
}

static std::wstring host_of(const std::wstring& u) {
    if (u.rfind(L"about:", 0) == 0 || u.rfind(L"data:", 0) == 0) return L"";
    size_t a = u.find(L"://"); a = a == std::wstring::npos ? 0 : a + 3;
    size_t b = u.find_first_of(L"/?#", a);
    std::wstring h = u.substr(a, b == std::wstring::npos ? std::wstring::npos : b - a);
    return h.rfind(L"www.", 0) == 0 ? h.substr(4) : h;
}

//////////////////////////////////////////////////////////// bookmarks / history files

static std::wstring utf8_to_w(const std::string& s) {
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}
static std::string w_to_utf8(const std::wstring& w) {
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
    return s;
}

static void load_list(const wchar_t* name, std::vector<Entry>& out) {
    HANDLE f = CreateFileW((g_data + name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    std::string t(GetFileSize(f, nullptr), '\0'); DWORD got = 0;
    ReadFile(f, t.data(), (DWORD)t.size(), &got, nullptr); CloseHandle(f); t.resize(got);
    std::wstring w = utf8_to_w(t);
    size_t i = 0;
    while (i < w.size()) {
        size_t e = w.find(L'\n', i); if (e == std::wstring::npos) e = w.size();
        std::wstring line = w.substr(i, e - i); i = e + 1;
        size_t tab = line.find(L'\t');
        if (tab != std::wstring::npos && tab > 0) out.push_back({line.substr(0, tab), line.substr(tab + 1)});
    }
}

static void save_list(const wchar_t* name, const std::vector<Entry>& in) {
    std::wstring w;
    for (auto& e : in) {
        std::wstring t = e.t; for (auto& c : t) if (c == L'\t' || c == L'\n' || c == L'\r') c = L' ';
        w += e.u + L"\t" + t + L"\n";
    }
    std::string s = w_to_utf8(w);
    HANDLE f = CreateFileW((g_data + name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD put = 0; WriteFile(f, s.data(), (DWORD)s.size(), &put, nullptr); CloseHandle(f);
}

static int find_entry(const std::vector<Entry>& v, const std::wstring& u) {
    for (size_t i = 0; i < v.size(); i++) if (v[i].u == u) return (int)i;
    return -1;
}

static void add_history(const std::wstring& u, const std::wstring& t) {
    if (host_of(u).empty()) return;
    int i = find_entry(g_hist, u);
    if (i == 0 && g_hist[0].t == t) return;
    if (i >= 0) g_hist.erase(g_hist.begin() + i);
    g_hist.insert(g_hist.begin(), {u, t});
    if (g_hist.size() > 100) g_hist.resize(100);
    save_list(L"history.tsv", g_hist);
}

//////////////////////////////////////////////////////////// views

static Tab* active_tab() { return g_active >= 0 && g_active < (int)g_tabs.size() ? g_tabs[g_active] : nullptr; }
static ICoreWebView2* shown() { if (g_menu_open) return g_menu; Tab* t = active_tab(); return t ? t->v : nullptr; }

static std::wstring source(ICoreWebView2* v) {
    std::wstring r; LPWSTR u = nullptr;
    if (v && SUCCEEDED(v->get_Source(&u)) && u) { r = u; CoTaskMemFree(u); }
    return r;
}
static std::wstring title(ICoreWebView2* v) {
    std::wstring r; LPWSTR u = nullptr;
    if (v && SUCCEEDED(v->get_DocumentTitle(&u)) && u) { r = u; CoTaskMemFree(u); }
    return r;
}

static void js(ICoreWebView2* v, const std::wstring& code) { if (v) v->ExecuteScript(code.c_str(), nullptr); }

static std::wstring live_text();
static bool g_picking;     // the camera roll is open instead of the menu
static int g_bar_gen = 1;  // bumps whenever the bar picture should be re-captured
static ULONGLONG g_bar_until;  // look again until then: scripts and input reach the picture a little later
static void bar_changed() { g_bar_gen++; g_bar_until = GetTickCount64() + 400; }

static void emit(std::string_view name, const char* json) {
    if (!g_host || g_host->size < offsetof(vise_host_api_v1, emit_event) + sizeof(void*) || !g_host->emit_event) return;
    vise_sv n{name.data(), name.size()}, p{json, strlen(json)};
    g_host->emit_event(g_host->ctx, &n, &p, 1);  // 1 = on the next script tick (we are not on that thread)
}

static int g_arrows;                 // arrow keys that move the text cursor (bits of __vb.ca)
static ULONGLONG g_arrows_check;     // when to ask the page again (0 = no need)
static void set_arrows(int bits, bool force = false) {
    if (bits == g_arrows && !force) return;
    g_arrows = bits;
    char j[30]; sprintf_s(j, "{\"arrows\":%d}", bits);
    emit("browser_keys", j);
}
static void end_typing() { g_rep.stop(); g_arrows_check = 0; set_arrows(0); }
static void set_focus(ICoreWebView2* v) {
    end_typing();
    if (g_focus == g_bar && v != g_bar) { js(g_bar, L"u.blur()"); bar_changed(); }  // every view believes it has the focus
    g_focus = v;
}
static void bar_update() {
    Tab* t = active_tab();
    std::wstring u = t ? source(t->v) : L"";
    if (u.rfind(L"about:", 0) == 0) u.clear();
    wchar_t tail[120];
    swprintf(tail, 120, (L",menu:%d,star:%d,tabs:%d,load:%d,live:'" + live_text() + L"'})").c_str(), g_menu_open, find_entry(g_bm, u) >= 0 && !u.empty(), (int)g_tabs.size(), t && t->loading);
    js(g_bar, L"upd({url:" + js_str(u) + L",host:" + js_str(g_menu_open ? (g_picking ? L"Camera roll" : L"") : host_of(u)) + tail);
    bar_changed();
}

// Views stay "visible" and are parked outside the window instead: a WebView hidden with
// put_IsVisible(FALSE) kept returning its old picture after being shown again.
static void place(ICoreWebView2Controller* c, bool on) {
    c->put_IsVisible(TRUE);
    c->put_Bounds(on ? RECT{0, BAR, W, H} : RECT{W + 50, BAR, 2 * W + 50, H});
}
static void show_views() {
    for (int i = 0; i < (int)g_tabs.size(); i++) place(g_tabs[i]->c, !g_menu_open && i == g_active);
    if (g_menuc) place(g_menuc, g_menu_open);
}

static std::vector<Entry> g_perm, g_media;  // permissions.tsv / media.tsv
static std::wstring setting(const wchar_t* k, const wchar_t* def) { int i = find_entry(g_media, k); return i < 0 ? def : g_media[i].t; }

// The controls page shows the device used last.
static void use_pad(bool pad) {
    if (pad == g_pad) return;
    g_pad = pad;
    if (g_menu_open && !g_picking) js(g_menu, pad ? L"scheme(1)" : L"scheme(0)");
}
// Any button or stick. Uses the XInput the game has loaded (VISE's proxy); without one only A counts.
static bool pad_moved() {
    struct State { DWORD packet; WORD buttons; BYTE lt, rt; SHORT axis[4]; };
    static auto get = (DWORD(WINAPI*)(DWORD, State*))GetProcAddress(GetModuleHandleW(L"xinput1_4.dll"), "XInputGetState");
    static ULONGLONG next;
    if (!get || GetTickCount64() < next) return false;
    next = GetTickCount64() + 150;
    for (DWORD i = 0; i < 4; i++) {
        State s{};
        if (get(i, &s)) continue;
        if (s.buttons || s.lt > 60 || s.rt > 60) return true;
        for (SHORT a : s.axis) if (a > 12000 || a < -12000) return true;
    }
    return false;
}

static void menu_render() {
    if (!g_menu) return;
    g_sub = false;
    auto pairs = [](const std::vector<Entry>& v, size_t max) {
        std::wstring r = L"[";
        for (size_t i = 0; i < v.size() && i < max; i++) r += (i ? L"," : L"") + (L"[" + js_str(v[i].t) + L"," + js_str(v[i].u) + L"]");
        return r + L"]";
    };
    std::vector<Entry> tabs;
    for (Tab* t : g_tabs) { std::wstring u = source(t->v); tabs.push_back({u.rfind(L"about:", 0) == 0 ? L"" : u, title(t->v)}); }
    std::vector<Entry> mics;
    for (auto& m : mic_names()) mics.push_back({L"", m});
    std::wstring data = L"{pad:" + std::to_wstring(g_pad) + L",active:" + std::to_wstring(g_active) + L",tabs:" + pairs(tabs, MAX_TABS) +
                        L",cam:" + js_str(setting(L"cam", L"phone")) + L",scr:" + js_str(setting(L"scr", L"game")) + L",aud:" + js_str(setting(L"aud", L"site")) +
                        L",mics:" + pairs(mics, 12) + L",perms:" + pairs(g_perm, 60) + L",bm:" + pairs(g_bm, 40) + L",hist:" + pairs(g_hist, 30) + L"}";
    std::wstring html = repl(repl(MENU_HTML, L"%GO%", GO_JS), L"%DATA%", data);
    g_menu->NavigateToString(html.c_str());
}

//////////////////////////////////////////////////////////// camera roll (file uploads)

// The website's open file question: file input `node` in view v. v = null: none.
static struct { ICoreWebView2* v; int node; bool multi; } g_pick;
static std::vector<std::wstring> g_roll;  // file names in browser_data\camera_roll, newest first

// Copies the phone's photos out of the game's storage (VODKA: "ASAV" file, "JPEG" at 384, its length at 392, picture at 396).
// GA8* is the square picture, GA4* the same one with blurred sides. Never writes there.
static void load_roll() {
    struct P { ULONGLONG t; std::wstring name; };
    std::vector<P> all;
    std::wstring dir = g_data + L"camera_roll\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    auto each = [](const std::wstring& pat, auto fn) {
        WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(pat.c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do if (fd.cFileName[0] != L'.') fn(fd); while (FindNextFileW(h, &fd));
        FindClose(h);
    };
    wchar_t base[MAX_PATH] = {};
    // ponytail: test folder or VODKA's default folder; other runners keep photos elsewhere and show an empty roll
    if (!GetEnvironmentVariableW(L"BROWSER_ROLL_DIR", base, MAX_PATH)) ExpandEnvironmentStringsW(L"%APPDATA%\\app.skuza.vodka\\data", base, MAX_PATH);
    std::wstring root = std::wstring(base) + L"\\";
    each(root + L"*", [&](const WIN32_FIND_DATAW& t) {
        if (!(t.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return;
        std::wstring from = root + t.cFileName + L"\\storage\\";
        each(from + L"GA8*", [&](const WIN32_FIND_DATAW& p) {
            std::wstring n = p.cFileName; n = L"GTA_" + n + L".jpg";
            if (GetFileAttributesW((dir + n).c_str()) == INVALID_FILE_ATTRIBUTES) {
                HANDLE f = CreateFileW((from + p.cFileName).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (f == INVALID_HANDLE_VALUE) return;
                std::string b(min(GetFileSize(f, nullptr), 8u << 20), '\0'); DWORD got = 0;
                ReadFile(f, b.data(), (DWORD)b.size(), &got, nullptr); CloseHandle(f);
                UINT32 len = 0;
                if (got < 400 || memcmp(&b[0], "ASAV", 4) || memcmp(&b[384], "JPEG", 4) || (memcpy(&len, &b[392], 4), len < 4 || len > got - 396) || memcmp(&b[396], "\xff\xd8", 2)) return;
                f = CreateFileW((dir + n).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
                if (f == INVALID_HANDLE_VALUE) return;
                WriteFile(f, &b[396], len, &got, nullptr); CloseHandle(f);
            }
            all.push_back({(ULONGLONG)p.ftLastWriteTime.dwHighDateTime << 32 | p.ftLastWriteTime.dwLowDateTime, n});
        });
    });
    std::sort(all.begin(), all.end(), [](const P& a, const P& b) { return a.t > b.t; });
    g_roll.clear();
    for (auto& p : all) g_roll.push_back(p.name);
    each(dir + L"GTA_*.jpg", [&](const WIN32_FIND_DATAW& p) {  // deleted on the phone: our copy goes too
        if (std::find(g_roll.begin(), g_roll.end(), p.cFileName) == g_roll.end()) DeleteFileW((dir + p.cFileName).c_str());
    });
}

static void roll_render() {
    load_roll();
    winrt::com_ptr<ICoreWebView2_3> v3;
    if (!g_menu || FAILED(g_menu->QueryInterface(IID_PPV_ARGS(v3.put())))) return;
    v3->SetVirtualHostNameToFolderMapping(L"camera-roll.invalid", (g_data + L"camera_roll").c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);  // this view only
    std::wstring d = std::wstring(L"{multi:") + (g_pick.multi ? L"1" : L"0") + L",n:[";
    for (size_t i = 0; i < g_roll.size() && i < 300; i++) d += (i ? L"," : L"") + js_str(g_roll[i]);
    g_menu->NavigateToString(repl(repl(ROLL_HTML, L"%GO%", GO_JS), L"%DATA%", d + L"]}").c_str());
}

static void set_menu(bool open) {
    g_menu_open = open;
    g_sub = false;
    if (!open) g_pick.v = nullptr;
    g_picking = g_pick.v != nullptr;
    if (open) { if (g_pick.v) roll_render(); else menu_render(); }
    set_focus(shown());
    show_views();
    bar_update();
}

static std::wstring g_ua;  // WebView2's own (desktop) user agent
static void setup_view(ICoreWebView2Controller* c, ICoreWebView2* v, RECT r, double zoom, bool site) {
    ICoreWebView2Controller3* c3 = nullptr;
    if (SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&c3))) && c3) {
        c3->put_ShouldDetectMonitorScaleChanges(FALSE); c3->put_RasterizationScale(1.0); c3->Release();
    }
    c->put_ZoomFactor(zoom);
    c->put_Bounds(r);
    ICoreWebView2Settings* s = nullptr; ICoreWebView2Settings2* s2 = nullptr;
    if (SUCCEEDED(v->get_Settings(&s)) && s) {
        if (site && SUCCEEDED(s->QueryInterface(IID_PPV_ARGS(&s2))) && s2) {
            if (g_ua.empty()) { LPWSTR u = nullptr; if (SUCCEEDED(s2->get_UserAgent(&u)) && u) { g_ua = u; CoTaskMemFree(u); } }
            s2->put_UserAgent(UA); s2->Release();
        }
        s->put_AreDefaultContextMenusEnabled(FALSE);
        s->put_IsStatusBarEnabled(FALSE);
        s->Release();
    }
    v->AddScriptToExecuteOnDocumentCreated(HELPERS, nullptr);
    if (site) { v->AddScriptToExecuteOnDocumentCreated(CAM_JS, nullptr); v->AddScriptToExecuteOnDocumentCreated(SOUND_JS, nullptr); v->AddScriptToExecuteOnDocumentCreated(WIDE_JS, nullptr); }
    // The host window never gets real focus (the game keeps it), so tell Chromium the page is focused:
    // otherwise no text cursor is drawn in input fields and selections are grey.
    v->CallDevToolsProtocolMethod(L"Emulation.setFocusEmulationEnabled", L"{\"enabled\":true}",
        new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT, LPCWSTR) -> HRESULT { return S_OK; }));
}

static void create_tab(const std::wstring& url);

//////////////////////////////////////////////////////////// camera and microphone for websites

// Who gets the live pictures / sound: one entry per document (f = null: the tab's main document).
struct Live { Tab* t; ICoreWebView2Frame2* f; std::wstring origin; bool cam, game, screen; ICoreWebView2SharedBuffer* b; BYTE* p; int vi, ai, si; };
static const size_t SHOT = 1 << 20, SHOTS_AT = 3 * (size_t)CAM_BYTES + 100 * sizeof(Packet);  // phone screen: 4 JPEGs of up to 1 MB
// An open question to the user. `key` = "<kind> <origin>"; done(allowed) runs exactly once.
struct Ask { int id; std::wstring key; Tab* t; ICoreWebView2Frame2* f; std::function<void(bool)> done; };
static std::vector<Live> g_live;
static std::vector<Ask> g_ask;
static Camera g_camera; static GameSound g_sound;
static bool g_cellcam;               // the phone's Camera app is open (told by Luau)
static bool g_mic_live;              // Windows says our WebView2 is recording
static std::wstring g_shown_live;
static ULONGLONG g_last_pic;
static size_t g_last_hash;           // last page picture (0 = send a fresh one)
static int g_bar_done;               // bar generation last captured (0 = send a fresh picture)

static void reply(ICoreWebView2* v, ICoreWebView2Frame2* f, const std::wstring& json) {
    if (f) f->PostWebMessageAsJson(json.c_str()); else if (v) v->PostWebMessageAsJson(json.c_str());
}

// "https://host[:port]" of a page that may use devices at all (https or this PC), else "".
static std::wstring origin_of(const std::wstring& u) {
    size_t a = u.find(L"://");
    if (a == std::wstring::npos) return L"";
    std::wstring o = u.substr(0, u.find_first_of(L"/?#", a + 3)), rest = o.substr(a + 3), host = rest.substr(0, rest.rfind(L':'));
    if (rest.empty() || rest.find(L'@') != std::wstring::npos) return L"";
    return o.rfind(L"https://", 0) == 0 || (o.rfind(L"http://", 0) == 0 && (host == L"localhost" || host == L"127.0.0.1")) ? o : L"";
}

static bool allowed(const wchar_t* kind, const std::wstring& origin) {
    int i = find_entry(g_perm, std::wstring(kind) + L" " + origin);
    return !origin.empty() && i >= 0 && g_perm[i].t == L"allow";
}

static bool any_live(bool Live::*what) { for (auto& l : g_live) if (l.*what) return true; return false; }

static std::wstring live_text() {
    bool cam = any_live(&Live::cam), mic = g_mic_live || any_live(&Live::game);
    for (Tab* t : g_tabs) cam |= t->webcam;
    std::wstring s = any_live(&Live::screen) ? L"LIVE" : L"";
    if (cam) s += s.empty() ? L"CAM" : L" CAM";
    if (mic) s += s.empty() ? L"MIC" : L" MIC";
    return s;
}

// Red sign in the bar, and for Luau (which shows it while the browser is closed).
static void show_live(bool again) {
    std::wstring s = live_text();
    if (s != g_shown_live) { g_shown_live = s; bar_update(); } else if (!again) return;
    bool pic = s.find(L"CAM") != s.npos || s.find(L"LIVE") != s.npos;  // Luau then watches for the Camera app
    char j[60]; sprintf_s(j, "{\"cam\":%s,\"mic\":%s}", pic ? "true" : "false", s.find(L"MIC") != s.npos ? "true" : "false");
    emit("browser_live", j);
}

// The webcam is live: the whole game picture, or the Camera app's square while that is open.
// The Camera app's picture is also part of a shared phone screen, whatever the webcam is set to.
static bool cam_on() { return setting(L"cam", L"phone") != L"off"; }

// Starts and stops the capture threads: they only run while a website uses them.
static void sources() {
    bool web = any_live(&Live::cam) && cam_on(), cam = web || (any_live(&Live::screen) && g_cellcam);
    bool square = g_cellcam;  // the whole game picture; with the Camera app open only that
    if (g_camera.w.running() && (!cam || g_camera.square != square)) g_camera.stop();
    if (cam && !g_camera.w.running()) {
        if (HWND w = game_window(g_win)) g_camera.start(w, square, GetCurrentThreadId(), logs); else logs("browser: game window not found");
    }
    if (!web) g_last_pic = 0;  // "camera is closed" card at once
    bool game = any_live(&Live::game);
    if (!game && g_sound.w.running()) g_sound.stop();
    if (game && !g_sound.w.running()) {
        UINT32 pid = 0;
        for (Tab* t : g_tabs) if (SUCCEEDED(t->v->get_BrowserProcessId(&pid)) && pid) break;
        if (pid) g_sound.start(GetCurrentProcessId(), pid, GetCurrentThreadId(), logs);
    }
    show_live(false);
}

static void send_picture() {
    std::lock_guard lk(g_camera.mx);
    if (!g_camera.fresh) return;
    g_camera.fresh = false;
    bool web = cam_on();
    if (web) g_last_pic = GetTickCount64();
    for (auto& l : g_live) if (bool c = l.cam && web, s = l.screen && g_cellcam; c || s) {
        l.vi = (l.vi + 1) % 3;
        memcpy(l.p + (size_t)l.vi * CAM_BYTES, g_camera.pic.data(), CAM_BYTES);
        reply(l.t->v, l.f, L"{\"gta\":\"v\",\"i\":" + std::to_wstring(l.vi) + (c ? L",\"c\":1" : L"") + (s ? L",\"s\":1}" : L"}"));
    }
}

// The pictures the phone shows (they are made for the game anyway) also go to websites that got the phone screen.
static void send_screen(bool bar, std::string_view jpg) {
    if (jpg.size() > SHOT || g_cellcam) return;
    for (auto& l : g_live) if (l.screen) {
        l.si = (l.si + 1) % 4;
        memcpy(l.p + SHOTS_AT + l.si * SHOT, jpg.data(), jpg.size());
        reply(l.t->v, l.f, L"{\"gta\":\"s\",\"i\":" + std::to_wstring(l.si) + L",\"n\":" + std::to_wstring(jpg.size()) + (bar ? L",\"bar\":1}" : L"}"));
    }
}

static void send_sound() {
    std::lock_guard lk(g_sound.mx);
    for (; !g_sound.out.empty(); g_sound.out.pop_front())
        for (auto& l : g_live) if (l.game) {
            l.ai = (l.ai + 1) % 100;
            memcpy(l.p + 3 * (size_t)CAM_BYTES + l.ai * sizeof(Packet), &g_sound.out.front(), sizeof(Packet));
            reply(l.t->v, l.f, L"{\"gta\":\"a\",\"i\":" + std::to_wstring(l.ai) + L"}");
        }
}

static void media_tick() {  // every timer tick (10 ms)
    ULONGLONG t = GetTickCount64();
    if (t - g_last_pic > 500 && any_live(&Live::cam)) {  // no picture: switched off, game minimized
        g_last_pic = t;
        for (auto& l : g_live) if (l.cam) reply(l.t->v, l.f, L"{\"gta\":\"v\",\"i\":-1}");
    }
    static ULONGLONG beat;
    if (t - beat > 500) {  // a still or closed phone screen: viewers who join later need a picture too
        beat = t;
        for (auto& l : g_live) if (l.screen) reply(l.t->v, l.f, g_on || g_cellcam ? L"{\"gta\":\"s\",\"i\":-1,\"on\":1}" : L"{\"gta\":\"s\",\"i\":-1}");
    }
    static ULONGLONG next; static bool was;
    if (t < next) return;
    next = t + 1000;
    UINT32 pid = 0; bool granted = false;
    for (Tab* x : g_tabs) if (x->mic || allowed(L"microphone", origin_of(source(x->v)))) { granted = true; x->v->get_BrowserProcessId(&pid); }
    g_mic_live = granted && mic_in_use(pid);
    bool on = !live_text().empty();
    show_live(on || was);  // repeated, so a reloaded script knows too
    was = on;
}

static void show_ask() {
    if (g_ask.empty()) { js(g_bar, L"ask(0,'','')"); bar_changed(); return; }
    auto& k = g_ask.front().key;
    size_t sp = k.find(L' ');
    std::wstring kind = k.substr(0, sp), o = k.substr(sp + 1);
    if (o.rfind(L"https://", 0) == 0) o = o.substr(8);
    js(g_bar, L"ask(" + std::to_wstring(g_ask.front().id) + L"," + js_str(o) + L"," +
       js_str(kind == L"phonecam" ? L"the gameplay picture" : kind == L"gameaudio" ? L"the game audio" : kind == L"microphone" ? L"your REAL microphone" : kind == L"phonescreen" ? L"your phone screen" : L"your REAL webcam") + L")");
    bar_changed();
}

// Tells WebView2 about a microphone answer too. It hides the names and ids of all microphones from websites on every new
// page until it knows (Discord then finds no microphone). `then` runs when it is done.
static void mic_state(const std::wstring& origin, bool allow, std::function<void()> then) {
    winrt::com_ptr<ICoreWebView2_13> v; winrt::com_ptr<ICoreWebView2Profile> p; winrt::com_ptr<ICoreWebView2Profile4> p4;
    if (!g_bar || FAILED(g_bar->QueryInterface(IID_PPV_ARGS(v.put()))) || FAILED(v->get_Profile(p.put())) || FAILED(p->QueryInterface(IID_PPV_ARGS(p4.put()))) ||
        FAILED(p4->SetPermissionState(COREWEBVIEW2_PERMISSION_KIND_MICROPHONE, origin.c_str(), allow ? COREWEBVIEW2_PERMISSION_STATE_ALLOW : COREWEBVIEW2_PERMISSION_STATE_DEFAULT,
            new Cb<ICoreWebView2SetPermissionStateCompletedHandler, HRESULT>([then](HRESULT) -> HRESULT { then(); return S_OK; })))) then();
}
static void devices_changed() { for (Tab* x : g_tabs) reply(x->v, nullptr, L"{\"gta\":\"c\"}"); }

// Remembered answer, or a question in the address bar. Nothing is granted until the user says so.
static void ask(const wchar_t* kind, const std::wstring& origin, Tab* t, ICoreWebView2Frame2* f, std::function<void(bool)> done) {
    static int ids;
    if (origin.empty() || g_ask.size() > 20) { done(false); return; }
    std::wstring key = std::wstring(kind) + L" " + origin;
    if (int i = find_entry(g_perm, key); i >= 0) { done(g_perm[i].t == L"allow"); return; }
    g_ask.push_back({++ids, key, t, f, std::move(done)});
    show_ask();
}

static void answer(int id, bool yes) {
    if (g_ask.empty() || g_ask.front().id != id) return;
    std::wstring key = g_ask.front().key;
    if (key.rfind(L"phonescreen ", 0) != 0) {  // sharing the screen is asked every time, like in any browser
        g_perm.insert(g_perm.begin(), {key, yes ? L"allow" : L"block"});
        save_list(L"permissions.tsv", g_perm);
    }
    std::vector<Ask> same, rest;
    for (auto& a : g_ask) (a.key == key ? same : rest).push_back(std::move(a));
    g_ask = std::move(rest);
    for (auto& a : same) a.done(yes);
    if (yes && key.rfind(L"microphone ", 0) == 0) mic_state(key.substr(11), true, devices_changed);
    show_ask();
}

static void drop(size_t i) { g_live[i].b->Close(); g_live[i].b->Release(); g_live.erase(g_live.begin() + i); }

// A document went away (f = null: the whole tab with its frames): stop its streams, forget its questions.
static void page_gone(Tab* t, ICoreWebView2Frame2* f, bool update = true) {
    if (!f) t->mic = t->webcam = false;
    for (size_t i = g_live.size(); i-- > 0;) if (g_live[i].t == t && (!f || g_live[i].f == f)) drop(i);
    std::vector<Ask> gone, rest;
    for (auto& a : g_ask) (a.t == t && (!f || a.f == f) ? gone : rest).push_back(std::move(a));
    g_ask = std::move(rest);
    for (auto& a : gone) a.done(false);
    if (update) { if (!gone.empty()) show_ask(); sources(); }
}

static void forget(const std::wstring& key) {  // permission removed in the menu: also ends what is running
    int i = find_entry(g_perm, key);
    if (i < 0) return;
    g_perm.erase(g_perm.begin() + i);
    save_list(L"permissions.tsv", g_perm);
    std::wstring origin = key.substr(key.find(L' ') + 1);
    auto reload = [origin] { for (Tab* t : g_tabs) {
        bool uses = origin_of(source(t->v)) == origin || t->mic || t->webcam;  // a real device can only be taken back by a reload
        for (auto& l : g_live) uses |= l.t == t && l.origin == origin;
        if (uses) { page_gone(t, nullptr); t->v->Reload(); }
    } };
    if (key.rfind(L"microphone ", 0) == 0) mic_state(origin, false, reload); else reload();
}

static bool start_live(Tab* t, ICoreWebView2Frame2* f, const std::wstring& origin, bool Live::*what) {
    size_t i = 0;
    while (i < g_live.size() && (g_live[i].t != t || g_live[i].f != f)) i++;
    if (i == g_live.size()) {
        Live l{t, f, origin};
        winrt::com_ptr<ICoreWebView2Environment12> env; winrt::com_ptr<ICoreWebView2_17> v; winrt::com_ptr<ICoreWebView2Frame4> f4;
        if (FAILED(g_env->QueryInterface(IID_PPV_ARGS(env.put()))) || FAILED(env->CreateSharedBuffer(SHOTS_AT + 4 * SHOT, &l.b))) return false;
        HRESULT hr = l.b->get_Buffer(&l.p);
        if (SUCCEEDED(hr)) {
            if (f) { hr = f->QueryInterface(IID_PPV_ARGS(f4.put())); if (SUCCEEDED(hr)) hr = f4->PostSharedBufferToScript(l.b, COREWEBVIEW2_SHARED_BUFFER_ACCESS_READ_ONLY, nullptr); }
            else { hr = t->v->QueryInterface(IID_PPV_ARGS(v.put())); if (SUCCEEDED(hr)) hr = v->PostSharedBufferToScript(l.b, COREWEBVIEW2_SHARED_BUFFER_ACCESS_READ_ONLY, nullptr); }
        }
        if (FAILED(hr)) { l.b->Close(); l.b->Release(); return false; }
        g_live.push_back(l);
    }
    g_live[i].*what = true;
    if (what == &Live::screen) { g_last_hash = 0; g_bar_done = 0; }  // a still page has no new picture by itself: send both once
    sources();
    return true;
}

// The only things a website can say: "what is set up?", "I want the camera / game audio", "I'm done".
static void on_page_msg(Tab* t, ICoreWebView2Frame2* f, const std::wstring& uri, const std::wstring& m) {
    if (m.rfind(L"gta\t", 0) != 0) return;
    size_t e = m.find(L'\t', 4);
    if (e == std::wstring::npos) return;
    std::wstring verb = m.substr(4, e - 4), id = std::to_wstring(_wtoi(m.c_str() + e + 1)), origin = origin_of(uri);
    if (verb == L"q") {
        std::wstring aud = setting(L"aud", L"site");
        if (aud.rfind(L"mic:", 0) == 0 && !allowed(L"microphone", origin)) aud = L"mic:";  // device name only for sites that may use it
        reply(t->v, f, L"{\"gta\":\"r\",\"id\":" + id + L",\"cam\":" + json_q(setting(L"cam", L"phone")) + L",\"scr\":" + json_q(setting(L"scr", L"game")) + L",\"aud\":" + json_q(aud) +
              L",\"okcam\":" + (allowed(L"phonecam", origin) ? L"1" : L"0") + L",\"okgame\":" + (allowed(L"gameaudio", origin) ? L"1" : L"0") + L"}");
    } else if (verb == L"mic") {  // it records now (allowed earlier: no PermissionRequested), so the call goes on with the browser closed
        if (allowed(L"microphone", origin) || allowed(L"microphone", origin_of(source(t->v)))) t->mic = true;
    } else if (verb == L"cam" || verb == L"game" || verb == L"screen") {
        bool Live::*what = verb == L"cam" ? &Live::cam : verb == L"game" ? &Live::game : &Live::screen;
        ask(verb == L"cam" ? L"phonecam" : verb == L"game" ? L"gameaudio" : L"phonescreen", origin, t, f, [=](bool yes) {
            yes = yes && start_live(t, f, origin, what);
            reply(t->v, f, L"{\"gta\":\"r\",\"id\":" + id + L",\"ok\":" + (yes ? L"1}" : L"0}"));
        });
    } else if (verb == L"stop cam" || verb == L"stop game" || verb == L"stop screen") {
        for (size_t i = g_live.size(); i-- > 0;) if (g_live[i].t == t && g_live[i].f == f) {
            (verb == L"stop cam" ? g_live[i].cam : verb == L"stop game" ? g_live[i].game : g_live[i].screen) = false;  // the buffer stays until the document goes
        }
        sources();
    }
}

static std::wstring take(LPWSTR s) { std::wstring r = s ? s : L""; CoTaskMemFree(s); return r; }

template <class A> static void page_msg(Tab* t, ICoreWebView2Frame2* f, A* a) {
    LPWSTR u = nullptr, s = nullptr;
    if (FAILED(a->TryGetWebMessageAsString(&s))) return;
    std::wstring m = take(s);
    a->get_Source(&u);
    on_page_msg(t, f, take(u), m);
}

static void watch_frame(Tab* t, ICoreWebView2Frame* fr) {
    ICoreWebView2Frame2* f = nullptr; EventRegistrationToken tok;
    if (FAILED(fr->QueryInterface(IID_PPV_ARGS(&f))) || !f) return;  // released in Destroyed
    f->add_WebMessageReceived(new Cb<ICoreWebView2FrameWebMessageReceivedEventHandler, ICoreWebView2Frame*, ICoreWebView2WebMessageReceivedEventArgs*>(
        [t, f](ICoreWebView2Frame*, ICoreWebView2WebMessageReceivedEventArgs* a) -> HRESULT { page_msg(t, f, a); return S_OK; }), &tok);
    f->add_ContentLoading(new Cb<ICoreWebView2FrameContentLoadingEventHandler, ICoreWebView2Frame*, ICoreWebView2ContentLoadingEventArgs*>(
        [t, f](ICoreWebView2Frame*, ICoreWebView2ContentLoadingEventArgs*) -> HRESULT { page_gone(t, f); return S_OK; }), &tok);
    f->add_Destroyed(new Cb<ICoreWebView2FrameDestroyedEventHandler, ICoreWebView2Frame*, IUnknown*>(
        [t, f](ICoreWebView2Frame*, IUnknown*) -> HRESULT { page_gone(t, f); f->Release(); return S_OK; }), &tok);
    winrt::com_ptr<ICoreWebView2Frame7> f7;
    if (SUCCEEDED(fr->QueryInterface(IID_PPV_ARGS(f7.put()))))
        f7->add_FrameCreated(new Cb<ICoreWebView2FrameChildFrameCreatedEventHandler, ICoreWebView2Frame*, ICoreWebView2FrameCreatedEventArgs*>(
            [t](ICoreWebView2Frame*, ICoreWebView2FrameCreatedEventArgs* a) -> HRESULT {
                winrt::com_ptr<ICoreWebView2Frame> c; if (SUCCEEDED(a->get_Frame(c.put())) && c) watch_frame(t, c.get()); return S_OK; }), &tok);
}

static void media_events(Tab* t) {
    EventRegistrationToken tok;
    t->v->add_WebMessageReceived(new Cb<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*>(
        [t](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a) -> HRESULT { page_msg(t, nullptr, a); return S_OK; }), &tok);
    t->v->add_ContentLoading(new Cb<ICoreWebView2ContentLoadingEventHandler, ICoreWebView2*, ICoreWebView2ContentLoadingEventArgs*>(
        [t](ICoreWebView2*, ICoreWebView2ContentLoadingEventArgs*) -> HRESULT { page_gone(t, nullptr); return S_OK; }), &tok);
    t->v->add_ProcessFailed(new Cb<ICoreWebView2ProcessFailedEventHandler, ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs*>(
        [t](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* a) -> HRESULT {
            COREWEBVIEW2_PROCESS_FAILED_KIND k;
            if (SUCCEEDED(a->get_ProcessFailedKind(&k)) && (k == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED || k == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED)) page_gone(t, nullptr);
            return S_OK; }), &tok);
    // Real microphone / webcam. Other permissions keep WebView2's own handling.
    t->v->add_PermissionRequested(new Cb<ICoreWebView2PermissionRequestedEventHandler, ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs*>(
        [t](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* a) -> HRESULT {
            COREWEBVIEW2_PERMISSION_KIND k; LPWSTR u = nullptr; ICoreWebView2Deferral* d = nullptr;
            if (FAILED(a->get_PermissionKind(&k)) || (k != COREWEBVIEW2_PERMISSION_KIND_MICROPHONE && k != COREWEBVIEW2_PERMISSION_KIND_CAMERA)) return S_OK;
            a->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
            winrt::com_ptr<ICoreWebView2PermissionRequestedEventArgs3> a3;  // our list decides every time
            if (SUCCEEDED(a->QueryInterface(IID_PPV_ARGS(a3.put())))) a3->put_SavesInProfile(FALSE);
            if (FAILED(a->GetDeferral(&d)) || !d) return S_OK;
            a->AddRef(); a->get_Uri(&u);
            bool mic = k == COREWEBVIEW2_PERMISSION_KIND_MICROPHONE;
            ask(mic ? L"microphone" : L"webcam", origin_of(take(u)), t, nullptr, [=](bool yes) {
                if (yes) { (mic ? t->mic : t->webcam) = true; a->put_State(COREWEBVIEW2_PERMISSION_STATE_ALLOW); }
                d->Complete(); d->Release(); a->Release();
                show_live(false);
            });
            return S_OK;
        }), &tok);
    // Real screen sharing would offer the desktop and other windows in a dialog nobody can see: refused. CAM_JS shares the phone screen instead.
    winrt::com_ptr<ICoreWebView2_27> v27; winrt::com_ptr<ICoreWebView2_4> v4;
    if (SUCCEEDED(t->v->QueryInterface(IID_PPV_ARGS(v27.put()))))
        v27->add_ScreenCaptureStarting(new Cb<ICoreWebView2ScreenCaptureStartingEventHandler, ICoreWebView2*, ICoreWebView2ScreenCaptureStartingEventArgs*>(
            [](ICoreWebView2*, ICoreWebView2ScreenCaptureStartingEventArgs* a) -> HRESULT { a->put_Cancel(TRUE); a->put_Handled(TRUE); return S_OK; }), &tok);
    if (SUCCEEDED(t->v->QueryInterface(IID_PPV_ARGS(v4.put()))))
        v4->add_FrameCreated(new Cb<ICoreWebView2FrameCreatedEventHandler, ICoreWebView2*, ICoreWebView2FrameCreatedEventArgs*>(
            [t](ICoreWebView2*, ICoreWebView2FrameCreatedEventArgs* a) -> HRESULT {
                winrt::com_ptr<ICoreWebView2Frame> f; if (SUCCEEDED(a->get_Frame(f.put())) && f) watch_frame(t, f.get()); return S_OK; }), &tok);
}

// Discord sends phones to its app, so it gets the desktop user agent and the whole width.
static void user_agent(Tab* t, ICoreWebView2NavigationStartingEventArgs* a) {
    LPWSTR u = nullptr; a->get_Uri(&u);
    std::wstring h = host_of(take(u));
    bool desktop = h == L"discord.com" || (h.size() > 12 && h.compare(h.size() - 12, 12, L".discord.com") == 0);
    if (desktop == t->desktop) return;
    t->desktop = desktop;
    winrt::com_ptr<ICoreWebView2Settings> s; winrt::com_ptr<ICoreWebView2Settings2> s2;
    if (SUCCEEDED(t->v->get_Settings(s.put())) && SUCCEEDED(s->QueryInterface(IID_PPV_ARGS(s2.put())))) s2->put_UserAgent(desktop ? g_ua.c_str() : UA);
    t->zoom = desktop ? 1.0 : ZOOM;
    t->c->put_ZoomFactor(t->zoom);
}

static int tab_index(ICoreWebView2* v);
static void on_ui_msg(const std::wstring& m) {  // from the bar and the menu page only (never from websites)
    size_t tab = m.find(L'\t');
    std::wstring cmd = m.substr(0, tab), arg = tab == std::wstring::npos ? L"" : m.substr(tab + 1);
    Tab* t = active_tab();
    if (cmd == L"go" && !arg.empty()) {
        if (t) t->v->Navigate(arg.c_str()); else create_tab(arg);
        set_menu(false);
    } else if (cmd == L"back") {
        if (g_menu_open && g_sub) js(g_menu, L"page('hub')"); else if (g_menu_open) set_menu(false); else if (t) t->v->GoBack();
    } else if (cmd == L"unbm") {
        int i = find_entry(g_bm, arg);
        if (i < 0) return;
        g_bm.erase(g_bm.begin() + i);
        save_list(L"bookmarks.tsv", g_bm);
        bar_update();
    } else if (cmd == L"clearhist") {
        g_hist.clear();
        save_list(L"history.tsv", g_hist);
    } else if (cmd == L"sub") {
        g_sub = g_menu_open && !arg.empty();
    } else if (cmd == L"menu") {
        set_menu(!g_menu_open);
    } else if (cmd == L"star" && t) {
        std::wstring u = source(t->v);
        if (host_of(u).empty()) return;
        int i = find_entry(g_bm, u);
        if (i >= 0) g_bm.erase(g_bm.begin() + i); else g_bm.insert(g_bm.begin(), {u, title(t->v)});
        save_list(L"bookmarks.tsv", g_bm);
        bar_update();
    } else if (cmd == L"tab") {
        int i = _wtoi(arg.c_str());
        if (i >= 0 && i < (int)g_tabs.size()) g_active = i;
        set_menu(false);
    } else if (cmd == L"close") {
        int i = _wtoi(arg.c_str());
        if (i < 0 || i >= (int)g_tabs.size()) return;
        page_gone(g_tabs[i], nullptr);
        bool typing_here = g_focus == g_tabs[i]->v;
        g_tabs[i]->c->Close(); g_tabs[i]->c->Release(); g_tabs[i]->v->Release(); delete g_tabs[i];
        g_tabs.erase(g_tabs.begin() + i);
        if (g_active >= i && g_active > 0) g_active--;
        if (typing_here) set_focus(shown());  // Ctrl+W
        if (g_tabs.empty()) create_tab(L""); else { menu_render(); show_views(); bar_update(); }
    } else if (cmd == L"new") {
        create_tab(L"");
    } else if (cmd == L"cam" || cmd == L"aud" || cmd == L"scr") {
        int i = find_entry(g_media, cmd);
        if (i < 0) g_media.push_back({cmd, arg}); else g_media[i].t = arg;
        save_list(L"media.tsv", g_media);
        devices_changed();
        sources();
    } else if (cmd == L"perm") {
        int id = 0, yes = 0;
        if (swscanf_s(arg.c_str(), L"%d %d", &id, &yes) == 2) answer(id, yes == 1);
    } else if (cmd == L"forget") {
        forget(arg);
    } else if (cmd == L"roll") {  // chosen photos: "<index> <index>..."
        std::wstring files; wchar_t* p = arg.data();
        for (wchar_t* e; *p; p = e) {
            unsigned long i = wcstoul(p, &e, 10);
            if (e == p) break;
            if (i < g_roll.size()) files += (files.empty() ? L"" : L",") + json_q(g_data + L"camera_roll\\" + g_roll[i]);
        }
        if (g_pick.v && tab_index(g_pick.v) >= 0 && !files.empty())
            g_pick.v->CallDevToolsProtocolMethod(L"DOM.setFileInputFiles", (L"{\"files\":[" + files + L"],\"backendNodeId\":" + std::to_wstring(g_pick.node) + L"}").c_str(),
                new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT hr, LPCWSTR) -> HRESULT { if (FAILED(hr)) logs("browser: photo not accepted by the page"); return S_OK; }));
        set_menu(false);
    }
}

static void listen_ui(ICoreWebView2* v) {
    EventRegistrationToken tok;
    v->add_WebMessageReceived(new Cb<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*>(
        [](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a) -> HRESULT {
            LPWSTR s = nullptr;
            if (SUCCEEDED(a->TryGetWebMessageAsString(&s)) && s) { on_ui_msg(s); CoTaskMemFree(s); }
            return S_OK;
        }), &tok);
}

static int tab_index(ICoreWebView2* v) {
    for (int i = 0; i < (int)g_tabs.size(); i++) if (g_tabs[i]->v == v) return i;
    return -1;
}

// New tab; empty url = Google.
static bool in_call(Tab* t) {
    bool call = t->mic || t->webcam;
    for (auto& l : g_live) call |= l.t == t;
    return call;
}

// Another site in the tab of a call would end it (address bar, bookmark, link, back): that site gets a tab of its own.
static bool keep_call(Tab* t, ICoreWebView2NavigationStartingEventArgs* a) {
    LPWSTR p = nullptr; a->get_Uri(&p);
    std::wstring u = take(p);
    if (!in_call(t) || host_of(u) == host_of(source(t->v))) return false;
    a->put_Cancel(TRUE);
    if ((int)g_tabs.size() < MAX_TABS) create_tab(u); else set_menu(true);  // full: the user closes one there
    return true;
}

static void create_tab(const std::wstring& url) {
    if (!g_env) return;
    if ((int)g_tabs.size() >= MAX_TABS) { if (Tab* t = active_tab(); t && !url.empty()) t->v->Navigate(url.c_str()); return; }
    g_env->CreateCoreWebView2Controller(g_win, new Cb<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller*>(
        [url](HRESULT hr, ICoreWebView2Controller* c) -> HRESULT {
            if (FAILED(hr) || !c) { logs("browser: tab creation failed"); return S_OK; }
            Tab* t = new Tab; t->c = c; c->AddRef(); c->get_CoreWebView2(&t->v);
            setup_view(c, t->v, RECT{0, BAR, W, H}, ZOOM, true);
            EventRegistrationToken tok;
            auto refresh = [](ICoreWebView2* v) { if (tab_index(v) == g_active) bar_update(); };
            t->v->add_SourceChanged(new Cb<ICoreWebView2SourceChangedEventHandler, ICoreWebView2*, ICoreWebView2SourceChangedEventArgs*>(
                [refresh](ICoreWebView2* v, ICoreWebView2SourceChangedEventArgs*) -> HRESULT { refresh(v); return S_OK; }), &tok);
            t->v->add_DocumentTitleChanged(new Cb<ICoreWebView2DocumentTitleChangedEventHandler, ICoreWebView2*, IUnknown*>(
                [refresh](ICoreWebView2* v, IUnknown*) -> HRESULT { add_history(source(v), title(v)); refresh(v); return S_OK; }), &tok);
            t->v->add_NavigationStarting(new Cb<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*>(
                [t, refresh](ICoreWebView2* v, ICoreWebView2NavigationStartingEventArgs* a) -> HRESULT { if (keep_call(t, a)) return S_OK; user_agent(t, a); t->loading = true; if (v == g_focus) end_typing(); refresh(v); return S_OK; }), &tok);
            t->v->add_NavigationCompleted(new Cb<ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*>(
                [t, refresh](ICoreWebView2* v, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT { t->loading = false; refresh(v); return S_OK; }), &tok);
            t->v->add_NewWindowRequested(new Cb<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*>(
                [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) -> HRESULT {  // target=_blank -> new tab
                    LPWSTR u = nullptr; a->put_Handled(TRUE);
                    if (SUCCEEDED(a->get_Uri(&u)) && u) { create_tab(u); CoTaskMemFree(u); }
                    return S_OK;
                }), &tok);
            media_events(t);
            // File inputs open the camera roll. ponytail: not in iframes from other sites, those still get the Windows dialog
            winrt::com_ptr<ICoreWebView2DevToolsProtocolEventReceiver> files;
            if (SUCCEEDED(t->v->GetDevToolsProtocolEventReceiver(L"Page.fileChooserOpened", files.put())))
                files->add_DevToolsProtocolEventReceived(new Cb<ICoreWebView2DevToolsProtocolEventReceivedEventHandler, ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs*>(
                    [t](ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* a) -> HRESULT {
                        LPWSTR s = nullptr; a->get_ParameterObjectAsJson(&s);
                        std::wstring j = take(s); size_t n = j.find(L"\"backendNodeId\":");
                        if (n == j.npos || g_menu_open || active_tab() != t) return S_OK;
                        g_pick = {t->v, _wtoi(j.c_str() + n + 16), j.find(L"selectMultiple") != j.npos};
                        set_menu(true);
                        return S_OK;
                    }), &tok);
            for (auto [m, p] : {std::pair{L"Page.enable", L"{}"}, {L"Page.setInterceptFileChooserDialog", L"{\"enabled\":true}"}})
                t->v->CallDevToolsProtocolMethod(m, p, new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT, LPCWSTR) -> HRESULT { return S_OK; }));
            g_tabs.push_back(t);
            g_active = (int)g_tabs.size() - 1;
            t->v->Navigate(url.empty() ? L"https://www.google.com/" : url.c_str());
            set_menu(false);
            return S_OK;
        }));
}

static void create_ui(const wchar_t* html_or_null, RECT r, ICoreWebView2Controller** oc, ICoreWebView2** ov, std::function<void()> then) {
    std::wstring html = html_or_null ? repl(html_or_null, L"%GO%", GO_JS) : L"";
    g_env->CreateCoreWebView2Controller(g_win, new Cb<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller*>(
        [=](HRESULT hr, ICoreWebView2Controller* c) -> HRESULT {
            if (FAILED(hr) || !c) { logs("browser: ui view failed"); return S_OK; }
            *oc = c; c->AddRef(); c->get_CoreWebView2(ov);
            setup_view(c, *ov, r, ZOOM, false);
            listen_ui(*ov);
            if (!html.empty()) (*ov)->NavigateToString(html.c_str());
            then();
            return S_OK;
        }));
}

//////////////////////////////////////////////////////////// frames

static std::wstring pic_path(const wchar_t* kind, long long n, const wchar_t* ext) {
    return g_root + L"scripts\\browser\\" + kind + L"_" + std::to_wstring(n) + ext;
}

// Capture a view as JPEG into memory; done(bytes) on success.
static void capture(ICoreWebView2* v, std::function<void(std::string_view)> done, std::function<void()> failed) {
    IStream* s = nullptr;
    if (!v || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &s))) { failed(); return; }
    HRESULT hr = v->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_JPEG, s,
        new Cb<ICoreWebView2CapturePreviewCompletedHandler, HRESULT>([s, done, failed](HRESULT hr) -> HRESULT {
            HGLOBAL g = nullptr; STATSTG st{};
            if (SUCCEEDED(hr) && SUCCEEDED(GetHGlobalFromStream(s, &g)) && SUCCEEDED(s->Stat(&st, STATFLAG_NONAME))) {
                const char* p = (const char*)GlobalLock(g);
                done(std::string_view(p, (size_t)st.cbSize.QuadPart));
                GlobalUnlock(g);
            } else failed();
            s->Release();
            return S_OK;
        }));
    if (FAILED(hr)) { s->Release(); failed(); }
}

static bool write_pic(const wchar_t* kind, long long n, std::string_view bytes) {
    std::wstring tmp = pic_path(kind, n, L".tmp");
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0; WriteFile(f, bytes.data(), (DWORD)bytes.size(), &put, nullptr); CloseHandle(f);
    MoveFileExW(tmp.c_str(), pic_path(kind, n, L".jpg").c_str(), MOVEFILE_REPLACE_EXISTING);
    DeleteFileW(pic_path(kind, n - 8, L".jpg").c_str());
    return true;
}

// Page: frames written ahead (want..want+2) so Luau never waits a round trip; unchanged pictures are
// skipped, so a still page costs the game nothing (and VISE logs nothing).
// A capture never finishes if its page hangs or its tab closes, so it only counts as running for CAP_WAIT ms.
// The start time (0 = none) also tells a late answer from the current capture.
static const ULONGLONG CAP_WAIT = 2000;
static ULONGLONG g_cap_page, g_cap_bar;
static bool cap_running(ULONGLONG& started, const char* what) {
    if (!started) return false;
    if (GetTickCount64() - started < CAP_WAIT) return true;
    logs(what);
    started = 0;
    return false;
}
static long long g_next = -1;
static ICoreWebView2* g_last_view;
static void capture_page() {
    ICoreWebView2* v = shown();
    if (!v || g_want < 0 || cap_running(g_cap_page, "browser: page picture timed out")) return;
    if (g_next < g_want || g_next > g_want + 8) { g_next = g_want; g_last_hash = 0; }  // Luau restarted / reopened
    if (g_next > g_want + 2) return;
    const ULONGLONG id = g_cap_page = GetTickCount64();
    long long n = g_next;
    capture(v, [n, v, id](std::string_view b) {
        if (g_cap_page != id) return;
        size_t h = std::hash<std::string_view>{}(b);
        if (h != g_last_hash || v != g_last_view) {
            if (write_pic(L"frame", n, b) && n == g_next) { g_next++; g_last_hash = h; g_last_view = v; send_screen(false, b); }
        }
        g_cap_page = 0;
    }, [id] { if (g_cap_page == id) g_cap_page = 0; });
}

static size_t g_bar_hash;
static long long g_bar_written = -1;
static void capture_bar() {
    if (!g_bar || g_bwant < 0 || cap_running(g_cap_bar, "browser: bar picture timed out")) return;
    if (g_bwant != g_bar_written + 1) g_bar_done = 0;  // Luau wants a new one (reopened / restarted)
    if (g_bar_done == g_bar_gen && GetTickCount64() > g_bar_until) return;
    if (!g_bar_done) g_bar_hash = 0;
    const ULONGLONG id = g_cap_bar = GetTickCount64();
    long long n = g_bwant; int gen = g_bar_gen;
    capture(g_bar, [n, gen, id](std::string_view b) {
        if (g_cap_bar != id) return;
        size_t h = std::hash<std::string_view>{}(b);
        if (h == g_bar_hash) g_bar_done = gen;
        else if (write_pic(L"bar", n, b)) { g_bar_written = n; g_bar_done = gen; g_bar_hash = h; send_screen(true, b); }
        g_cap_bar = 0;
    }, [id] { if (g_cap_bar == id) g_cap_bar = 0; });
}

//////////////////////////////////////////////////////////// real input (DevTools protocol: trusted, like a real mouse/keyboard)

static void cdp(ICoreWebView2* v, const wchar_t* method, const std::wstring& json) {
    if (v) v->CallDevToolsProtocolMethod(method, json.c_str(),
        new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT, LPCWSTR) -> HRESULT { return S_OK; }));
}

// type: mouseMoved / mousePressed / mouseReleased / mouseWheel. x, y in CSS px of that view.
static void mouse(ICoreWebView2* v, const wchar_t* type, double x, double y, bool held, double wheel = 0) {
    bool button = !wcscmp(type, L"mousePressed") || !wcscmp(type, L"mouseReleased") || held;
    wchar_t b[300];
    swprintf(b, 300, L"{\"type\":\"%s\",\"x\":%.1f,\"y\":%.1f,\"button\":\"%s\",\"buttons\":%d,\"clickCount\":1,\"deltaX\":0,\"deltaY\":%.1f}",
             type, x, y, button ? L"left" : L"none", held ? 1 : 0, wheel);
    cdp(v, L"Input.dispatchMouseEvent", b);
}

static void key(ICoreWebView2* v, const wchar_t* name, int vk, bool enter_text) {
    wchar_t b[300];
    swprintf(b, 300, L"{\"type\":\"keyDown\",\"key\":\"%s\",\"code\":\"%s\",\"windowsVirtualKeyCode\":%d%s}",
             name, name, vk, enter_text ? L",\"text\":\"\\r\"" : L"");
    cdp(v, L"Input.dispatchKeyEvent", b);
    swprintf(b, 300, L"{\"type\":\"keyUp\",\"key\":\"%s\",\"code\":\"%s\",\"windowsVirtualKeyCode\":%d}", name, name, vk);
    cdp(v, L"Input.dispatchKeyEvent", b);
}

static void insert_text(ICoreWebView2* v, const std::wstring& s) {
    if (!s.empty()) cdp(v, L"Input.insertText", L"{\"text\":" + json_q(s) + L"}");
    if (v == g_bar) bar_changed();
}

// Runs yes() if a text field has focus in v, else no().
static void if_editing(ICoreWebView2* v, std::function<void()> yes, std::function<void()> no) {
    if (!v) return;
    v->ExecuteScript(L"window.__vb?__vb.ed():false", new Cb<ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR>(
        [yes, no](HRESULT hr, LPCWSTR r) -> HRESULT { if (SUCCEEDED(hr) && r && !wcscmp(r, L"true")) yes(); else no(); return S_OK; }));
}

//////////////////////////////////////////////////////////// commands from Luau

static void zoom_by(int d) {
    Tab* t = active_tab();
    if (!t || g_menu_open) return;
    t->zoom = max(1.0, min(3.5, t->zoom + d * 0.25));
    t->c->put_ZoomFactor(t->zoom);
}

// Phone pixel -> view + CSS coordinates.
static ICoreWebView2* target(double x, double& y_css, double& x_css) {
    if (y_css < BAR) { x_css = x / ZOOM; y_css /= ZOOM; return g_bar; }
    Tab* t = active_tab();
    double z = g_menu_open || !t ? ZOOM : t->zoom;
    x_css = x / z; y_css = (y_css - BAR) / z;
    return shown();
}

static bool is_shorts(Tab* t) { return source(t->v).find(L"/shorts") != std::wstring::npos; }

static void reel(Tab* t, int d, std::function<void(int)> done) {  // see __vb.reel
    t->v->ExecuteScript((L"window.__vb?__vb.reel(" + std::to_wstring(d) + L"):0").c_str(),
        new Cb<ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR>([done](HRESULT, LPCWSTR j) -> HRESULT { done(j ? _wtoi(j) : 0); return S_OK; }));
}

// YouTube Shorts (phone site) ignores the wheel and needs a finger.
static void finger_swipe(Tab* t, int d) {
    cdp(t->v, L"Emulation.setTouchEmulationEnabled", L"{\"enabled\":true,\"maxTouchPoints\":1}");
    FILETIME ft; GetSystemTimePreciseAsFileTime(&ft);
    double now = (((ULONGLONG)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 1e7) - 11644473600.0;
    double sx = W / 2 / t->zoom, y0 = PH * (d > 0 ? 0.72 : 0.28) / t->zoom, y1 = PH * (d > 0 ? 0.28 : 0.72) / t->zoom;
    wchar_t j[200];
    for (int i = 0; i <= 8; i++) {  // press, 7 moves over ~130 ms, release
        double y = y0 + (y1 - y0) * min(i, 7) / 7.0;
        if (i == 8) swprintf(j, 200, L"{\"type\":\"touchEnd\",\"touchPoints\":[],\"timestamp\":%.3f}", now + i * 0.018);
        else swprintf(j, 200, L"{\"type\":\"%s\",\"touchPoints\":[{\"x\":%.1f,\"y\":%.1f}],\"timestamp\":%.3f}", i ? L"touchMove" : L"touchStart", sx, y, now + i * 0.018);
        cdp(t->v, L"Input.dispatchTouchEvent", j);
    }
}

static void run(const std::string& cmd) {  // "<seq> <name> [a] [b]"
    char name[16] = {}; double a = 0, b = 0; long long seq = 0;
    if (sscanf_s(cmd.c_str(), "%lld %15s %lf %lf", &seq, name, (unsigned)sizeof name, &a, &b) < 2 || seq <= g_last_seq) return;
    g_last_seq = seq;
    std::string c = name;
    Tab* t = active_tab();
    if (c == "click" || c == "enter" || c == "down" || c == "drag" || c == "up") {
        double x, y = b;
        ICoreWebView2* v = target(a, y, x);
        auto click = [v, x, y] {
            mouse(v, L"mouseMoved", x, y, false);
            mouse(v, L"mousePressed", x, y, true);
            mouse(v, L"mouseReleased", x, y, false);
            if (v == g_bar) bar_changed();
        };
        if (c != "drag" && c != "up") { set_focus(v); g_arrows_check = GetTickCount64() + 150; }
        use_pad(c != "enter");  // Enter is the keyboard, all others are A on the controller
        if (c == "click") click();
        else if (c == "enter") if_editing(v, [v] { key(v, L"Enter", 13, true); if (v == g_bar) bar_changed(); }, click);
        else if (c == "down") { mouse(v, L"mouseMoved", x, y, false); mouse(v, L"mousePressed", x, y, true); }
        else if (c == "drag") mouse(v, L"mouseMoved", x, y, true);
        else mouse(v, L"mouseReleased", x, y, false);
    }
    else if (c == "scroll") {  // "scroll dy x y": real mouse wheel under the cursor
        double z = g_menu_open || !t ? ZOOM : t->zoom, x = 0, y = 0;
        if (sscanf_s(cmd.c_str(), "%*lld %*s %*f %lf %lf", &x, &y) != 2 || y < BAR) { x = W / 2; y = BAR + PH / 2; }
        auto wheel = [v = shown(), x = x / z, y = (y - BAR) / z, d = a / z] { mouse(v, L"mouseWheel", x, y, false, d); };
        if (g_menu_open || !t) wheel();
        else if (!is_shorts(t)) reel(t, 0, [wheel, v = shown()](int r) { if (!r && v == shown()) wheel(); });  // reels and Shorts move by "swipe"
    }
    else if (c == "swipe") {  // "swipe 1|-1": the stick was pushed; only means something in a list of short videos
        if (g_menu_open || !t) return;
        int d = a > 0 ? 1 : -1;
        if (is_shorts(t)) finger_swipe(t, d);
        else reel(t, d, [t, d](int r) { if (r == 2 && active_tab() == t) finger_swipe(t, d); });
    }
    else if (c == "back") on_ui_msg(L"back");
    else if (c == "reload") { if (t && !g_menu_open) t->v->Reload(); }
    else if (c == "home") set_menu(!g_menu_open);
    else if (c == "untype") { if (ICoreWebView2* v = g_focus) if_editing(v, [v] { key(v, L"Backspace", VK_BACK, false); }, [] {}); }  // the y of "hold Y"
    else if (c == "zoom") zoom_by((int)a);
}

static void read_ipc(const std::wstring& path, bool first) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    std::string t(GetFileSize(f, nullptr), '\0'); DWORD got = 0;
    ReadFile(f, t.data(), (DWORD)t.size(), &got, nullptr); CloseHandle(f); t.resize(got);
    std::smatch m;
    bool was_on = g_on;
    g_on = std::regex_search(t, std::regex(R"("active"\s*:\s*true)"));
    if (g_on && !was_on) { g_last_hash = 0; g_bar_done = 0; set_arrows(0, true); }  // reopened: Luau dropped its pictures, send fresh ones
    bool cam = !first && std::regex_search(t, std::regex(R"("cam"\s*:\s*true)"));  // first: left over from last time
    if (cam != g_cellcam) { g_cellcam = cam; sources(); }
    if (std::regex_search(t, m, std::regex(R"("want"\s*:\s*(\d+))"))) g_want = std::stoll(m[1]);
    if (std::regex_search(t, m, std::regex(R"("bwant"\s*:\s*(\d+))"))) g_bwant = std::stoll(m[1]);
    if (std::regex_search(t, m, std::regex(R"("sid"\s*:\s*"([^"]*)\")"))) {
        if (!first && m[1] != g_sid) { g_last_seq = -1; set_arrows(0, true); }  // script reloaded: its seq restarts at 1
        g_sid = m[1];
    }
    static const std::regex cmd(R"("(\d+ [a-z]+[^"]*)\")");
    long long newest = -1;
    for (auto it = std::sregex_iterator(t.begin(), t.end(), cmd); it != std::sregex_iterator(); ++it) {
        std::string s = (*it)[1];
        if (first) newest = max(newest, std::stoll(s)); else run(s);
    }
    if (first) g_last_seq = newest;  // commands already in the file at startup are stale
}

//////////////////////////////////////////////////////////// keyboard

static std::wstring clip_get() {
    std::wstring r;
    if (!OpenClipboard(g_win)) return r;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) { if (auto p = (const wchar_t*)GlobalLock(h)) { r = p; GlobalUnlock(h); } }
    CloseClipboard();
    return r;
}

static void clip_set(const std::wstring& s) {
    if (s.empty() || !OpenClipboard(g_win)) return;
    EmptyClipboard();
    size_t bytes = (s.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(h), s.c_str(), bytes); GlobalUnlock(h);
        if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
    }
    CloseClipboard();
}

// Ctrl+C / Ctrl+X: selection (or the page URL if nothing is selected) -> Windows clipboard.
static void copy_out(bool cut) {
    if (!g_focus) return;
    g_focus->ExecuteScript(cut ? L"__vb.copy(true)" : L"__vb.copy(false)",
        new Cb<ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR>([](HRESULT hr, LPCWSTR res) -> HRESULT {
            if (SUCCEEDED(hr)) clip_set(json_str(res));
            return S_OK;
        }));
}

static void to_focus(const std::wstring& code) {
    js(g_focus, code);
    if (g_focus == g_bar) bar_changed();
}

static const wchar_t* key_name(int vk) {
    switch (vk) {
    case VK_BACK: return L"Backspace"; case VK_DELETE: return L"Delete";
    case VK_LEFT: return L"ArrowLeft"; case VK_RIGHT: return L"ArrowRight"; case VK_UP: return L"ArrowUp"; case VK_DOWN: return L"ArrowDown";
    }
    return nullptr;
}

// One press or repeat of a typing key: `text`, or an editing key if that is empty.
static void type_key(int vk, const std::wstring& text, bool repeat) {
    ICoreWebView2* v = g_focus;
    auto press = [v, vk] { key(v, key_name(vk), vk, false); if (v == g_bar) bar_changed(); };
    if (!text.empty()) insert_text(v, text);
    else if (vk == VK_BACK && !repeat) if_editing(v, press, [] { on_ui_msg(L"back"); });  // outside text fields: go back, once
    else if_editing(v, press, [] {});
    g_arrows_check = GetTickCount64() + 50;
}

static bool g_keys_known;  // false: keys that are down now were pressed for something else (game, other window)
static void poll_typing() {
    static bool down[256];
    static std::wstring rep_text;
    const ULONGLONG t = GetTickCount64();
    BYTE ks[256] = {};
    for (int vk : {VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_CONTROL, VK_LCONTROL, VK_RCONTROL, VK_MENU, VK_LMENU, VK_RMENU})
        if (GetAsyncKeyState(vk) & 0x8000) ks[vk] = 0x80;
    if (GetKeyState(VK_CAPITAL) & 1) ks[VK_CAPITAL] = 1;
    bool altgr = ks[VK_RMENU] != 0, ctrl = ks[VK_CONTROL] && !altgr;
    if (ctrl) g_rep.stop();
    HKL hkl = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
    for (int vk = 8; vk < 256; vk++) {
        bool arrow = vk >= VK_LEFT && vk <= VK_DOWN;
        bool text = vk == VK_SPACE || (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') ||
                    (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) || (vk >= VK_OEM_1 && vk <= VK_OEM_102);
        bool d = (GetAsyncKeyState(vk) & 0x8000) != 0, pressed = d && !down[vk] && g_keys_known;
        down[vk] = d;
        if (!pressed) continue;
        if (vk <= VK_F12) use_pad(false);  // higher codes include VK_GAMEPAD_*
        if (!text && !key_name(vk)) continue;
        if (ctrl) {
            if (vk == 'C' || vk == 'X') copy_out(vk == 'X');
            else if (vk == 'V') insert_text(g_focus, clip_get());
            else if (vk == 'A') to_focus(L"__vb.all()");
            else if (vk == 'T') create_tab(L"");
            else if (vk == 'W') on_ui_msg(L"close\t" + std::to_wstring(g_active));
            else if (vk == 'L') { set_focus(g_bar); to_focus(L"u.focus()"); g_arrows_check = t + 150; }
            else if (vk == VK_OEM_PLUS || vk == VK_ADD) zoom_by(1);
            else if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) zoom_by(-1);
            continue;
        }
        if (arrow && !(g_arrows & (vk == VK_UP ? 2 : vk == VK_DOWN ? 4 : 1))) {  // Luau moves the phone cursor
            if (vk == VK_UP || vk == VK_DOWN) end_typing();  // leaving the field: from now on all arrows do
            continue;
        }
        std::wstring s;
        if (text) {
            wchar_t ch[8] = {};
            int n = ToUnicodeEx(vk, MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, hkl), ks, ch, 8, 4, hkl);  // 4 = keep dead-key state
            if (n <= 0) continue;
            s.assign(ch, n);
        }
        type_key(vk, s, false);
        rep_text = s;  // repeats the same character even if Shift or AltGr is let go first
        g_rep.press(vk, t);
    }
    g_keys_known = true;
    if (g_menu_open && pad_moved()) use_pad(true);
    if (g_rep.due(down[g_rep.vk], t) && g_rep.vk != 'Y') type_key(g_rep.vk, rep_text, true);
    if (g_arrows_check && t >= g_arrows_check && g_focus) {
        g_arrows_check = 0;
        ICoreWebView2* v = g_focus;
        v->ExecuteScript(L"window.__vb?__vb.ca():0", new Cb<ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR>(
            [v](HRESULT hr, LPCWSTR r) -> HRESULT { if (v == g_focus) set_arrows(SUCCEEDED(hr) && r ? _wtoi(r) : 0); return S_OK; }));
    }
}

// Like a real phone: only the open tab is heard, and only while the browser is open. Calls go on.
static void tab_sound() {
    for (int i = 0; i < (int)g_tabs.size(); i++) {
        Tab* t = g_tabs[i];
        bool mute = !in_call(t) && !(g_on && i == g_active);
        winrt::com_ptr<ICoreWebView2_8> v;
        if (mute != t->muted && SUCCEEDED(t->v->QueryInterface(IID_PPV_ARGS(v.put()))) && SUCCEEDED(v->put_IsMuted(mute))) t->muted = mute;
    }
}

//////////////////////////////////////////////////////////// thread

static FILETIME stamp(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d);
    return d.ftLastWriteTime;
}

static void release(ICoreWebView2Controller*& c, ICoreWebView2*& v) {
    if (c) { c->Close(); c->Release(); c = nullptr; }
    if (v) { v->Release(); v = nullptr; }
}

static DWORD WINAPI ui_thread(void*) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = inst; wc.lpszClassName = L"vise_browser";
    RegisterClassW(&wc);
    // Off-screen but "visible" so Chromium keeps rendering; never activated, not in the taskbar.
    g_win = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"browser", WS_POPUP, -8000, -8000, W, H, nullptr, nullptr, inst, nullptr);
    ShowWindow(g_win, SW_SHOWNOACTIVATE);

    std::wstring dir = g_root + L"scripts\\browser\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    for (const wchar_t* pat : {L"frame_*", L"bar_*"}) {
        WIN32_FIND_DATAW fd; HANDLE fh = FindFirstFileW((dir + pat).c_str(), &fd);
        if (fh != INVALID_HANDLE_VALUE) { do DeleteFileW((dir + fd.cFileName).c_str()); while (FindNextFileW(fh, &fd)); FindClose(fh); }
    }
    CreateDirectoryW(g_data.c_str(), nullptr);
    load_list(L"bookmarks.tsv", g_bm);
    load_list(L"history.tsv", g_hist);
    load_list(L"media.tsv", g_media);
    if (find_entry(g_media, L"bookmarks") < 0) {  // first start: the default bookmarks become normal ones, so they can be removed
        for (const Entry& d : std::vector<Entry>{{L"https://www.google.com/", L"Google"}, {L"https://m.youtube.com/", L"YouTube"}, {L"https://en.wikipedia.org/", L"Wikipedia"}, {L"https://www.reddit.com/", L"Reddit"}, {L"https://github.com/", L"GitHub"}})
            if (find_entry(g_bm, d.u) < 0) g_bm.push_back(d);
        g_media.push_back({L"bookmarks", L"added"});
        save_list(L"bookmarks.tsv", g_bm); save_list(L"media.tsv", g_media);
    }
    load_list(L"permissions.tsv", g_perm);

    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, g_data.c_str(), nullptr,
        new Cb<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment*>(
            [](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
                if (FAILED(hr) || !env) { logs("browser: WebView2 runtime missing or failed"); return S_OK; }
                g_env = env; env->AddRef();
                create_ui(BAR_HTML, RECT{0, 0, W, BAR}, &g_barc, &g_bar, [] {
                    g_barc->put_IsVisible(TRUE);
                    for (auto& e : g_perm) if (e.t == L"allow" && e.u.rfind(L"microphone ", 0) == 0) mic_state(e.u.substr(11), true, [] {});
                    create_ui(nullptr, RECT{0, BAR, W, H}, &g_menuc, &g_menu, [] {
                        create_tab(L"");
                        logs("browser: webview ready");
                    });
                });
                return S_OK;
            }));
    if (FAILED(hr)) logs("browser: CreateCoreWebView2Environment failed");

    std::wstring ipc = g_root + L"scripts\\.data\\browser.json";
    FILETIME last = stamp(ipc);
    read_ipc(ipc, true);
    SetTimer(g_win, 1, 10, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!msg.hwnd && msg.message == WM_CAM_FRAME) { send_picture(); continue; }
        if (!msg.hwnd && msg.message == WM_CAM_SOUND) { send_sound(); continue; }
        if (msg.message == WM_TIMER && msg.hwnd == g_win) {
            FILETIME now = stamp(ipc);
            if (CompareFileTime(&now, &last) != 0) { last = now; read_ipc(ipc, false); }
            media_tick();
            tab_sound();
            DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            if (g_on && pid == GetCurrentProcessId()) poll_typing();
            else { g_rep.stop(); g_keys_known = false; }  // phone closed or another window in front
            if (g_on) {
                capture_bar();
                capture_page();  // ponytail: JPEG files at up to ~24 fps; a shared GPU texture if it must be video-smooth
            }
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_camera.stop(); g_sound.stop();
    for (Tab* t : g_tabs) { page_gone(t, nullptr, false); release(t->c, t->v); delete t; }
    g_tabs.clear();
    release(g_menuc, g_menu);
    release(g_barc, g_bar);
    if (g_env) { g_env->Release(); g_env = nullptr; }
    DestroyWindow(g_win); g_win = nullptr;
    UnregisterClassW(L"vise_browser", inst);
    CoUninitialize();
    return 0;
}

extern "C" __declspec(dllexport) vise_status vise_plugin_init(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    if (!host || !info) return 1;
    if (host->abi_major != 1) return 2;
    if (g_host) return 4;
    info->size = sizeof *info; info->abi_major = 1; info->abi_minor = 1;
    info->name = {"browser", 7}; info->version = {"0.9.6", 5}; info->author = {"claude", 6};
    g_host = host;
    wchar_t p[MAX_PATH];
    HMODULE core = GetModuleHandleW(L"vise_core.dll");
    GetModuleFileNameW(core ? core : nullptr, p, MAX_PATH);
    g_root = p; g_root.resize(g_root.find_last_of(L'\\') + 1);
    g_data = g_root + L"browser_data\\";
    g_thread = CreateThread(nullptr, 0, ui_thread, nullptr, 0, &g_tid);
    logs(g_thread ? "browser: starting" : "browser: thread failed");
    return g_thread ? 0 : 8;
}

extern "C" __declspec(dllexport) void vise_plugin_shutdown(const vise_host_api_v1*) {
    if (g_thread) {
        PostThreadMessageW(g_tid, WM_QUIT, 0, 0);
        WaitForSingleObject(g_thread, 5000);
        CloseHandle(g_thread); g_thread = nullptr;
    }
    g_host = nullptr;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID) { if (r == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(h); return TRUE; }
