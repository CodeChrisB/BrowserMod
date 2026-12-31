#define UNICODE
#define _UNICODE
// browser.asi: real Edge (WebView2) browser for the in-game phone.
// Hidden WebViews (never on screen): a 690x120 address bar, the tabs and a menu page (tabs, bookmarks,
// history), each 690x1086 below the bar. browser.luau shows them on the handset.
// Held sideways (button in the bar, event "browser_turn" {on}): everything is 1206 wide, pictures are called <kind>_w<n>.jpg
// (f<n> / wf<n> without the address bar: fullscreen, "full" in the same event),
// Luau turns the phone and the pictures. Clicks come in the coordinates of the turned picture.
// Luau -> plugin: scripts\.data\browser.json (vise.storage key "ipc"):
//   active, want (page frame wanted), bwant (bar frame wanted), sid (script session), q ("<seq> <cmd> [args]")
// Plugin -> Luau: scripts\browser\frame_<n>.jpg and bar_<n>.jpg. Luau polls picture_load for the number it wants.
// Page frames are written ahead (up to want+2) and only when the picture changed.
// While active the plugin types (GetAsyncKeyState + ToUnicodeEx, real layout) into the view that was clicked last.
// Bookmarks and history: browser_data\bookmarks.tsv / history.tsv ("url<TAB>title" per line, UTF-8).
// Virtual webcam: camera.h (sources) + CAM_JS (page side) + the "camera and microphone" section below.
//   browser_data\media.tsv = menu choices, permissions.tsv = "<kind> <origin>" -> allow / block.
//   Luau -> plugin: ipc "cam" (phone's Camera app is open). Plugin -> Luau: event "browser_live" {cam, mic}.
// Arrow keys move the text cursor while typing and the phone cursor otherwise: event "browser_keys" {arrows} (+8 while a text field has the focus).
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
#include <memory>
#include <tuple>
#include <wrl.h>
#include "WebView2.h"
#include "WebView2EnvironmentOptions.h"
#include "camera.h"
#include "record.h"
#include <wincrypt.h>
#include "key_repeat.h"
#include "mouse.h"
#include "phone_tile.h"
#include "roll_dir.h"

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

static const int BAR_H = 120;
static int W = 690, H = 1206, BAR = BAR_H, PH = H - BAR, KB = 420;  // as the player sees it: 1206x690 while the phone is held sideways (see turn)
static bool g_wide, g_full;  // g_full: a website shows something fullscreen, or a photo / video was just taken, so no address bar (BAR = 0)
static const double ZOOM = 1.75;  // 690 px / 1.75 = ~394 CSS px wide: sites serve their phone layout
static const int MAX_TABS = 8;
static const wchar_t* UA = L"Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36";

struct Tab { ICoreWebView2Controller* c = nullptr; ICoreWebView2* v = nullptr; double zoom = ZOOM; bool loading = false;
             bool mic = false, webcam = false, desktop = false, want_desktop = false, muted = false;  // real devices allowed since this page loaded; desktop user agent
             std::wstring later, later_title;       // a tab from last time that was not opened yet: its address (see wake)
             int dialogs = 0; bool quiet = false;   // alert() and the like since this page loaded; quiet = the user wants no more
             bool full = false;                     // the page has something fullscreen
             ULONGLONG crashed = 0;
             ICoreWebView2* opener = nullptr; bool bye = false;  // only to compare: the tab that opened this one; the page called close()
             ICoreWebView2Frame2* field = nullptr; int field_end = 0; };  // the frame whose text field has the focus, and where that ends in it
struct Entry { std::wstring u, t; };

static const vise_host_api_v1* g_host;
static HANDLE g_thread; static DWORD g_tid;
static HWND g_win;
static ICoreWebView2Environment* g_env;
static ICoreWebView2Controller *g_barc, *g_menuc, *g_kbc;
static ICoreWebView2 *g_bar, *g_menu, *g_kb;
static std::vector<Tab*> g_tabs;
static int g_active = 0;
static bool g_pad = true;  // controller used last, not the keyboard (see use_pad)
static std::wstring g_sub_name;
static bool g_menu_open, g_sub;  // g_sub: a sub page of the menu (history, controls...) is open
static ICoreWebView2* g_focus;  // where typing goes (change it with set_focus)
static KeyRepeat g_rep;  // not for Y: holding it leaves the phone
static std::vector<Entry> g_bm, g_hist;
static std::wstring g_root, g_data;  // runner dir / browser_data dir, both end with '\'
static Mouse g_mouse;
#define VERSION "0.9.9"
// version.txt in the repository holds the newest version without dots (0.9.7 = 97); the bar asks for it at every start.
static constexpr int version_number() { int n = 0; for (char c : VERSION) if (c >= '0' && c <= '9') n = n * 10 + c - '0'; return n; }
static bool g_news;  // there is a newer one: the hub says so
static bool g_on;  // phone app open
static long long g_want = -1, g_last_seq = -1;
static std::string g_sid;
static std::vector<Entry> g_closed;         // for "Reopen closed tab", newest last
static bool g_restored;                    // the tabs from last time are back: from now on tabs.tsv follows the open ones
static bool g_again; static DWORD g_rest; static ULONGLONG g_died;  // the whole WebView2 engine crashed: start it again (see ui_thread)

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
/* A page of the menu (history, controls...): only Back and its name. The address field stays reachable for Ctrl+L */
#g{display:none;flex:1;min-width:0;padding-left:8px;font-size:18px}.sub #g{display:block}.sub #s,.sub #w,.sub #t{display:none}.sub #u:not(:focus){position:absolute;opacity:0;pointer-events:none}.sub:has(#u:focus) #g{display:none}
#p{position:fixed;inset:0;background:#2b3a55;display:none;align-items:center;gap:6px;padding:0 8px}
#p div{flex:1;min-width:0;line-height:1.25;font-size:13px}#h{word-break:break-all}#p button{font-size:14px;padding:0 11px}#ok{background:#4c8dff}</style>
<form id=f><button type=button id=b><svg viewBox="0 0 24 24"><path d="M15 5l-7 7 7 7"/></svg></button><span id=r></span><b id=g></b><input id=u autocomplete=off spellcheck=false placeholder="Search Google or type a URL"><button type=button id=s><svg viewBox="0 0 24 24"><path d="M12 3l2.8 5.8 6.2.9-4.5 4.4 1.1 6.3L12 17.4l-5.6 3 1.1-6.3L3 9.7l6.2-.9z"/></svg></button><button type=button id=w aria-label="Turn the phone"><svg viewBox="0 0 24 24"><rect x="3" y="9" width="11" height="12" rx="2"/><path d="M10 4h6a4 4 0 0 1 4 4v5M17 10l3 3 3-3"/></svg></button><button type=button id=t><b id=n>1</b></button></form><div id=l></div>
<div id=p><div><b id=h></b> wants to <span id=k></span></div><button id=no>Block</button><button id=ok>Allow</button></div>
<script>%GO%
let last={url:'',host:'',star:0,tabs:1,load:0};
b.onclick=()=>P('back');s.onclick=()=>P('star');w.onclick=()=>P('turn');t.onclick=()=>P('menu');
u.onfocus=()=>{u.value=last.menu?'':last.url;u.select()};u.onblur=()=>upd(last);
f.onsubmit=e=>{e.preventDefault();const v=u.value.trim();u.blur();P('go\t'+toUrl(v))};
function upd(d){last=d;if(document.activeElement!==u)u.value=d.host;s.disabled=d.menu||!d.url;s.className=d.star&&!s.disabled?'on':'';n.textContent=d.tabs;f.className=d.sub?'sub':'';g.textContent=d.sub||'';l.style.width=d.load?'65%':'0';r.textContent=d.live;r.style.display=d.live?'block':'none'}
// The newest version (see VERSION). No internet or no such file: nothing happens.
const news=u=>fetch(u,{cache:'no-store'}).then(r=>r.ok?r.text():'').then(x=>{if(/^\s*\d{1,6}\s*$/.test(x))P('ver\t'+x.trim())}).catch(()=>{});
news('https://raw.githubusercontent.com/CodeChrisB/BrowserMod/main/version.txt');
// Permission question; answers in the first 0.7 s are ignored (a click meant for something else).
let pid=0,since=0;
function ask(id,host,what){if(id!==pid)since=Date.now();pid=id;p.style.display=id?'flex':'none';h.textContent=host.length>48?String.fromCharCode(8230)+host.slice(-47):host;k.textContent=what}
const ans=y=>{if(pid&&Date.now()-since>700)P('perm\t'+pid+' '+y)};ok.onclick=()=>ans(1);no.onclick=()=>ans(0);
</script>)HTML";

// Camera roll: opens instead of the Windows file dialog when a website asks for a file.
static const wchar_t* ROLL_HTML = LR"HTML(<!doctype html><meta name=viewport content="width=device-width"><body>
<style>body{margin:0;font:16px system-ui;background:#101317;color:#eee;padding:0 0 80px}h2{font-size:18px;margin:16px}p{color:#a3abb5;margin:16px;line-height:1.4}
#g{display:grid;grid-template-columns:1fr 1fr 1fr;gap:3px}#g img,#g video{filter:url(#lift);width:100%;aspect-ratio:1;object-fit:cover;display:block;background:#22262d;box-sizing:border-box}#g .on{border:5px solid #4c8dff}#g div{position:relative;box-sizing:border-box}#g video{pointer-events:none}#g div:after{content:"\25B6";position:absolute;left:8px;bottom:6px;font-size:20px;text-shadow:0 0 4px #000}
#b{position:fixed;left:0;right:0;bottom:0;display:flex;gap:8px;padding:12px 16px;background:#1b1e23}button{flex:1;height:46px;border:0;border-radius:10px;background:#2a2e35;color:#fff;font:16px system-ui}#ok{background:#4c8dff}#ok:disabled{background:#22262d;color:#a3abb5}</style>
<h2 style="position:sticky;top:0;z-index:1;display:flex;align-items:center;justify-content:space-between;margin:0;padding:8px 16px;background:#101317">Camera roll<button id=cm style="flex:none;padding:0 18px;background:#4c8dff">Take photo</button></h2><svg width=0 height=0 style="display:block;position:absolute"><filter id=lift color-interpolation-filters=sRGB><feComponentTransfer><feFuncR type=gamma exponent=2 /><feFuncG type=gamma exponent=2 /><feFuncB type=gamma exponent=2 /></feComponentTransfer><feColorMatrix type=saturate values=1.2 /></filter></svg><div id=g></div><div id=b><button id=no>Cancel</button><button id=ok disabled>Add</button></div>
<script>%GO%
const D=%DATA%,on=new Set(),t0=Date.now();  // taps in the first 0.7 s were meant for the website
if(!D.n.length)g.outerHTML='<p>No photos yet. Take one here, or with the Camera app on the phone.</p>';
if(!D.multi)ok.style.display='none';
D.n.forEach((n,i)=>{const u='https://camera-roll.invalid/'+n;let e;if(/mp4$/.test(n)){e=document.createElement('div');const v=document.createElement('video');v.muted=true;v.preload='metadata';v.src=u+'#t=0.1';e.append(v)}else{e=new Image;e.loading='lazy';e.src=u}e.onclick=()=>{if(Date.now()-t0<700)return;if(!D.multi)return P('roll\t'+i);
 on.has(i)?on.delete(i):on.add(i);e.className=on.has(i)?'on':'';ok.disabled=!on.size;ok.textContent=on.size?'Add '+on.size:'Add'};g.append(e)});
cm.onclick=()=>{if(Date.now()-t0>700)P('eye\topen')};no.onclick=()=>P('menu');ok.onclick=()=>P('roll\t'+[...on].join(' '));
</script>)HTML";

// Camera: the script shows the viewfinder on the whole screen (event "browser_eye"); this page has the photo afterwards.
static const wchar_t* EYE_HTML = LR"HTML(<!doctype html><meta name=viewport content="width=device-width"><body>
<style>body{margin:0;font:16px system-ui;background:#000;color:#eee;height:100vh;display:flex;flex-direction:column;overflow:hidden}
#v{flex:1;min-height:0;display:flex;align-items:center;justify-content:center}canvas,video{max-width:100%;max-height:100%;display:block;filter:url(#lift)}#f{position:fixed;inset:0;background:#fff;opacity:0;pointer-events:none;transition:opacity .25s}p{color:#a3abb5}
/* like the top bar, which is hidden here: colour, 120 px high, its buttons */
#b{box-sizing:border-box;height:68.57px;display:flex;align-items:center;gap:8px;padding:0 12px;background:#1b1e23}button{border:0;border-radius:10px;background:#2a2e35;color:#fff;font:16px system-ui;height:42px;flex:1}#use{background:#4c8dff}
.still p,body:not(.still) canvas,body:not(.still) #b,.clip canvas,body:not(.clip) video{display:none}
svg{display:none;width:30px;fill:none;stroke:currentColor;stroke-width:2.6;stroke-linecap:round;stroke-linejoin:round}
/* sideways: a strip on the right, tick on top, cross below */
@media (orientation:landscape){body{flex-direction:row}#b{flex-direction:column-reverse;align-items:stretch;width:68.57px;height:auto;padding:8px}button{padding:0}button span{display:none}svg{display:inline-block;vertical-align:middle}}</style>
<!-- The phone's screen in the game lifts dark tones (sent 0 / 28 / 76 / 255, seen about 50 / 102 / 138 / 162): colours look washed out. Only shown so, never saved. -->
<svg width=0 height=0 style="display:block;position:absolute"><filter id=lift color-interpolation-filters=sRGB><feComponentTransfer><feFuncR type=gamma exponent=2 /><feFuncG type=gamma exponent=2 /><feFuncB type=gamma exponent=2 /></feComponentTransfer><feColorMatrix type=saturate values=1.2 /></filter></svg>
<div id=v><canvas id=c></canvas><video id=m></video><p>Camera</p></div><div id=b><button id=re title=Retake><svg viewBox="0 0 24 24"><path d="M6 6l12 12M18 6L6 18"/></svg><span>Retake</span></button><button id=use title=Use><svg viewBox="0 0 24 24"><path d="M4 12.5l5.5 5.5L20 7"/></svg><span id=ut>Use photo</span></button></div><div id=f></div>
<script>%GO%
const W=chrome.webview,L=document.body.classList;let buf;
W.addEventListener('sharedbufferreceived',e=>{buf=e.getBuffer()});
const play=()=>{m.muted=false;m.play().catch(()=>{m.muted=true;m.play().catch(()=>{})})};m.onclick=()=>m.paused?play():m.pause();
function clip(n){ut.textContent='Use video';L.add('still','clip');m.src='https://camera-roll.invalid/'+n;play()}
W.addEventListener('message',e=>{const s=e.data&&e.data.eye;if(!s||!buf)return;ut.textContent='Use photo';[c.width,c.height]=s;c.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(new Uint8Array(buf)),...s),0,0);L.add('still');
f.style.transition='none';f.style.opacity=.8;setTimeout(()=>{f.style.transition='';f.style.opacity=0},60)});
re.onclick=()=>{m.removeAttribute('src');m.load();L.remove('still','clip');P('eye\tagain')};
use.onclick=()=>{use.disabled=true;if(L.contains('clip')){m.pause();P('eye\tclip')}else P('eye\tuse'+c.toDataURL('image/jpeg',.92).split(',')[1])};
P('eye\tready');
</script>)HTML";
// On-screen keyboard for the controller, 690x420, over the lower end of the page. The letters are those of the player's
// Windows keyboard (kb_show), so QWERTZ, AZERTY and Cyrillic players get their own. hit() = a press at x, y in CSS px.
static const wchar_t* KB_HTML = LR"HTML(<!doctype html><meta name=viewport content="width=device-width"><body>
<style>html,body{margin:0;height:100%;overflow:hidden;background:#15181c;color:#eee;font:20px system-ui}#k{display:flex;flex-direction:column;height:100%}
.r{flex:1;display:flex;justify-content:center;min-height:0}.r b{box-sizing:border-box;flex:none;display:flex;align-items:center;justify-content:center;font-weight:400;border:2px solid #15181c;border-radius:9px;background:#2a2e35;overflow:hidden}
.r b.f{background:#1f2329;font-size:16px;color:#c8ced6}.r b.on{background:#4c8dff;color:#fff}.r b.go{background:#4c8dff;color:#fff}svg{width:22px;height:22px;fill:none;stroke:currentColor;stroke-width:2;stroke-linecap:round;stroke-linejoin:round}</style><div id=k></div>
<script>%GO%
let R=['qwertyuiop','asdfghjkl','zxcvbnm'],C=10,sym=false,up=0;  // up: 1 = next letter, 2 = all
const S=['@#$_&-+()/','*"\':;!?%=~','<>[]\\|^'],I=d=>'<svg viewBox="0 0 24 24"><path d="'+d+'"/></svg>';
function set(r){R=r;C=Math.max(10,r[0].length,r[1].length,r[2].length+3);sym=false;up=0;draw()}
function draw(){k.replaceChildren();const w=100/C,all=[],row=l=>{all.push(l.map(x=>x[2]).join());const e=document.createElement('div');e.className='r';for(const [t,a,n,c,h] of l){const b=document.createElement('b');b.style.width=w*n+'%';b.dataset.a=a;if(c)b.className=c;if(h)b.innerHTML=h;else b.textContent=t;e.append(b)}k.append(e)};
const L=sym?S:up?R.map(x=>[...x].map(q=>q.toLocaleUpperCase().length==1?q.toLocaleUpperCase():q).join('')):R,ch=x=>[...x].map(q=>[q,'='+q,1]);
row(ch('1234567890'));row(ch(L[0]));row(ch(L[1]));
row([sym?['','',1.5,'f']:['','up',1.5,'f'+(up?' on':''),I(up>1?'M12 4l8 8h-5v4H9v-4H4zM9 20h6':'M12 4l8 8h-5v7H9v-7H4z')],...ch(L[2]),['','del',1.5,'f',I('M9 6h12v12H9l-6-6zM12 9.5l5 5M17 9.5l-5 5')]]);
row([[sym?'abc':'#+=','sym',1.5,'f'],[',','=,',1],['space','= ',C-6.5,'f'],['.','=.',1],['','left',1,'f',I('M15 6l-6 6 6 6')],['','right',1,'f',I('M9 6l6 6-6 6')],['','enter',1,'go',I('M20 5v7H5M9 8l-4 4 4 4')]]);P('rows\t'+all.join('|'))}
function hit(x,y,again){const a=document.elementFromPoint(x,y)?.closest('b')?.dataset.a;if(!a||again&&!/^=|^del|^left|^right/.test(a))return;
if(a=='sym'){sym=!sym;draw()}else if(a=='up'){up=(up+1)%3;draw()}else{P('k\t'+a);if(up==1&&a[0]=='='){up=0;draw()}}}
draw();</script>)HTML";

// alert(), confirm() and prompt() of a website: their own windows would be invisible and block the page for ever.
static const wchar_t* DIALOG_HTML = LR"HTML(<!doctype html><meta name=viewport content="width=device-width"><body>
<style>body{margin:0;min-height:100vh;display:flex;align-items:center;font:17px system-ui;background:#101317;color:#eee}form{flex:1;min-width:0;margin:16px;padding:18px;background:#1b1e23;border-radius:14px}
small{color:#a3abb5}#m{margin:10px 0 18px;line-height:1.4;white-space:pre-wrap;overflow-wrap:anywhere;max-height:55vh;overflow:auto}
input{box-sizing:border-box;width:100%;height:46px;margin-bottom:18px;border:0;border-radius:10px;background:#2a2e35;color:#fff;padding:0 14px;font:17px system-ui;outline:none}input:focus{box-shadow:0 0 0 2px #4c8dff}
div.b{display:flex;gap:8px}button{flex:1;height:46px;border:0;border-radius:10px;background:#2a2e35;color:#fff;font:16px system-ui}#ok{background:#4c8dff}#mute{width:100%;margin-top:8px;color:#a3abb5}[hidden]{display:none}</style>
<form id=f><small id=h></small><div id=m></div><input id=i autocomplete=off><div class=b><button type=button id=no>Cancel</button><button id=ok>OK</button></div><button type=button id=mute>No more messages from this page</button></form>
<script>%GO%
const D=%DATA%,t0=Date.now(),say=x=>{if(Date.now()-t0>700)P('dlg\t'+x)};  // taps in the first 0.7 s were meant for the website
h.textContent=D.host+' says';m.textContent=D.text;i.value=D.def;i.hidden=D.kind!='prompt';no.hidden=D.kind=='alert';mute.hidden=!D.again;
f.onsubmit=e=>{e.preventDefault();say('1'+i.value)};no.onclick=()=>say('0');mute.onclick=()=>say('q');
</script>)HTML";

static const wchar_t* MENU_HTML = LR"HTML(<!doctype html><meta name=viewport content="width=device-width"><body>
<style>button{font-family:inherit}body{margin:0;font:16px system-ui;background:#101317;color:#eee;padding:12px 16px}
h2{font-size:14px;text-transform:uppercase;letter-spacing:.08em;color:#a3abb5;margin:16px 0 6px}h2:first-child{margin-top:4px}.hd{display:flex;align-items:center;justify-content:space-between}
.row{display:flex;align-items:center;gap:8px;background:#1b1e23;border-radius:10px;min-height:46px;box-sizing:border-box;padding:0 12px;margin-bottom:6px}
.row.on{box-shadow:inset 0 0 0 2px #4c8dff}.row span{flex:1;min-width:0;display:block;overflow:hidden;white-space:nowrap;text-overflow:ellipsis}
small{color:#a3abb5}.row div{flex:1;min-width:0}.row div small{display:block;margin-top:1px}
.row .x{flex:none;display:flex;align-items:center;justify-content:center;align-self:stretch;width:46px;margin-right:-12px;color:#a3abb5}.x svg{width:16px;height:16px;fill:none;stroke:currentColor;stroke-width:2;stroke-linecap:round}
.new{background:#22262d;color:#fff;border:0;border-radius:10px;height:34px;padding:0 14px;font-size:15px}.new:disabled{color:#a3abb5}
.help{color:#a3abb5;font-size:13px;line-height:1.4;margin:8px 0 0}
/* Key caps like the game's own button hints */
#ct{display:grid;grid-template-columns:auto 1fr;font-size:15px}#ct>*{display:flex;align-items:center;min-height:36px;border-bottom:1px solid #2a2e35}#ct>:nth-last-child(-n+2){border:0}
#ct span{justify-content:flex-end;gap:3px;font:600 12px Bahnschrift,system-ui;font-stretch:75%;text-transform:uppercase}
kbd{box-sizing:border-box;min-width:23px;height:23px;padding:0 6px;border-radius:5px;background:#fff;color:#000;font:700 14px/24px Bahnschrift,system-ui;font-stretch:75%;text-align:center}kbd.o{border-radius:12px;padding:0}
/* Thin scrollbar, only there when the page is too long (body: stronger than the rule in HELPERS that hides it on websites) */
body::-webkit-scrollbar{width:4px}body::-webkit-scrollbar-thumb{background:#5a6472;border-radius:2px}
/* Hub = a phone's home screen: open tab on top, big app icons, switches and tools at the bottom (sideways: at the right) */
#hub:not([hidden]){display:flex;flex-direction:column;height:calc(100vh - 24px);gap:10px}#hub [hidden]{display:none!important}
.ic{flex:none;width:28px;height:28px;border-radius:7px;background:#3b4350;color:#fff;display:flex;align-items:center;justify-content:center;font-weight:700;position:relative;overflow:hidden}.ic:has(img){background:none;color:transparent}.ic img{position:absolute;inset:0;width:100%;height:100%;border-radius:4px}
.nm{min-width:0;overflow:hidden;display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2;line-height:1.3;overflow-wrap:break-word}
.gl{width:24px;height:24px;flex:none;fill:none;stroke:currentColor;stroke-width:2;stroke-linecap:round;stroke-linejoin:round}
.bt{display:flex;align-items:center;justify-content:center;gap:8px;height:44px;box-sizing:border-box;padding:0 12px;border-radius:12px;background:#2a2e35;color:#fff;font:600 15px system-ui;text-transform:none;letter-spacing:0;white-space:nowrap}.bt.off{color:#8b939e}.acts{display:flex;gap:8px}
#nv{font-size:12px;line-height:14px;margin:-8px 0 -6px;text-align:center;color:#8fb8ff}#top1{display:flex;gap:8px}#cur{flex:1;min-width:0;display:flex;align-items:center;gap:12px;min-height:58px;padding:0 12px;border-radius:14px;background:#1f2a3d;font-size:17px}#cur>span:nth-child(2){flex:1;min-width:0}#cur small{display:block;color:#b9cdf0;font-size:14px}#cur .nm{-webkit-line-clamp:1}#top1 .bt{height:58px;width:58px;padding:0;gap:0;border-radius:14px;font-size:0;background:#4c8dff}#top1 .bt.off{background:#2a2e35}
/* only the icons scroll */
#bm{display:grid;grid-template-columns:repeat(3,1fr);gap:12px 6px;align-content:start;flex:1;min-height:0;overflow:hidden auto;margin:0 -16px -10px;padding:8px 16px 0}#bm::-webkit-scrollbar{width:4px}#bm::-webkit-scrollbar-thumb{background:#5a6472;border-radius:2px}#bm>small{grid-column:1/-1;text-align:center;padding:20px}
.app{position:relative;display:flex;flex-direction:column;align-items:center;gap:6px;text-align:center;font-size:16px;color:#fff;min-height:112px}.app .ic{width:66px;height:66px;border-radius:18px;background:#2a2f38!important;font-size:26px}.app .ic img{inset:13px;width:40px;height:40px;border-radius:6px}.app .nm{padding:0 1px;max-width:100%}
#bm.many{grid-template-columns:repeat(4,1fr);gap:0 4px}.many .app{min-height:100px;font-size:14px}.many .ic{width:58px;height:58px}.many .ic img{inset:11px;width:36px;height:36px}
#ed .ic{background:none!important;box-shadow:inset 0 0 0 2px #4a515b;color:#c3cad3}#ed.on .ic{background:#4c8dff!important;color:#fff;box-shadow:none}
.edit .site::after{content:'\00d7';position:absolute;right:4px;top:-6px;width:26px;height:26px;border-radius:13px;background:#e5484d;color:#fff;font:700 20px/24px system-ui;text-align:center}
#dock{flex:none;margin:0 -16px -12px;padding:12px 16px;background:#1b1e23;border-radius:18px 18px 0 0;display:grid;gap:8px}
#qs{display:grid;grid-template-columns:1fr 1fr;gap:8px}#qs div{display:flex;align-items:center;gap:8px;background:#2a2e35;border-radius:12px;min-height:50px;box-sizing:border-box;padding:0 10px;font-size:15px;color:#fff}#qs span{flex:1;min-width:0}#qs .yes{background:#24457c}
#mo{display:grid;grid-template-columns:repeat(4,1fr);gap:8px}#mo div{display:flex;flex-direction:column;align-items:center;justify-content:center;gap:5px;min-height:54px;font-size:14px;color:#fff}#mo .gl{color:#8fb8ff}
#tl{display:grid;gap:8px;margin-top:8px}.tb{display:flex;align-items:center;gap:10px;background:#1f2a3d;border-radius:12px;min-height:50px;padding-left:12px;box-sizing:border-box}.tb.on{box-shadow:inset 0 0 0 2px #4c8dff}.tb .nm{flex:1}.tb .x{flex:none;align-self:stretch;width:46px;display:flex;align-items:center;justify-content:center;color:#d5dbe2}
@media(orientation:landscape){#hub:not([hidden]){display:grid;grid-template-columns:1fr 252px;grid-template-rows:auto 1fr;gap:10px 16px}#nv{position:absolute;left:0;right:0;top:0;margin:0}#top1{grid-column:2;grid-row:1}#hub #bm{grid-column:1;grid-row:1/3;grid-template-columns:repeat(5,1fr);gap:14px 0;margin:-12px 0 -12px -16px;padding-top:16px}#bm .app{font-size:14px;min-height:128px}#bm:not(.many) .ic{width:74px;height:74px}#bm:not(.many) .ic img{inset:15px;width:44px;height:44px}
#dock{grid-column:2;grid-row:2;margin:0;border-radius:14px;padding:10px;align-content:start}#qs{grid-template-columns:1fr}#mo{grid-template-columns:1fr 1fr;gap:4px}#mo div{min-height:46px;gap:2px}#qs div{min-height:42px}#tl{grid-template-columns:1fr 1fr}}
.sw{flex:none;width:44px;height:26px;border-radius:13px;background:#4a515b;position:relative}.sw::after{content:'';position:absolute;left:3px;top:3px;width:20px;height:20px;border-radius:10px;background:#fff}.yes .sw{background:#4c8dff}.yes .sw::after{left:21px}</style>
)HTML" LR"HTML(<section id=hub><div id=nv hidden>There is a new version for the browser mod</div><div id=top1><div id=cur></div></div><div id=bm></div><div id=dock><div id=qs></div><div id=mo></div></div></section>
<section id=tabs hidden><h2 class=hd><span></span><div class=acts id=ta></div></h2><div id=tl></div></section>
<section id=media hidden><h2>Camera for websites</h2><div id=ca></div>
<p class=help>While the phone's Camera app is open, websites get its picture instead.</p>
<h2>Screen sharing</h2><div id=sh></div><h2>Videos you take</h2><div id=vd></div>
<h2>Audio input for websites</h2><div id=au></div>
<p class=help>Used the next time a website turns its camera or microphone on.</p></section>
<section id=perms hidden><div id=pe></div></section>
<section id=past hidden><h2 class=hd><span></span><button class=new id=dh>Delete all</button></h2><div id=hi></div></section>
<section id=keys hidden><div id=st class=row><span>Stand still while browsing</span><b class=sw></b></div><div id=lk class=row><span>Don't look around</span><b class=sw></b></div><div id=gk class=row><span>Keyboard plays the page (browser games)</span><b class=sw></b></div><div id=ct></div></section>
<script>%GO%
const D=%DATA%;
// Sub pages; the plugin has to know when one is open, because Back then returns to the hub.
function page(id){for(const s of document.querySelectorAll('section'))s.hidden=s.id!=id;scrollTo(0,0);P('sub\t'+({tabs:'Tabs',past:'History',media:'Camera, sound',perms:'Site permissions',keys:'Controls'}[id]||''))}
const svg=d=>'<svg class=gl viewBox="0 0 24 24"><path d="'+d+'"/></svg>',glyph=(e,d)=>(e.insertAdjacentHTML('afterbegin',svg(d)),e);
[['past','History','M12 7v5l3 2M21 12a9 9 0 1 1-3-6.7M21 3v5h-5'],['media','Cam, sound','M3 7h12v10H3zM15 11l6-3v8l-6-3'],['perms','Permissions','M6 11h12v9H6zM8 11V8a4 4 0 0 1 8 0v3'],['keys','Controls','M7 7h10a5 5 0 0 1 0 10H7A5 5 0 0 1 7 7zM8 10v4M6 12h4M16 12h.01']].forEach(([id,txt,d])=>mo.append(glyph(el('div','',txt,()=>page(id)),d)));
[['ads','Ad blocker'],['desk','Desktop site']].forEach(([k,txt])=>{const e=el('div',D[k]?'yes':'','',()=>{e.classList.toggle('yes');P(k)});e.append(el('span','',txt),el('b','sw'));qs.append(e)});
const X=fn=>{const e=el('div','x','',fn);e.innerHTML='<svg viewBox="0 0 16 16"><path d="M3 3l10 10M13 3L3 13"/></svg>';return e};
function el(tag,cls,txt,fn){const e=document.createElement(tag);if(cls)e.className=cls;if(txt)e.textContent=txt;if(fn)e.onclick=fn;return e}
const host=u=>{try{const h=new URL(u).hostname;return /^https?:/i.test(u)&&/\.[a-z]{2,}$/i.test(h)?h:''}catch{return ''}};
// Titles made short: no "(3)" counter, no separators, no site name at the end (the icon shows it); the start page of a site is just its name.
function nice(t,u){t=(t||'').replace(/^\(\d+\+?\)\s*/,'');const n=host(u).split('.').slice(0,-1).sort((a,b)=>b.length-a.length)[0]||'',p=t.split(/\s+[|\-\u2013\u2014\u00b7]\s+/),i=n?t.toLowerCase().indexOf(n):-1;
 if(i>=0&&/^https?:\/\/[^\/]+\/?$/i.test(u))return t.substr(i,n.length);if(n&&p.length>1&&p[p.length-1].toLowerCase()==n)p.pop();return p.join(' ').trim()||host(u)||'New tab'}
// Many sites have no usable /favicon.ico (Discord, Instagram), so Google's icon service gets the host name; never localhost or an IP.
function ico(u,t){const e=el('span','ic',t[0].toUpperCase()),h=host(u);if(h){const i=new Image;i.onerror=()=>i.remove();i.src='https://www.google.com/s2/favicons?sz=128&domain='+h;e.append(i)}return e}
const full=D.tabs.length>7,plus=()=>glyph(el('div','bt'+(full?' off':''),full?'Limit: 8 tabs':'New tab',full?null:()=>P('new')),'M12 5v14M5 12h14');
{const [t,u]=D.tabs[D.active]||['',''],n=nice(t,u),s=el('span');s.append(el('span','nm',n),el('small','',D.tabs.length==1?'1 tab open':D.tabs.length+' tabs open'));cur.append(ico(u,n),s);cur.insertAdjacentHTML('beforeend',svg('M9 5l7 7-7 7'));cur.onclick=()=>page('tabs');top1.append(plus())}
if(D.closed)ta.append(glyph(el('div','bt','Reopen',()=>P('reopen')),'M4 12a8 8 0 1 0 3-6M4 4v5h5'));ta.append(plus());
D.tabs.forEach(([t,u],i)=>{const n=nice(t,u),r=el('div','tb'+(i==D.active?' on':''),'',()=>P('tab\t'+i));r.append(ico(u,n),el('span','nm',n),X(e=>{e.stopPropagation();P('close\t'+i)}));tl.append(r)});
function pick(box,list,cur,cmd){list.forEach(([v,txt])=>{const e=el('div','row'+(v==cur?' on':''),'',()=>{for(const x of box.children)x.className='row';e.className='row on';P(cmd+'\t'+v)});e.append(el('span','',txt));box.append(e)})}
pick(ca,[['phone','Gameplay (whole screen)'],['off','Off (real webcams only)']],D.cam,'cam');
pick(sh,[['game','Gameplay with sound'],['phone','Phone screen, no sound']],D.scr,'scr');pick(vd,[['high','Best quality (about 0.4 MB per second)'],['small','Small files (about 0.2 MB per second)']],D.vid,'vid');
pick(au,[['site','Website decides'],...D.mics.map(m=>['mic:'+m[0],m[0]]),['game','Game audio'],['mix','Microphone + game audio']],D.aud,'aud');
if(!D.perms.length)pe.append(el('small','','No website has asked yet'));
D.perms.forEach(x=>{const e=el('div','row');const [k,o]=x[1].split(' '),w=el('div');w.append(el('span','',o.replace('https://','')),el('small','',({phonecam:'Gameplay camera',gameaudio:'Game audio',microphone:'Real microphone',webcam:'Real webcam'})[k]));
 e.append(w,el('small','',x[0]=='allow'?'Allowed':'Blocked'),X(()=>{e.remove();P('forget\t'+x[1])}));pe.append(e)});
const ed=el('div','app','',()=>ed.classList.toggle('on',bm.classList.toggle('edit'))),nobm=()=>{if(!bm.querySelector('.site')){ed.remove();bm.append(el('small','','Nothing yet. The star in the address bar adds a page.'))}};ed.id='ed';{const q=el('span','ic');q.innerHTML=svg('M4 20l1-5L16 4l4 4L9 19zM13 7l4 4');ed.append(q,el('span','nm','Edit'))}
D.bm.forEach(([t,u])=>{const n=nice(t,u),c=el('div','app site','',()=>{if(!bm.classList.contains('edit'))return P('go\t'+u);P('unbm\t'+u);c.remove();nobm()});c.append(ico(u,n),el('span','nm',n));bm.append(c)});if(D.bm.length>8)bm.className='many';bm.append(ed);nobm();
const none=()=>{dh.hidden=true;hi.replaceChildren(el('small','','Nothing yet'))};if(!D.hist.length)none();
let sure=false;dh.onclick=()=>{if(sure){P('clearhist');return none()}sure=true;dh.textContent='Really delete all?'};
// (x) = round button, [x] = key
const KEYS=[['Cursor','Stick(L)','Mouse [&larr;][&uarr;][&darr;][&rarr;]'],['Click','(A)','Left click [Enter]'],['Select text','Hold(A)Stick(L)','Hold left and move'],['Scroll','Stick(R)','Wheel [PgUp][PgDn]'],['Zoom','[LB][RB]','[Ctrl][+][-]'],
['Back','(B)','Right click [Backspace]'],['Menu','(Y)','[Home]'],['Reload','','[F5]'],['Screen keyboard','(X)',''],['New tab','','[Ctrl][T]'],['Reopen tab','','[Ctrl][Shift][T]'],['Close tab','','[Ctrl][W]'],['Address bar','','[Ctrl][L]'],['Leave text field','','[&uarr;][&darr;]'],['Close browser','Hold(B)','[End]'],['Leave, keep running','Hold(Y)','Hold[Y]']]
;
// Only the controls of the device in use (pad = 1 controller, 0 keyboard); the plugin calls this again when it changes.
function scheme(pad){ct.replaceChildren();for(const k of KEYS){const x=k[pad?1:2];if(!x)continue;const e=el('span');e.innerHTML=x.replace(/\[(.+?)\]/g,'<kbd>$1</kbd>').replace(/\((.+?)\)/g,'<kbd class=o>$1</kbd>');ct.append(el('div','',k[0]),e)}}
scheme(D.pad);
st.classList.toggle('yes',!!D.still);st.onclick=()=>{st.classList.toggle('yes');P('still')};
lk.classList.toggle('yes',!!D.look);lk.onclick=()=>{lk.classList.toggle('yes');P('look')};
gk.classList.toggle('yes',!!D.gk);gk.onclick=()=>{gk.classList.toggle('yes');P('gamekeys')};
D.hist.forEach(h=>{const r=el('div','row','',()=>P('go\t'+h[1]));r.append(el('span','',h[0]||h[1]));hi.append(r)});
nv.hidden=!D.news;
if(D.list)page('tabs');
</script>)HTML";

// Injected into every document. Clicks, wheel and typing are real input (DevTools protocol, see below);
// these helpers only answer questions and handle the selection. ca() = arrow keys the text field can use:
// 1 = left and right, 2 = up, 4 = down (not in an empty field, nor up / down where the text ends).
static const wchar_t* HELPERS = LR"JS(addEventListener('DOMContentLoaded',()=>{const s=document.createElement('style');s.textContent='::-webkit-scrollbar{width:0;height:0}input,textarea,[contenteditable]{caret-color:#4c8dff!important}';document.head&&document.head.append(s)});
if(window!==top&&window.chrome&&chrome.webview){const W=chrome.webview,say=W.postMessage.bind(W);addEventListener('focusin',()=>say('gta\tfield\t'+(__vb.kb()+1)),true);addEventListener('focusout',()=>say('gta\tfield\t0'),true)}
window.__vb={
ed(e){e=e||document.activeElement;while(e&&e.shadowRoot&&e.shadowRoot.activeElement)e=e.shadowRoot.activeElement;return !!e&&(e.isContentEditable||/^(INPUT|TEXTAREA|SELECT)$/.test(e.tagName))},
sel(){const a=document.activeElement;if(this.ed(a)&&a.selectionStart!=null)return a.value.substring(a.selectionStart,a.selectionEnd);return String(getSelection())},
ca(){let e=document.activeElement;while(e&&e.shadowRoot&&e.shadowRoot.activeElement)e=e.shadowRoot.activeElement;if(!e)return 0;
if(e.isContentEditable)return e.textContent?1:0;if(!e.value)return 0;if(e.tagName=='TEXTAREA')return 1|(e.selectionStart>0?2:0)|(e.selectionEnd<e.value.length?4:0);
return e.tagName=='INPUT'&&/^(text|search|url|tel|password|email|number)$/.test(e.type)?1:0},
// For the on-screen keyboard: -1 = no text field has the focus, else where it ends (CSS px from the top); 1e5 + its top = a frame,
// which tells the plugin itself (below)
kb(){let e=document.activeElement;while(e&&e.shadowRoot&&e.shadowRoot.activeElement)e=e.shadowRoot.activeElement;
if(e&&e.tagName=='IFRAME')return 1e5+Math.max(0,Math.round(e.getBoundingClientRect().top));if(!e||e.disabled||e.readOnly||!(e.isContentEditable||e.tagName=='TEXTAREA'||e.tagName=='INPUT'&&!/^(checkbox|radio|button|submit|reset|range|color|file|image|hidden)$/.test(e.type)))return -1;
return Math.max(0,Math.round(e.getBoundingClientRect().bottom))},
copy(cut){const s=this.sel();if(cut&&s)document.execCommand('delete');return s||(cut?'':location.href)},
all(){const a=document.activeElement;if(this.ed(a)&&a.select)a.select();else document.execCommand('selectAll')},
// Instagram reels and TikTok's phone site (a .swiper, moves only by finger), d = 1 next, -1 previous, 0 only ask. 0 = no reel here (scroll normally), 1 = done, 2 = needs a finger swipe.
reel(d){const T=/(^|\.)tiktok\.com$/.test(location.hostname)&&!!document.querySelector('.swiper');if(!T&&(!/(^|\.)instagram\.com$/.test(location.hostname)||!/^\/(reels?|direct)\b/.test(location.pathname)))return 0;
const H=innerHeight,vs=[...document.querySelectorAll('video')].map(v=>[v,v.getBoundingClientRect()]).filter(([v,r])=>r.width>=innerWidth*.6&&r.height>=H*.6).sort((a,b)=>a[1].top-b[1].top);
let c=-1;vs.forEach(([v,r],i)=>{if(r.bottom>0&&r.top<H&&(c<0||Math.abs(r.top)<Math.abs(vs[c][1].top)))c=i});if(c<0)return 0;if(!d)return 1;if(T)return 2;
let s=vs[c][0].parentElement;while(s&&!(s.scrollHeight>s.clientHeight+20&&/auto|scroll/.test(getComputedStyle(s).overflowY)))s=s.parentElement;s=s||document.scrollingElement;
const top=s===document.scrollingElement?0:Math.max(0,s.getBoundingClientRect().top),n=vs[c+d],y=s.scrollTop;
s.scrollBy({top:n?n[1].top-top:d*vs[c][1].height,behavior:'instant'});return s.scrollTop!==y||d<0&&y<=0?1:2}};)JS";

// The list of a <select> is a window of its own that no picture shows, so the page gets a list like Android's.
// In a shadow root (styles of the site stay out), top layer, inside an open modal <dialog> (all else is inert there).
// ponytail: date, time and colour pickers are not replaced; date and time can be typed.
static const wchar_t* PICK_JS = LR"JS((()=>{let open=null;
const css='position:fixed;inset:0;width:100%;height:100%;max-width:none;max-height:none;margin:0;padding:0;border:0;z-index:2147483647;background:rgba(0,0,0,.6);display:block';
const shut=()=>{if(open)open.remove();open=null};
addEventListener('pagehide',shut);
addEventListener('mousedown',e=>{const s=e.composedPath()[0]?.closest?.('select');if(!e.isTrusted||e.button||!s||s.multiple||s.size>1||s.disabled)return;
e.preventDefault();e.stopImmediatePropagation();shut();
const box=document.createElement('div'),r=box.attachShadow({mode:'open'}),list=document.createElement('div'),t0=Date.now();box.setAttribute('data-vb-pick','');box.style.cssText=css;
list.style.cssText='position:absolute;left:16px;right:16px;top:50%;transform:translateY(-50%);max-height:86%;overflow:auto;overscroll-behavior:contain;background:#1b1e23;color:#eee;border-radius:14px;padding:6px 0;font:17px/1.3 system-ui;text-align:left';
const row=(txt,st)=>{const d=document.createElement('div');d.textContent=txt;d.style.cssText='padding:12px 18px;overflow-wrap:anywhere;'+st;list.append(d);return d};let group=null,cur=null;
[...s.options].forEach((o,i)=>{const g=o.parentElement.tagName=='OPTGROUP'?o.parentElement:null;if(o.hidden||g&&g.hidden)return;if(g&&g!==group)row(g.label,'color:#a3abb5;font-size:14px;padding-bottom:4px');group=g;
const no=o.disabled||g&&g.disabled,on=i==s.selectedIndex,d=row(o.label||o.text||String.fromCharCode(160),(no?'color:#6d757f;':'')+(on?'background:#2b3a55;':''));d.dataset.i=i;if(on)cur=d;
d.onclick=()=>{if(no||Date.now()-t0<250)return;shut();if(s.selectedIndex==i)return;s.selectedIndex=i;for(const n of ['input','change'])s.dispatchEvent(new Event(n,{bubbles:true,composed:n=='input'}))}});
r.append(list);for(const n of ['mousedown','mouseup','pointerdown','pointerup','click','wheel'])box.addEventListener(n,v=>v.stopPropagation(),{passive:true});
box.addEventListener('click',v=>{if(v.composedPath()[0]===box&&Date.now()-t0>250)shut()});
let host=null;for(let n=s;n;n=n.parentNode||n.host)if(n.matches?.('dialog:modal')){host=n;break}
(host||document.fullscreenElement||document.body).append(box);try{box.popover='manual';box.showPopover()}catch{}open=box;cur?.scrollIntoView({block:'center'})},true)})();)JS";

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
// Fullscreen: Chromium says "not granted" to a hidden window unless it is always allowed (see session), and for some seconds after
// leaving it. So: only after a click of the player (always allowed would mean without one), and asked again for a while.
static const wchar_t* FULL_JS = LR"JS((()=>{const E=Element.prototype,real=E.requestFullscreen;if(!real)return;
E.requestFullscreen=async function(o){if(!navigator.userActivation.isActive)throw new TypeError('Permissions check failed');
for(let end=Date.now()+7000;;){try{return await real.call(this,o)}catch(e){if(!/not granted/.test(e)||Date.now()>end||!this.isConnected)throw e}await new Promise(r=>setTimeout(r,250))}};
const old=function(){this.requestFullscreen().catch(()=>{})};E.webkitRequestFullscreen=E.webkitRequestFullScreen=old;const V=HTMLVideoElement.prototype;V.webkitEnterFullscreen=V.webkitEnterFullScreen=old})())JS";

// Android's older way to ask how the phone is held; screen.orientation itself comes from tell_turn().
static const wchar_t* ORIENT_JS = LR"JS((()=>{const o=screen.orientation;if(!o||'orientation' in window||!/Android/.test(navigator.userAgent))return;let h=null;
Object.defineProperty(window,'orientation',{get:()=>o.angle,configurable:true,enumerable:true});
Object.defineProperty(window,'onorientationchange',{get:()=>h,set:f=>{h=typeof f=='function'?f:null},configurable:true,enumerable:true});
// On a phone the window is the page; here it would be PC pixels, and YouTube sizes its fullscreen video by it.
for(const k of ['Width','Height'])Object.defineProperty(window,'outer'+k,{get:()=>window['inner'+k],configurable:true,enumerable:true});
addEventListener('orientationchange',e=>{if(h)h.call(window,e)});o.addEventListener('change',()=>dispatchEvent(new Event('orientationchange')))})())JS";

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
let sc=null,wide=false,chain=Promise.resolve();
const paint=f=>{if(!sc){sc=new OffscreenCanvas(SW,SH).getContext('2d',{alpha:false});sc.fillStyle='#101317';sc.fillRect(0,0,SW,SH)}f(sc)};
const show=()=>{if(sc)put('screen',()=>new VF(sc.canvas,{timestamp:now()}))};
const text=(c,a,b)=>{c.fillStyle='#101317';c.fillRect(0,0,SW,SH);c.textAlign='center';c.fillStyle='#fff';c.font='600 44px system-ui';c.fillText(a,SW/2,SH/2-10);c.fillStyle='#8a929c';c.font='26px system-ui';c.fillText(b,SW/2,SH/2+44)};
W.addEventListener('sharedbufferreceived',e=>{buf=e.getBuffer()});
W.addEventListener('message',e=>{const d=e.data;if(!d||!d.gta)return;
 if(d.gta=='r'){const f=wait.get(d.id);wait.delete(d.id);if(f)f(d)}
 else if(d.gta=='s'){  // phone screen: a new JPEG of the page or the bar, or (i<0) twice a second "still the same" / "closed"
  const j=d.i<0||!buf?null:new Blob([new Uint8Array(buf,3*PIC+100*SND+d.i*SHOT,d.n).slice()],{type:'image/jpeg'});
  chain=chain.then(async()=>{if(j){const b=await createImageBitmap(j);paint(c=>{const w=b.width>SW,k=SW/b.width,t=(SH-SW*k)/2;if(w!=wide){wide=w;c.fillStyle='#101317';c.fillRect(0,0,SW,SH)}const o=d.bar||b.height==(w?SW:SH)?0:SBAR;w?c.drawImage(b,0,t+o*k,SW,b.height*k):c.drawImage(b,0,o)});b.close()}else if(!d.on)paint(c=>text(c,'Phone screen is off','Open the Browser or Camera app'));show()}).catch(()=>{})}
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

static std::wstring address(Tab* t) {  // "" = an empty page
    std::wstring u = t->later.empty() ? source(t->v) : t->later;
    return u.rfind(L"about:", 0) == 0 ? L"" : u;
}
static std::wstring name(Tab* t) { return t->later.empty() ? title(t->v) : t->later_title; }

static void js(ICoreWebView2* v, const std::wstring& code) { if (v) v->ExecuteScript(code.c_str(), nullptr); }

static std::wstring live_text();
static struct { Tab* t; ICoreWebView2ScriptDialogOpeningEventArgs* a; ICoreWebView2Deferral* d; } g_dialog;  // the website's open alert / confirm / prompt; t = null: none
static bool g_picking;     // the camera roll is open instead of the menu
static bool g_eye;         // ... or the camera (EYE_HTML)
static bool g_aim;         // ... which is looking for a picture: viewfinder, walking and looking around
struct Strip {  // a small picture that seldom changes: address bar, on-screen keyboard
    const wchar_t* kind; long long want = -1, written = -1;
    int gen = 1, done = 0;             // gen bumps whenever it should be captured again; done = the last captured one (0 = send a fresh picture)
    ULONGLONG until = 0, cap = 0;      // look again until then: scripts and input reach the picture a little later; running capture
    size_t hash = 0;
    void changed() { gen++; until = GetTickCount64() + 400; }
};
static Strip g_barpic{L"bar"}, g_kbpic{L"kb"};
static void bar_changed() { g_barpic.changed(); }

static void emit(std::string_view name, const char* json) {
    if (!g_host || g_host->size < offsetof(vise_host_api_v1, emit_event) + sizeof(void*) || !g_host->emit_event) return;
    vise_sv n{name.data(), name.size()}, p{json, strlen(json)};
    g_host->emit_event(g_host->ctx, &n, &p, 1);  // 1 = on the next script tick (we are not on that thread)
}

static int g_arrows;                 // arrow keys that move the text cursor (bits of __vb.ca)
static bool g_field;                 // a text field has the focus
static bool game_keys();             // Menu > Controls > "Keyboard plays the page"
static ULONGLONG g_arrows_check;     // when to ask the page again (0 = no need)
static void set_arrows(int bits, bool force = false) {
    if (game_keys() && !g_field) bits = 31;  // 16 = keyboard plays the page: all arrows and Enter go to it, Luau blocks the game's keys
    if (bits == g_arrows && !force) return;
    g_arrows = bits;
    char j[30]; sprintf_s(j, "{\"arrows\":%d}", bits);
    emit("browser_keys", j);
}
// The on-screen keyboard. Luau draws its picture and moves the page up by g_kb_pan px, so that the text field stays visible.
static bool g_kb_open, g_kb_manual;   // manual: opened with X, stays without a known text field (fields in frames of other sites)
static int g_kb_pan, g_kb_cols = 10, g_kb_miss;
static std::string g_kb_rows;         // widths of the keys, "1,1,1|1.5,1": Luau marks the chosen key
static const int KB_WAIT = 4000;      // ms after a click: slow sites, or a new page that focuses its search field
static ULONGLONG g_kb_may;            // a click may open it until then: some sites give the focus late
static HKL g_kb_layout;               // the letters on it
static void kb_emit() {
    emit("browser_kb", (std::string("{\"open\":") + (g_kb_open ? "true" : "false") + ",\"pan\":" + std::to_string(g_kb_pan) + ",\"cols\":" + std::to_string(g_kb_cols) + ",\"rows\":\"" + g_kb_rows + "\"}").c_str());
}
static void kb_show(bool open, int pan, bool force = false) {
    if (open && !g_kb) return;
    g_kb_may = 0; g_kb_miss = 0;
    if (!open) g_kb_manual = false;
    HKL now = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
    if (open && !g_kb_open && now != g_kb_layout) {
        g_kb_layout = now;
        size_t most = 10; std::wstring arg;
        for (auto [a, b, extra] : {std::tuple{0x10, 0x1B, 0}, {0x1E, 0x28, 0}, {0x2C, 0x34, 3}}) {  // the letter keys, row by row
            std::wstring row; BYTE ks[256] = {}; wchar_t ch[8];
            for (UINT sc = a; sc <= (UINT)b; sc++) if (UINT vk = MapVirtualKeyExW(sc, MAPVK_VSC_TO_VK_EX, now); vk && ToUnicodeEx(vk, sc, ks, ch, 8, 4, now) == 1 && IsCharAlphaW(ch[0])) row += ch[0];
            most = max(most, row.size() + extra);
            arg += (arg.empty() ? L"" : L",") + js_str(row);
        }
        g_kb_cols = (int)most;
        js(g_kb, L"set([" + arg + L"])");
    }
    if (open == g_kb_open && pan == g_kb_pan && !force) return;
    if (open && !g_kb_open) { js(g_kb, L"sym=false;up=0;draw()"); g_kbpic.changed(); }
    g_kb_open = open; g_kb_pan = open ? pan : 0;
    kb_emit();
}
static void end_typing() { g_rep.stop(); g_arrows_check = 0; g_field = false; set_arrows(0); }
static void set_focus(ICoreWebView2* v) {
    end_typing();
    if (g_focus == g_bar && v != g_bar) { js(g_bar, L"u.blur()"); bar_changed(); }  // every view believes it has the focus
    g_focus = v;
}
static void bar_update() {
    Tab* t = active_tab();
    std::wstring u = t ? address(t) : L"";
    wchar_t tail[120];
    swprintf(tail, 120, (L",menu:%d,star:%d,tabs:%d,load:%d,live:'" + live_text() + L"'})").c_str(), g_menu_open, find_entry(g_bm, u) >= 0 && !u.empty(), (int)g_tabs.size(), t && t->loading);
    js(g_bar, L"upd({url:" + js_str(u) + L",sub:" + js_str(g_sub ? g_sub_name : L"") + L",host:" + js_str(g_menu_open ? (g_dialog.t ? L"Message" : g_eye ? L"Camera" : g_picking ? L"Camera roll" : L"") : host_of(u)) + tail);
    bar_changed();
}

// Views stay "visible" and are parked outside the window instead: a WebView hidden with
// put_IsVisible(FALSE) kept returning its old picture after being shown again.
static void place(ICoreWebView2Controller* c, bool on) {
    c->put_IsVisible(TRUE);
    c->put_Bounds(on ? RECT{0, BAR, W, H} : RECT{W + 50, BAR, 2 * W + 50, H});
}
// Tabs from last time load when they are seen for the first time, not while the game starts.
static void wake() {
    Tab* t = active_tab();
    if (!g_on || !t || t->later.empty()) return;
    std::wstring u; u.swap(t->later);
    t->v->Navigate(u.c_str());
}
static void fresh_pictures();
static void show_views() {
    wake();
    Tab* at = active_tab();
    if (bool f = g_menu_open ? g_eye : at && at->full; f != g_full) {
        g_full = f; BAR = f ? 0 : BAR_H; PH = H - BAR;
        fresh_pictures();
    }
    for (int i = 0; i < (int)g_tabs.size(); i++) place(g_tabs[i]->c, !g_menu_open && i == g_active);
    if (g_menuc) place(g_menuc, g_menu_open);
}

static std::vector<Entry> g_perm, g_media;  // permissions.tsv / media.tsv
static std::wstring setting(const wchar_t* k, const wchar_t* def) { int i = find_entry(g_media, k); return i < 0 ? def : g_media[i].t; }
static bool game_keys() { return setting(L"gamekeys", L"off") == L"on"; }

// "Stand still while browsing": Luau then blocks walking while the browser is open. Told at every opening, it keeps nothing itself.
// "Don't look around" (on by default) the same way for the camera.
static void send_still() {
    emit("browser_still", setting(L"still", L"off") == L"on" ? "{\"on\":true}" : "{\"on\":false}");
    emit("browser_look", setting(L"look", L"on") == L"on" && !g_aim ? "{\"on\":true}" : "{\"on\":false}");
}

static void turn();
static void send_turn() { emit("browser_turn", (std::string("{\"on\":") + (g_wide ? "true" : "false") + ",\"full\":" + (g_full ? "true" : "false") + "}").c_str()); }

// The controls page shows the device used last.
static void use_pad(bool pad) {
    if (pad == g_pad) return;
    g_pad = pad;
    if (!pad) kb_show(false, 0);  // there is a real keyboard
    if (g_menu_open && !g_picking && !g_dialog.t) js(g_menu, pad ? L"scheme(1)" : L"scheme(0)");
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

static void menu_render(bool list = false) {  // list: open at the page with the tabs
    if (!g_menu) return;
    g_sub = false;
    auto pairs = [](const std::vector<Entry>& v, size_t max) {
        std::wstring r = L"[";
        for (size_t i = 0; i < v.size() && i < max; i++) r += (i ? L"," : L"") + (L"[" + js_str(v[i].t) + L"," + js_str(v[i].u) + L"]");
        return r + L"]";
    };
    std::vector<Entry> tabs;
    for (Tab* t : g_tabs) tabs.push_back({address(t), name(t)});
    std::vector<Entry> mics;
    for (auto& m : mic_names()) mics.push_back({L"", m});
    Tab* at = active_tab();
    std::wstring data = std::wstring(list ? L"{list:1,still:" : L"{still:") + (setting(L"still", L"off") == L"on" ? L"1" : L"0") + L",look:" + (setting(L"look", L"on") == L"on" ? L"1" : L"0") + L",gk:" + (game_keys() ? L"1" : L"0") + L",news:" + (g_news ? L"1" : L"0") + L",desk:" + (at && at->want_desktop ? L"1" : L"0") + L",ads:" + (setting(L"ads", L"block") == L"block" ? L"1" : L"0") + L",closed:" + (g_closed.empty() || g_tabs.size() >= MAX_TABS ? L"0" : L"1") + L",pad:" + std::to_wstring(g_pad) + L",active:" + std::to_wstring(g_active) + L",tabs:" + pairs(tabs, MAX_TABS) +
                        L",cam:" + js_str(setting(L"cam", L"phone")) + L",vid:" + js_str(setting(L"vid", L"high")) + L",scr:" + js_str(setting(L"scr", L"game")) + L",aud:" + js_str(setting(L"aud", L"site")) +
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
    std::wstring root = roll_dir(L"BROWSER_ROLL_DIR");
    if (root.empty()) logs("browser: no phone photos found in this runner's folders");
    root += L"\\";
    if (root.size() > 1) each(root + L"*", [&](const WIN32_FIND_DATAW& t) {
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
    each(dir + L"CAM_*", [&](const WIN32_FIND_DATAW& p) { all.push_back({(ULONGLONG)p.ftLastWriteTime.dwHighDateTime << 32 | p.ftLastWriteTime.dwLowDateTime, p.cFileName}); });  // taken here (eye_save, rec_done)
    std::sort(all.begin(), all.end(), [](const P& a, const P& b) { return a.t > b.t; });
    g_roll.clear();
    for (auto& p : all) g_roll.push_back(p.name);
    each(dir + L"GTA_*.jpg", [&](const WIN32_FIND_DATAW& p) {  // deleted on the phone: our copy goes too
        if (std::find(g_roll.begin(), g_roll.end(), p.cFileName) == g_roll.end()) DeleteFileW((dir + p.cFileName).c_str());
    });
}

static bool roll_host() {
    winrt::com_ptr<ICoreWebView2_3> v3;
    if (!g_menu || FAILED(g_menu->QueryInterface(IID_PPV_ARGS(v3.put())))) return false;
    CreateDirectoryW((g_data + L"camera_roll").c_str(), nullptr);
    return SUCCEEDED(v3->SetVirtualHostNameToFolderMapping(L"camera-roll.invalid", (g_data + L"camera_roll").c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS));  // this view only
}
static void roll_render() {
    load_roll();
    if (!roll_host()) return;
    std::wstring d = std::wstring(L"{multi:") + (g_pick.multi ? L"1" : L"0") + L",n:[";
    for (size_t i = 0; i < g_roll.size() && i < 300; i++) d += (i ? L"," : L"") + js_str(g_roll[i]);
    g_menu->NavigateToString(repl(repl(ROLL_HTML, L"%GO%", GO_JS), L"%DATA%", d + L"]}").c_str());
}

static void dialog_answer(bool ok, const std::wstring& text) {  // the page waits until this
    auto g = g_dialog;
    if (!g.t) return;
    g_dialog = {};
    if (ok) { g.a->put_ResultText(text.c_str()); g.a->Accept(); }
    g.d->Complete(); g.d->Release(); g.a->Release();
}

static void set_menu(bool open);
static void page_dialog(Tab* t, ICoreWebView2ScriptDialogOpeningEventArgs* a) {
    COREWEBVIEW2_SCRIPT_DIALOG_KIND k; LPWSTR p = nullptr;
    if (FAILED(a->get_Kind(&k))) return;
    if (k == COREWEBVIEW2_SCRIPT_DIALOG_KIND_BEFOREUNLOAD) { a->Accept(); return; }  // "leave this page?": the user just said so
    if (!g_on || t != active_tab() || t->quiet || g_dialog.t) return;               // nobody sees it: Cancel, the page goes on
    set_menu(false);
    ICoreWebView2Deferral* d = nullptr;
    if (!g_menu || FAILED(a->GetDeferral(&d)) || !d) return;
    a->AddRef(); g_dialog = {t, a, d};
    auto text = [&](HRESULT hr) { std::wstring r; if (SUCCEEDED(hr) && p) r = p; CoTaskMemFree(p); p = nullptr; return r.substr(0, 2000); };
    std::wstring from = host_of(text(a->get_Uri(&p))), msg = text(a->get_Message(&p)), def = text(a->get_DefaultText(&p));
    std::wstring data = L"{host:" + js_str(from.empty() ? L"This page" : from) + L",text:" + js_str(msg) + L",def:" + js_str(def) + L",again:" + (t->dialogs++ ? L"1" : L"0") +
        L",kind:" + (k == COREWEBVIEW2_SCRIPT_DIALOG_KIND_ALERT ? L"'alert'}" : k == COREWEBVIEW2_SCRIPT_DIALOG_KIND_PROMPT ? L"'prompt'}" : L"'confirm'}");
    g_menu->NavigateToString(repl(repl(DIALOG_HTML, L"%GO%", GO_JS), L"%DATA%", data).c_str());
    g_menu_open = true; g_sub = false;
    kb_show(false, 0);
    set_focus(g_menu);
    show_views();
    bar_update();
}

static void eye_update();
static void set_menu(bool open) {
    if (g_eye) { g_eye = false; eye_update(); }
    dialog_answer(false, L"");  // anything else than an answer = Cancel
    kb_show(false, 0);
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
        if (site) s->put_AreDefaultScriptDialogsEnabled(FALSE);  // see page_dialog
        s->Release();
    }
    v->AddScriptToExecuteOnDocumentCreated(HELPERS, nullptr);
    if (site) { v->AddScriptToExecuteOnDocumentCreated(PICK_JS, nullptr); v->AddScriptToExecuteOnDocumentCreated(CAM_JS, nullptr); v->AddScriptToExecuteOnDocumentCreated(SOUND_JS, nullptr); v->AddScriptToExecuteOnDocumentCreated(WIDE_JS, nullptr); v->AddScriptToExecuteOnDocumentCreated(ORIENT_JS, nullptr); v->AddScriptToExecuteOnDocumentCreated(FULL_JS, nullptr); }
    // The host window never gets real focus (the game keeps it), so tell Chromium the page is focused:
    // otherwise no text cursor is drawn in input fields and selections are grey.
    v->CallDevToolsProtocolMethod(L"Emulation.setFocusEmulationEnabled", L"{\"enabled\":true}",
        new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT, LPCWSTR) -> HRESULT { return S_OK; }));
}

static void create_tab(const std::wstring& url, const Entry* old = nullptr, std::function<void()> then = nullptr, ICoreWebView2* opener = nullptr);

//////////////////////////////////////////////////////////// camera and microphone for websites

// Who gets the live pictures / sound: one entry per document (f = null: the tab's main document).
struct Live { Tab* t; ICoreWebView2Frame2* f; std::wstring origin; bool cam, game, screen; ICoreWebView2SharedBuffer* b; BYTE* p; int vi, ai, si; };
static const size_t SHOT = 1 << 20, SHOTS_AT = 3 * (size_t)CAM_BYTES + 100 * sizeof(Packet);  // phone screen: 4 JPEGs of up to 1 MB
// An open question to the user. `key` = "<kind> <origin>"; done(allowed) runs exactly once.
struct Ask { int id; std::wstring key; Tab* t; ICoreWebView2Frame2* f; std::function<void(bool)> done; std::wstring what = L""; };
static std::vector<Live> g_live;
static std::vector<Ask> g_ask;
static Camera g_camera; static GameSound g_sound;
static bool g_cellcam;               // the phone's Camera app is open (told by Luau)
static bool g_mic_live;              // Windows says our WebView2 is recording
static std::wstring g_shown_live;
static ULONGLONG g_last_pic;
static size_t g_last_hash;           // last page picture (0 = send a fresh one)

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
    int part = g_cellcam ? CAM_SQUARE : CAM_ALL;  // with the Camera app open only that
    if (g_camera.w.running() && (!cam || g_camera.part != part)) g_camera.stop();
    if (cam && !g_camera.w.running()) {
        if (HWND w = game_window(g_win)) g_camera.start(w, part, GetCurrentThreadId(), logs); else logs("browser: game window not found");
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

// The camera of the phone: while g_aim the script shows the viewfinder and lets the player walk and look; "shot <wide>" then takes one
// picture of the game's window (cut to the viewfinder's hole) and hands it to EYE_HTML (RGBA in a shared buffer).
static Look g_filter;  // the filter, on the screen
static Camera g_eyecam; static ICoreWebView2SharedBuffer* g_eyeb; static BYTE* g_eyep;
static void send_eye() {
    RECT r{0, 0, 16, 9}; if (HWND w = g_aim ? game_window(g_win) : nullptr) GetClientRect(w, &r);
    emit("browser_eye", ("{\"on\":" + std::string(g_aim ? "true" : "false") + ",\"ratio\":" + std::to_string(r.bottom > 0 ? (double)r.right / r.bottom : 16 / 9.) + "}").c_str());
}
// Video: "rec <wide>" starts, "rec -1" ends; written to rec.mp4, which becomes CAM_*.mp4 in the camera roll when it is complete.
static Recorder g_rec; static std::wstring g_clip, g_drop;  // the video on the page; one that was taken again: deleted as soon as the page lets go of it
static void send_rec(bool on) { emit("browser_rec", on ? "{\"on\":true}" : "{\"on\":false}"); }
static std::wstring cam_name(const wchar_t* ext) {
    SYSTEMTIME t; wchar_t n[60]; GetLocalTime(&t);
    swprintf(n, 60, L"CAM_%04d%02d%02d_%02d%02d%02d_%03d.%s", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, ext);
    return n;
}
static void aim(bool on) { g_aim = on; Mouse::scale = on ? 200 : 100; if (!on) g_filter.stop(); send_eye(); send_still(); }
static std::wstring rec_keep() {  // the finished video goes into the camera roll; "" = there is none
    if (!g_rec.ok) return L"";
    std::wstring n = cam_name(L"mp4");
    return MoveFileW(g_rec.path.c_str(), (g_data + L"camera_roll\\" + n).c_str()) ? n : L"";
}
static void eye_update() {
    if (!g_eye || !g_on) { g_eyecam.stop(); if (g_rec.w.running()) { g_rec.stop(); rec_keep(); } }
    if (!g_eye && g_aim) aim(false);
    if (!g_eye && g_eyeb) { g_eyeb->Close(); g_eyeb->Release(); g_eyeb = nullptr; g_eyep = nullptr; }
}
static void eye_open() {
    if (!g_menu || !g_pick.v) return;
    g_eye = true; g_clip.clear(); roll_host();
    g_menu->NavigateToString(repl(EYE_HTML, L"%GO%", GO_JS).c_str());
    show_views(); bar_update();
}
static void eye_ready() {
    winrt::com_ptr<ICoreWebView2Environment12> env; winrt::com_ptr<ICoreWebView2_17> v;
    if (!g_eye || g_eyeb || FAILED(g_env->QueryInterface(IID_PPV_ARGS(env.put()))) || FAILED(g_menu->QueryInterface(IID_PPV_ARGS(v.put()))) || FAILED(env->CreateSharedBuffer(CAM_BYTES, &g_eyeb))) return;
    if (FAILED(g_eyeb->get_Buffer(&g_eyep)) || FAILED(v->PostSharedBufferToScript(g_eyeb, COREWEBVIEW2_SHARED_BUFFER_ACCESS_READ_ONLY, nullptr))) { logs("browser: camera page got no buffer"); g_eyep = nullptr; }
    aim(true);
}
static void eye_shot(bool wide) {
    if (!g_aim || g_eyecam.w.running() || g_rec.w.running()) return;
    if (HWND w = game_window(g_win)) g_eyecam.start(w, wide ? CAM_WIDE : CAM_TALL, GetCurrentThreadId(), logs); else logs("browser: game window not found");
}
static void eye_rec(int wide) {
    if (wide < 0) return g_rec.end();
    if (!g_aim || g_eyecam.w.running() || g_rec.w.running()) return;
    UINT32 pid = 0; g_menu->get_BrowserProcessId(&pid);  // its sound is left out
    if (HWND w = game_window(g_win)) g_rec.start(w, wide ? CAM_WIDE : CAM_TALL, setting(L"vid", L"high") == L"small" ? 60 : 80, pid, g_data + L"camera_roll\\rec.mp4", GetCurrentThreadId(), logs); else logs("browser: game window not found");
}
static void rec_done() {
    if (!g_rec.w.running()) return;  // already ended by eye_update
    g_rec.stop();
    g_clip = rec_keep();
    if (g_clip.empty()) return send_rec(false);  // the viewfinder stays
    g_menu->CallDevToolsProtocolMethod(L"Runtime.evaluate", (L"{\"userGesture\":true,\"expression\":" + json_q(L"clip('" + g_clip + L"')") + L"}").c_str(), nullptr);  // as if touched: may play with sound
    aim(false);
}
static void eye_picture() {
    if (!g_eyecam.w.running() || !g_eyep) return;
    {
        std::lock_guard lk(g_eyecam.mx);
        if (!g_eyecam.fresh) return;
        auto in = (const UINT32*)g_eyecam.pic.data(); auto out = (UINT32*)g_eyep;
        for (int i = 0; i < CAM_W * CAM_H; i++) out[i] = 0xFF000000 | (in[i] & 0xFF00) | (in[i] & 0xFF) << 16 | (in[i] >> 16 & 0xFF);  // BGRX -> RGBA
    }
    g_eyecam.stop();
    g_menu->PostWebMessageAsJson(g_eyecam.part == CAM_WIDE ? L"{\"eye\":[1280,720]}" : L"{\"eye\":[720,1280]}");
    aim(false);
}
static std::wstring eye_save(const std::wstring& b64) {  // JPEG from the camera page -> camera roll; "" = failed
    std::string a = w_to_utf8(b64), j(a.size(), '\0'); DWORD n = (DWORD)j.size(), put = 0;
    if (!CryptStringToBinaryA(a.data(), (DWORD)a.size(), CRYPT_STRING_BASE64, (BYTE*)j.data(), &n, nullptr, nullptr) || n < 100 || memcmp(j.data(), "\xff\xd8", 2)) return L"";
    std::wstring dir = g_data + L"camera_roll\\", path = dir + cam_name(L"jpg");
    CreateDirectoryW(dir.c_str(), nullptr);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return L"";
    BOOL ok = WriteFile(f, j.data(), n, &put, nullptr); CloseHandle(f);
    return ok && put == n ? path : L"";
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
    if (!g_drop.empty() && (DeleteFileW(g_drop.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND)) g_drop.clear();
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
       js_str(!g_ask.front().what.empty() ? g_ask.front().what : L"use " + std::wstring(kind == L"phonecam" ? L"the gameplay picture" : kind == L"gameaudio" ? L"the game audio" : kind == L"microphone" ? L"your REAL microphone" : kind == L"phonescreen" ? L"your phone screen" : L"your REAL webcam")) + L")");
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
static void ask(const wchar_t* kind, const std::wstring& origin, Tab* t, ICoreWebView2Frame2* f, std::function<void(bool)> done, const std::wstring& what = L"") {
    static int ids;
    if (origin.empty() || g_ask.size() > 20) { done(false); return; }
    std::wstring key = std::wstring(kind) + L" " + origin;
    if (int i = find_entry(g_perm, key); i >= 0) { done(g_perm[i].t == L"allow"); return; }
    g_ask.push_back({++ids, key, t, f, std::move(done), what});
    show_ask();
}

static void answer(int id, bool yes) {
    if (g_ask.empty() || g_ask.front().id != id) return;
    std::wstring key = g_ask.front().key;
    if (key.rfind(L"phonescreen ", 0) != 0 && key.rfind(L"download ", 0) != 0) {  // these two are asked every time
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
    if (!f || t->field == f) t->field = nullptr;
    if (!f) { t->mic = t->webcam = t->quiet = false; t->dialogs = 0; if (g_dialog.t == t) dialog_answer(false, L""); }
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
    if (what == &Live::screen) { g_last_hash = 0; g_barpic.done = 0; }  // a still page has no new picture by itself: send both once
    sources();
    return true;
}

// The only things a website can say: "what is set up?", "I want the camera / game audio", "I'm done".
static void on_page_msg(Tab* t, ICoreWebView2Frame2* f, const std::wstring& uri, const std::wstring& m) {
    if (m.rfind(L"gta\t", 0) != 0) return;
    size_t e = m.find(L'\t', 4);
    if (e == std::wstring::npos) return;
    std::wstring verb = m.substr(4, e - 4), id = std::to_wstring(_wtoi(m.c_str() + e + 1)), origin = origin_of(uri);
    if (verb == L"field") {  // a text field in a frame got (its end + 1) or lost (0) the focus
        int end = _wtoi(id.c_str());
        if (f && end > 0) { t->field = f; t->field_end = end - 1; } else if (t->field == f) t->field = nullptr;
        if (g_focus == t->v && (g_kb_open || GetTickCount64() < g_kb_may)) g_arrows_check = GetTickCount64() + 1;
    } else if (verb == L"q") {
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
            if (SUCCEEDED(a->get_ProcessFailedKind(&k)) && (k == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED || k == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED)) page_gone(t, nullptr); else return S_OK;
            const ULONGLONG now = GetTickCount64();
            if (k == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {  // every tab gets this
                if (g_again) return S_OK;
                logs("browser: WebView2 crashed");
                if (!g_died || now - g_died > 30000) { g_again = true; PostQuitMessage(0); }  // not again and again
                g_died = now;
            } else {
                logs("browser: page crashed");
                if (!t->crashed || now - t->crashed > 30000) t->v->Reload();  // crashes again at once: left alone, F5 tries again
                t->crashed = now;
            }
            return S_OK; }), &tok);
    t->v->add_ScriptDialogOpening(new Cb<ICoreWebView2ScriptDialogOpeningEventHandler, ICoreWebView2*, ICoreWebView2ScriptDialogOpeningEventArgs*>(
        [t](ICoreWebView2*, ICoreWebView2ScriptDialogOpeningEventArgs* a) -> HRESULT { page_dialog(t, a); return S_OK; }), &tok);
    // Real microphone / webcam. Location, notifications, clipboard...: "no", because nobody would see WebView2's question.
    t->v->add_PermissionRequested(new Cb<ICoreWebView2PermissionRequestedEventHandler, ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs*>(
        [t](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* a) -> HRESULT {
            COREWEBVIEW2_PERMISSION_KIND k; LPWSTR u = nullptr; ICoreWebView2Deferral* d = nullptr;
            if (FAILED(a->get_PermissionKind(&k)) || k == COREWEBVIEW2_PERMISSION_KIND_AUTOPLAY || k == COREWEBVIEW2_PERMISSION_KIND_OTHER_SENSORS) return S_OK;  // no question for these
            a->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
            winrt::com_ptr<ICoreWebView2PermissionRequestedEventArgs3> a3;  // our list decides every time
            if (SUCCEEDED(a->QueryInterface(IID_PPV_ARGS(a3.put())))) a3->put_SavesInProfile(FALSE);
            if (k != COREWEBVIEW2_PERMISSION_KIND_MICROPHONE && k != COREWEBVIEW2_PERMISSION_KIND_CAMERA) return S_OK;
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
    if (SUCCEEDED(t->v->QueryInterface(IID_PPV_ARGS(v4.put())))) {
        v4->add_DownloadStarting(new Cb<ICoreWebView2DownloadStartingEventHandler, ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs*>(
            [t](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* a) -> HRESULT {  // no file reaches the PC without a yes
                a->put_Handled(TRUE); a->put_Cancel(TRUE);
                ICoreWebView2Deferral* d = nullptr; LPWSTR p = nullptr;
                std::wstring from = origin_of(source(t->v)), file;
                winrt::com_ptr<ICoreWebView2DownloadOperation> op;
                if (from.empty() && SUCCEEDED(a->get_DownloadOperation(op.put())) && SUCCEEDED(op->get_Uri(&p))) from = origin_of(take(p));  // a link that opened a new tab
                p = nullptr;
                if (SUCCEEDED(a->get_ResultFilePath(&p))) file = take(p);
                file = file.substr(file.find_last_of(L'\\') + 1);
                if (file.size() > 40) file = file.substr(0, 25) + L"..." + file.substr(file.size() - 12);  // the end tells what it is
                if (from.empty()) logs("browser: download refused, the site is not https");
                if (from.empty() || FAILED(a->GetDeferral(&d)) || !d) return S_OK;
                a->AddRef();
                ask(L"download", from, t, nullptr, [=](bool yes) {
                    if (yes) a->put_Cancel(FALSE);
                    d->Complete(); d->Release(); a->Release();
                }, L"save " + file + L" in your PC's Downloads folder");
                return S_OK;
            }), &tok);
        v4->add_FrameCreated(new Cb<ICoreWebView2FrameCreatedEventHandler, ICoreWebView2*, ICoreWebView2FrameCreatedEventArgs*>(
            [t](ICoreWebView2*, ICoreWebView2FrameCreatedEventArgs* a) -> HRESULT {
                winrt::com_ptr<ICoreWebView2Frame> f; if (SUCCEEDED(a->get_Frame(f.put())) && f) watch_frame(t, f.get()); return S_OK; }), &tok);
    }
}

// Ad blocker = uBlock Origin Lite, the unchanged browser extension, in scripts\browser\ublock.
static ICoreWebView2BrowserExtension* g_ubo;
static bool ads_off() { return setting(L"ads", L"block") != L"block"; }
static ICoreWebView2Controller* g_uboc; static ICoreWebView2* g_ubov;  // for a moment only: a page of the extension itself, the way to its settings
static std::function<void()> g_ubo_then; static bool g_ubo_done; static ULONGLONG g_ubo_at;  // it answered, or 8 s are over: the message loop closes that page (not possible inside its own event) and goes on
static void release(ICoreWebView2Controller*& c, ICoreWebView2*& v) {
    if (c) { c->Close(); c->Release(); c = nullptr; }
    if (v) { v->Release(); v = nullptr; }
}
static void create_ui(const wchar_t* html_or_null, RECT r, ICoreWebView2Controller** oc, ICoreWebView2** ov, std::function<void()> then);
// Its own messages, as its settings page sends them; it keeps the answers in its storage. Level 3 = "complete": also hides ad boxes by
// general rules. The first answer comes when its filters are in place, which it registers anew at every start: pages must wait for that.
static const wchar_t* UBO_JS = LR"js((async()=>{const S=(what,o)=>chrome.runtime.sendMessage({what,...o}),want=['adguard-mobile','deu-0','annoyances-cookies','annoyances-overlays','annoyances-others','annoyances-notifications'];
const set=async()=>{const have=await S('getEnabledRulesets');if(want.some(x=>!have.includes(x)))await S('applyRulesets',{enabledRulesets:[...new Set([...have,...want])]});await S('setDefaultFilteringMode',{level:3});return 'ready'};
return Promise.race([set(),new Promise(r=>setTimeout(r,6000,'slow'))])})())js";
static void ubo_setup(std::function<void()> then) {  // `then` runs when the filters work
    LPWSTR id = nullptr;
    if (g_ubo_then || g_uboc || !g_ubo || FAILED(g_ubo->get_Id(&id)) || !id) { then(); return; }
    std::wstring url = L"chrome-extension://" + std::wstring(id) + L"/web_accessible_resources/noop.html"; CoTaskMemFree(id);
    g_ubo_then = then; g_ubo_done = false; g_ubo_at = GetTickCount64();
    create_ui(nullptr, RECT{0, 0, 10, 10}, &g_uboc, &g_ubov, [url] {
        EventRegistrationToken tok;
        g_ubov->add_NavigationCompleted(new Cb<ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*>(
            [](ICoreWebView2* v, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
                v->CallDevToolsProtocolMethod(L"Runtime.evaluate", (L"{\"awaitPromise\":true,\"returnByValue\":true,\"expression\":" + json_q(UBO_JS) + L"}").c_str(),
                    new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT hr, LPCWSTR j) -> HRESULT {
                        if (!g_uboc) return S_OK;  // the session is over
                        logs(SUCCEEDED(hr) && j && wcsstr(j, L"\"ready\"") ? "browser: ad filters ready" : "browser: ad filter settings failed");
                        g_ubo_done = true; return S_OK;
                    }));
                return S_OK;
            }), &tok);
        g_ubov->Navigate(url.c_str());
    });
}
static void ubo_switch(std::function<void()> then) {
    if (!g_ubo) { then(); return; }
    g_ubo->Enable(!ads_off(), new Cb<ICoreWebView2BrowserExtensionEnableCompletedHandler, HRESULT>([then](HRESULT hr) -> HRESULT {
        if (FAILED(hr)) logs("browser: ad blocker switch failed");
        if (g_ubo && !ads_off()) ubo_setup(then); else then();
        return S_OK; }));
}
static void load_ubo(std::function<void()> then) {  // `then` always runs: a browser without it is better than none
    winrt::com_ptr<ICoreWebView2_13> v; winrt::com_ptr<ICoreWebView2Profile> p; winrt::com_ptr<ICoreWebView2Profile7> p7;
    std::wstring dir = g_root + L"scripts\\browser\\ublock";
    if (GetFileAttributesW((dir + L"\\manifest.json").c_str()) == INVALID_FILE_ATTRIBUTES || FAILED(g_bar->QueryInterface(IID_PPV_ARGS(v.put()))) || FAILED(v->get_Profile(p.put())) ||
        FAILED(p->QueryInterface(IID_PPV_ARGS(p7.put()))) ||
        FAILED(p7->AddBrowserExtension(dir.c_str(), new Cb<ICoreWebView2ProfileAddBrowserExtensionCompletedHandler, HRESULT, ICoreWebView2BrowserExtension*>(
            [then](HRESULT hr, ICoreWebView2BrowserExtension* e) -> HRESULT {
                if (SUCCEEDED(hr) && e) { g_ubo = e; e->AddRef(); logs("browser: uBlock Origin Lite loaded"); }
                else logs("browser: uBlock Origin Lite failed, short ad list instead");
                ubo_switch(then); return S_OK;
            })))) { logs("browser: no uBlock Origin Lite, short ad list instead"); then(); }
}

// Without it: the biggest ad and tracking servers, blocked by Chromium itself.
static void ads(Tab* t) {
    if (g_ubo) return;
    std::wstring l;
    if (!ads_off()) for (const wchar_t* h : {L"doubleclick.net", L"googlesyndication.com", L"googleadservices.com", L"google-analytics.com", L"adnxs.com", L"amazon-adsystem.com",
            L"adsrvr.org", L"criteo.com", L"criteo.net", L"taboola.com", L"outbrain.com", L"pubmatic.com", L"rubiconproject.com", L"openx.net", L"casalemedia.com", L"smartadserver.com", L"scorecardresearch.com",
            L"moatads.com", L"adform.net", L"popads.net", L"propellerads.com", L"exoclick.com", L"mgid.com", L"revcontent.com", L"teads.tv", L"sharethrough.com", L"3lift.com", L"yieldmo.com", L"bidswitch.net", L"media.net"})
        for (const wchar_t* pre : {L"://", L"."}) l += (l.empty() ? L"\"*" : L",\"*") + std::wstring(pre) + h + L"/*\"";
    for (auto& [m, p] : {std::pair<const wchar_t*, std::wstring>{L"Network.enable", L"{\"maxTotalBufferSize\":0,\"maxResourceBufferSize\":0}"}, {L"Network.setBlockedURLs", L"{\"urls\":[" + l + L"]}"}})
        t->v->CallDevToolsProtocolMethod(m, p.c_str(), new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT hr, LPCWSTR) -> HRESULT { if (FAILED(hr)) logs("browser: ad blocking failed"); return S_OK; }));
}

// Websites: a phone's screen, upright or sideways, not the PC's monitor. "Desktop site" keeps the monitor.
// Never with mobile:true, that resets the zoom.
static void tell_turn(Tab* t) {
    wchar_t j[260];
    swprintf(j, 260, L"{\"width\":0,\"height\":0,\"deviceScaleFactor\":0,\"mobile\":false,\"screenWidth\":%d,\"screenHeight\":%d,\"screenOrientation\":{\"type\":\"%s\",\"angle\":%d}}",
             (int)(W / ZOOM), (int)(H / ZOOM), g_wide ? L"landscapePrimary" : L"portraitPrimary", g_wide ? 90 : 0);
    t->v->CallDevToolsProtocolMethod(t->desktop ? L"Emulation.clearDeviceMetricsOverride" : L"Emulation.setDeviceMetricsOverride", t->desktop ? L"{}" : j,
        new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT hr, LPCWSTR) -> HRESULT { if (FAILED(hr)) logs("browser: orientation failed"); return S_OK; }));
}

// Discord sends phones to its app, so it gets the desktop user agent and the whole width.
// A new user agent only counts from the next navigation on, so this one is started again.
static bool user_agent(Tab* t, ICoreWebView2NavigationStartingEventArgs* a) {
    LPWSTR u = nullptr; a->get_Uri(&u);
    std::wstring url = take(u), h = host_of(url);
    bool desktop = t->want_desktop || h == L"discord.com" || (h.size() > 12 && h.compare(h.size() - 12, 12, L".discord.com") == 0);
    if (desktop == t->desktop) return false;
    t->desktop = desktop;
    winrt::com_ptr<ICoreWebView2Settings> s; winrt::com_ptr<ICoreWebView2Settings2> s2;
    if (SUCCEEDED(t->v->get_Settings(s.put())) && SUCCEEDED(s->QueryInterface(IID_PPV_ARGS(s2.put())))) s2->put_UserAgent(desktop ? g_ua.c_str() : UA);
    t->zoom = desktop ? 1.0 : ZOOM;
    tell_turn(t);
    t->c->put_ZoomFactor(t->zoom);
    if (h.empty()) return false;
    a->put_Cancel(TRUE);
    t->v->Navigate(url.c_str());
    return true;
}

static int tab_index(ICoreWebView2* v);
static void give_files(const std::wstring& files) {  // JSON strings: the answer to the website's file question
    if (g_pick.v && tab_index(g_pick.v) >= 0 && !files.empty())
        g_pick.v->CallDevToolsProtocolMethod(L"DOM.setFileInputFiles", (L"{\"files\":[" + files + L"],\"backendNodeId\":" + std::to_wstring(g_pick.node) + L"}").c_str(),
            new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT hr, LPCWSTR) -> HRESULT { if (FAILED(hr)) logs("browser: photo not accepted by the page"); return S_OK; }));
    set_menu(false);
}
static void screen_key(const std::wstring& a);
static void on_ui_msg(const std::wstring& m) {  // from the bar and the menu page only (never from websites)
    size_t tab = m.find(L'\t');
    std::wstring cmd = m.substr(0, tab), arg = tab == std::wstring::npos ? L"" : m.substr(tab + 1);
    Tab* t = active_tab();
    if (cmd == L"go" && !arg.empty()) {
        if (t) t->v->Navigate(arg.c_str()); else create_tab(arg);
        set_menu(false);
    } else if (cmd == L"back") {
        if (g_dialog.t) set_menu(false); else if (g_menu_open && g_sub) js(g_menu, L"page('hub')"); else if (g_menu_open && !g_picking) emit("browser_close", "{}"); else if (g_menu_open) set_menu(g_eye);  // the camera goes back to the roll
        else if (t) {  // no history (a tab opened by a page, or from last time): back to the page that opened it, else the menu
            BOOL can = FALSE; t->v->get_CanGoBack(&can);
            if (can) t->v->GoBack(); else if (tab_index(t->opener) >= 0) t->bye = true; else set_menu(true);
        }
    } else if (cmd == L"dlg" && !arg.empty()) {  // "1<text>" OK, "0" Cancel, "q" Cancel and no more of them
        if (arg[0] == L'q' && g_dialog.t) g_dialog.t->quiet = true;
        if (arg[0] == L'1') dialog_answer(true, arg.substr(1));
        set_menu(false);
    } else if (cmd == L"unbm") {
        int i = find_entry(g_bm, arg);
        if (i < 0) return;
        g_bm.erase(g_bm.begin() + i);
        save_list(L"bookmarks.tsv", g_bm);
        bar_update();
    } else if (cmd == L"clearhist") {
        g_hist.clear();
        save_list(L"history.tsv", g_hist);
    } else if (cmd == L"ver") {
        g_news = _wtoi(arg.c_str()) > version_number();
    } else if (cmd == L"sub") {
        g_sub = g_menu_open && !arg.empty(); g_sub_name = arg;
        bar_update();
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
        if (std::wstring u = address(g_tabs[i]); !host_of(u).empty()) { g_closed.push_back({u, name(g_tabs[i])}); if (g_closed.size() > 20) g_closed.erase(g_closed.begin()); }
        page_gone(g_tabs[i], nullptr);
        bool typing_here = g_focus == g_tabs[i]->v;
        g_tabs[i]->c->Close(); g_tabs[i]->c->Release(); g_tabs[i]->v->Release(); delete g_tabs[i];
        g_tabs.erase(g_tabs.begin() + i);
        if (g_active >= i && g_active > 0) g_active--;
        if (typing_here) set_focus(shown());  // Ctrl+W
        if (g_tabs.empty()) create_tab(L""); else if (g_menu_open) { menu_render(g_sub); show_views(); bar_update(); } else set_menu(true);
    } else if (cmd == L"rows") {
        g_kb_rows = w_to_utf8(arg);
        if (g_kb_open) kb_emit();
    } else if (cmd == L"k") {
        screen_key(arg);
    } else if (cmd == L"reopen") {
        if (g_closed.empty() || (int)g_tabs.size() >= MAX_TABS) return;
        std::wstring u = g_closed.back().u; g_closed.pop_back();
        create_tab(u);
    } else if (cmd == L"desk" && t) {
        t->want_desktop = !t->want_desktop;
        std::wstring u = address(t);
        if (!u.empty()) t->v->Navigate(u.c_str());  // a new navigation, so user_agent() sees it; behind the hub, which stays
    } else if (cmd == L"turn") {
        turn();
    } else if (cmd == L"still" || cmd == L"look" || cmd == L"gamekeys") {
        int i = find_entry(g_media, cmd); const wchar_t* now = setting(cmd.c_str(), cmd == L"look" ? L"on" : L"off") == L"on" ? L"off" : L"on";
        if (i < 0) g_media.push_back({cmd, now}); else g_media[i].t = now;
        save_list(L"media.tsv", g_media);
        send_still();
        set_arrows(game_keys() ? 31 : 0, true);
    } else if (cmd == L"ads") {
        int i = find_entry(g_media, L"ads"); const wchar_t* now = setting(L"ads", L"block") == L"block" ? L"show" : L"block";
        if (i < 0) g_media.push_back({L"ads", now}); else g_media[i].t = now;
        save_list(L"media.tsv", g_media);
        for (Tab* x : g_tabs) ads(x);
        ubo_switch([] { if (Tab* t = active_tab(); t && t->later.empty()) t->v->Reload(); });  // not before the switch works
        menu_render();
    } else if (cmd == L"new") {
        create_tab(L"");
    } else if (cmd == L"cam" || cmd == L"aud" || cmd == L"scr" || cmd == L"vid") {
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
        give_files(files);
    } else if (cmd == L"eye") {
        if (arg == L"open") eye_open(); else if (arg == L"ready") eye_ready(); else if (arg == L"again" && g_eye) { if (!g_clip.empty()) g_drop = g_data + L"camera_roll\\" + g_clip; g_clip.clear(); aim(true); }
        else if (arg == L"clip" && g_eye && !g_clip.empty()) { std::wstring c = g_clip; g_clip.clear(); give_files(json_q(g_data + L"camera_roll\\" + c)); }
        else if (g_eye && arg.rfind(L"use", 0) == 0) { std::wstring p = eye_save(arg.substr(3)); if (p.empty()) { logs("browser: photo could not be saved"); set_menu(true); } else give_files(json_q(p)); }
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

// old: a tab from last time; it stays asleep in the background (see wake) and `then` runs.
static void create_tab(const std::wstring& url, const Entry* old, std::function<void()> then, ICoreWebView2* opener) {
    if (!g_env) return;
    if ((int)g_tabs.size() >= MAX_TABS) { if (Tab* t = active_tab(); t && !url.empty()) t->v->Navigate(url.c_str()); return; }
    g_env->CreateCoreWebView2Controller(g_win, new Cb<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller*>(
        [url, then, opener, from = old ? *old : Entry{}](HRESULT hr, ICoreWebView2Controller* c) -> HRESULT {
            if (FAILED(hr) || !c) { logs("browser: tab creation failed"); if (then) then(); return S_OK; }
            Tab* t = new Tab; t->opener = opener; t->c = c; c->AddRef(); c->get_CoreWebView2(&t->v);
            setup_view(c, t->v, RECT{0, BAR, W, H}, ZOOM, true);
            EventRegistrationToken tok;
            auto refresh = [](ICoreWebView2* v) { if (tab_index(v) == g_active) bar_update(); };
            t->v->add_SourceChanged(new Cb<ICoreWebView2SourceChangedEventHandler, ICoreWebView2*, ICoreWebView2SourceChangedEventArgs*>(
                [refresh](ICoreWebView2* v, ICoreWebView2SourceChangedEventArgs*) -> HRESULT { refresh(v); return S_OK; }), &tok);
            t->v->add_DocumentTitleChanged(new Cb<ICoreWebView2DocumentTitleChangedEventHandler, ICoreWebView2*, IUnknown*>(
                [refresh](ICoreWebView2* v, IUnknown*) -> HRESULT { add_history(source(v), title(v)); refresh(v); return S_OK; }), &tok);
            t->v->add_NavigationStarting(new Cb<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*>(
                [t, refresh](ICoreWebView2* v, ICoreWebView2NavigationStartingEventArgs* a) -> HRESULT { if (keep_call(t, a)) return S_OK; if (user_agent(t, a)) return S_OK; t->loading = true; if (v == g_focus) {  // the new page may focus a field because of the same click
                    ULONGLONG may = g_kb_may; end_typing(); kb_show(false, 0);
                    if (GetTickCount64() < may) { g_kb_may = may; g_arrows_check = GetTickCount64() + 300; }
                } refresh(v); return S_OK; }), &tok);
            t->v->add_NavigationCompleted(new Cb<ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*>(
                [t, refresh](ICoreWebView2* v, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT { t->loading = false; refresh(v); return S_OK; }), &tok);
            t->v->add_NewWindowRequested(new Cb<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*>(
                [](ICoreWebView2* v, ICoreWebView2NewWindowRequestedEventArgs* a) -> HRESULT {  // target=_blank -> new tab
                    LPWSTR u = nullptr; a->put_Handled(TRUE);
                    BOOL clicked = TRUE; a->get_IsUserInitiated(&clicked);
                    if (!clicked && !ads_off()) return S_OK;  // a popup nobody asked for; WebView2 has no blocker of its own
                    if (SUCCEEDED(a->get_Uri(&u)) && u) { create_tab(u, nullptr, nullptr, v); CoTaskMemFree(u); }
                    return S_OK;
                }), &tok);
            t->v->add_WindowCloseRequested(new Cb<ICoreWebView2WindowCloseRequestedEventHandler, ICoreWebView2*, IUnknown*>(
                [t](ICoreWebView2*, IUnknown*) -> HRESULT { t->bye = true; return S_OK; }), &tok);  // uBlock closes ad popups this way
            t->v->add_ContainsFullScreenElementChanged(new Cb<ICoreWebView2ContainsFullScreenElementChangedEventHandler, ICoreWebView2*, IUnknown*>(
                [t](ICoreWebView2* v, IUnknown*) -> HRESULT { BOOL b = FALSE; v->get_ContainsFullScreenElement(&b); t->full = b; kb_show(false, 0); show_views(); return S_OK; }), &tok);
            media_events(t);
            ads(t);
            tell_turn(t);
            // File inputs open the camera roll. ponytail: not in iframes from other sites, those still get the Windows dialog
            winrt::com_ptr<ICoreWebView2DevToolsProtocolEventReceiver> files;
            if (SUCCEEDED(t->v->GetDevToolsProtocolEventReceiver(L"Page.fileChooserOpened", files.put())))
                files->add_DevToolsProtocolEventReceived(new Cb<ICoreWebView2DevToolsProtocolEventReceivedEventHandler, ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs*>(
                    [t](ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* a) -> HRESULT {
                        LPWSTR s = nullptr; a->get_ParameterObjectAsJson(&s);
                        std::wstring j = take(s); size_t n = j.find(L"\"backendNodeId\":");
                        if (n == j.npos || g_menu_open || active_tab() != t) return S_OK;
                        int node = _wtoi(j.c_str() + n + 16); bool multi = j.find(L"selectMultiple") != j.npos;
                        // <input capture>: the website wants the camera itself, not the roll
                        t->v->CallDevToolsProtocolMethod(L"DOM.describeNode", (L"{\"backendNodeId\":" + std::to_wstring(node) + L"}").c_str(),
                            new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([t, node, multi](HRESULT hr, LPCWSTR r) -> HRESULT {
                                if (g_menu_open || active_tab() != t) return S_OK;
                                g_pick = {t->v, node, multi};
                                set_menu(true);
                                if (SUCCEEDED(hr) && r && wcsstr(r, L"\"capture\"")) eye_open();
                                return S_OK;
                            }));
                        return S_OK;
                    }), &tok);
            for (auto [m, p] : {std::pair{L"Page.enable", L"{}"}, {L"Page.setInterceptFileChooserDialog", L"{\"enabled\":true}"}})
                t->v->CallDevToolsProtocolMethod(m, p, new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT, LPCWSTR) -> HRESULT { return S_OK; }));
            g_tabs.push_back(t);
            if (then) { t->later = from.u; t->later_title = from.t; then(); return S_OK; }
            g_active = (int)g_tabs.size() - 1;
            t->v->Navigate(url.empty() ? L"https://www.google.com/" : url.c_str());
            set_menu(false);
            return S_OK;
        }));
}

static void close_byes() {  // tabs that closed themselves; back to the page that opened them, not to the menu
    for (int i = 0; i < (int)g_tabs.size(); i++) if (g_tabs[i]->bye) {
        ICoreWebView2* back = i == g_active ? g_tabs[i]->opener : g_tabs[g_active]->v; bool menu = g_menu_open;
        on_ui_msg(L"close\t" + std::to_wstring(i));
        if (int n = tab_index(back); n >= 0) g_active = n;
        if (!g_tabs.empty() && !menu) set_menu(false);
        return;
    }
}

// tabs.tsv = the open tabs, the first line is "tab <index of the shown one>".
static void restore_tabs(std::shared_ptr<std::vector<Entry>> old, size_t i) {
    if (i < old->size() && i <= MAX_TABS) { create_tab(L"", &(*old)[i], [old, i] { restore_tabs(old, i + 1); }); return; }
    g_restored = true;
    if (g_tabs.empty()) { create_tab(L""); return; }
    g_active = min(max(_wtoi((*old)[0].t.c_str()), 0), (int)g_tabs.size() - 1);
    set_menu(false);
}
static void save_tabs() {  // once a second, so a crash of the game loses nothing
    static std::vector<Entry> was;
    if (!g_restored) return;
    std::vector<Entry> now{{L"tab", L"0"}};
    for (int i = 0; i < (int)g_tabs.size(); i++) {
        std::wstring u = address(g_tabs[i]);
        if (host_of(u).empty()) continue;
        if (i == g_active) now[0].t = std::to_wstring(now.size() - 1);
        now.push_back({u, name(g_tabs[i])});
    }
    if (std::equal(now.begin(), now.end(), was.begin(), was.end(), [](const Entry& a, const Entry& b) { return a.u == b.u && a.t == b.t; })) return;
    save_list(L"tabs.tsv", now);
    was = now;
}

static void create_ui(const wchar_t* html_or_null, RECT r, ICoreWebView2Controller** oc, ICoreWebView2** ov, std::function<void()> then) {
    std::wstring html = html_or_null ? repl(html_or_null, L"%GO%", GO_JS) : L"";
    g_env->CreateCoreWebView2Controller(g_win, new Cb<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller*>(
        [=](HRESULT hr, ICoreWebView2Controller* c) -> HRESULT {
            // Hot reload over a version without extensions: its engine is still shutting down, and two kinds cannot share a folder.
            static int tries = 0;
            if (hr == HRESULT_FROM_WIN32(ERROR_INVALID_STATE) && tries++ < 5) { g_rest = 2500; g_again = true; PostQuitMessage(0); return S_OK; }
            if (FAILED(hr) || !c) { char m[60]; sprintf_s(m, "browser: ui view failed %08lX", hr); logs(m); return S_OK; }
            tries = 0;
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
    return g_root + L"scripts\\browser\\" + kind + (g_wide ? L"_w" : L"_") + (g_full ? L"f" : L"") + std::to_wstring(n) + ext;
}

// Right after a turn a view can still answer with a picture of its old shape.
static bool right_shape(std::string_view j, int h) {
    auto u = [&](size_t i) { return (BYTE)j[i] << 8 | (BYTE)j[i + 1]; };
    for (size_t i = 2; i + 9 < j.size() && (BYTE)j[i] == 0xFF; i += 2 + u(i + 2))
        if (BYTE m = j[i + 1]; m >= 0xC0 && m <= 0xC2) return u(i + 7) == W && u(i + 5) == h;
    return false;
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
static ULONGLONG g_cap_page;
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
        if (!right_shape(b, PH)) { g_cap_page = 0; return; }
        size_t h = std::hash<std::string_view>{}(b);
        if (h != g_last_hash || v != g_last_view) {
            if (write_pic(L"frame", n, b) && n == g_next) { g_next++; g_last_hash = h; g_last_view = v; send_screen(false, b); }
        }
        g_cap_page = 0;
    }, [id] { if (g_cap_page == id) g_cap_page = 0; });
}

static void capture_strip(Strip& p, ICoreWebView2* v) {
    if (!v || p.want < 0 || cap_running(p.cap, "browser: bar picture timed out")) return;
    if (p.want != p.written + 1) p.done = 0;  // Luau wants a new one (reopened / restarted)
    if (p.done == p.gen && GetTickCount64() > p.until) return;
    if (!p.done) p.hash = 0;
    const ULONGLONG id = p.cap = GetTickCount64();
    long long n = p.want; int gen = p.gen;
    capture(v, [n, gen, id, &p](std::string_view b) {
        if (p.cap != id) return;
        if (!right_shape(b, &p == &g_barpic ? BAR_H : KB)) { p.cap = 0; return; }
        size_t h = std::hash<std::string_view>{}(b);
        if (h == p.hash) p.done = gen;
        else if (write_pic(p.kind, n, b)) { p.written = n; p.done = gen; p.hash = h; if (&p == &g_barpic && !g_full) send_screen(true, b); }
        p.cap = 0;
    }, [id, &p] { if (p.cap == id) p.cap = 0; });
}

static void fresh_pictures() {  // the shape has changed
    g_cap_page = g_barpic.cap = g_kbpic.cap = 0;  // running captures have the old one
    g_next = g_want;  // those written ahead have the old name, Luau would wait for this number for ever
    g_last_hash = 0; g_barpic.done = g_kbpic.done = 0;
    g_barpic.changed(); g_kbpic.changed();
    send_turn();
}

static void turn() {
    g_wide = !g_wide;
    W = g_wide ? 1206 : 690; H = g_wide ? 690 : 1206; PH = H - BAR; KB = g_wide ? 300 : 420;
    kb_show(false, 0);
    SetWindowPos(g_win, nullptr, 0, 0, W, H + 50 + KB, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (g_barc) g_barc->put_Bounds(RECT{0, 0, W, BAR_H});
    if (g_kbc) g_kbc->put_Bounds(RECT{0, H + 50, W, H + 50 + KB});
    show_views();
    for (Tab* t : g_tabs) tell_turn(t);
    fresh_pictures();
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
    if (Tab* t = active_tab(); t && v == t->v && t->field) { yes(); return; }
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
    x_css = x / z; y_css = (y_css - BAR + g_kb_pan) / z;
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
    if (g_kb_open && b >= H - KB && (c == "click" || c == "key")) {  // "key x y [1 = held]"
        int held = 0; sscanf_s(cmd.c_str(), "%*lld %*s %*f %*f %d", &held);
        js(g_kb, L"hit(" + std::to_wstring(a / ZOOM) + L"," + std::to_wstring((b - (H - KB)) / ZOOM) + L"," + std::to_wstring(held) + L")");
        g_kbpic.changed();
    }
    else if (c == "key") {}
    else if (c == "kb") {  // X
        use_pad(true);
        if (g_kb_open) kb_show(false, 0);
        else if (ICoreWebView2* v = g_focus) { kb_show(true, 0); g_kb_manual = true; g_arrows_check = GetTickCount64() + 1; }
    }
    else if (c == "click" || c == "enter" || c == "down" || c == "drag" || c == "up") {
        double x, y = b;
        ICoreWebView2* v = target(a, y, x);
        auto click = [v, x, y] {
            mouse(v, L"mouseMoved", x, y, false);
            mouse(v, L"mousePressed", x, y, true);
            mouse(v, L"mouseReleased", x, y, false);
            if (v == g_bar) bar_changed();
        };
        if (c != "drag" && c != "up") { set_focus(v); g_arrows_check = GetTickCount64() + 150; g_kb_may = c == "click" ? GetTickCount64() + KB_WAIT : 0; g_kb_manual = false; }
        if (c == "up") { g_arrows_check = GetTickCount64() + 150; g_kb_may = GetTickCount64() + KB_WAIT; }  // the stick moved during the tap
        use_pad(c != "enter" && cmd.back() != 'm');  // Enter is the keyboard, "... m" the mouse, all others are A on the controller
        if (c == "click") click();
        else if (c == "enter") if_editing(v, [v] { key(v, L"Enter", 13, true); if (v == g_bar) bar_changed(); }, click);
        else if (c == "down") { mouse(v, L"mouseMoved", x, y, false); mouse(v, L"mousePressed", x, y, true); }
        else if (c == "drag") mouse(v, L"mouseMoved", x, y, true);
        else mouse(v, L"mouseReleased", x, y, false);
    }
    else if (c == "scroll") {  // "scroll dy x y": real mouse wheel under the cursor
        double z = g_menu_open || !t ? ZOOM : t->zoom, x = 0, y = 0;
        if (sscanf_s(cmd.c_str(), "%*lld %*s %*f %lf %lf", &x, &y) != 2 || y < BAR) { x = W / 2; y = BAR + PH / 2; }
        auto wheel = [v = shown(), x = x / z, y = (y - BAR + g_kb_pan) / z, d = a / z] { mouse(v, L"mouseWheel", x, y, false, d); };
        if (g_menu_open || !t) wheel();
        else if (!is_shorts(t)) reel(t, 0, [wheel, v = shown()](int r) { if (!r && v == shown()) wheel(); });  // reels and Shorts move by "swipe"
    }
    else if (c == "swipe") {  // "swipe 1|-1": the stick was pushed; only means something in a list of short videos
        if (g_menu_open || !t) return;
        int d = a > 0 ? 1 : -1;
        if (is_shorts(t)) finger_swipe(t, d);
        else reel(t, d, [t, d](int r) { if (r == 2 && active_tab() == t) finger_swipe(t, d); });
    }
    else if (c == "back") { if (g_kb_open) kb_show(false, 0); else if (g_full && !g_menu_open) js(t->v, L"document.exitFullscreen()"); else on_ui_msg(L"back"); }
    else if (c == "reload") { if (t && !g_menu_open) t->v->Reload(); }
    else if (c == "home") set_menu(!g_menu_open);
    else if (c == "turn") { if (g_wide != (a > 0)) turn(); }
    else if (c == "shot") eye_shot(a > 0);
    else if (c == "rec") eye_rec((int)a);
    else if (c == "filter") {  // "filter <0 = none> <wide>": only inside the viewfinder's hole, and in photos and videos
        int wide = 0; sscanf_s(cmd.c_str(), "%*lld %*s %*f %d", &wide);
        g_look = std::clamp((int)a, 0, LOOKS - 1); g_filter.part = wide ? CAM_WIDE : CAM_TALL;
    }
    else if (c == "look") { if (g_aim) Mouse::scale = std::clamp((int)a, 10, 300); }  // mouse in the viewfinder, percent
    else if (c == "untype") { if (ICoreWebView2* v = g_focus) if_editing(v, [v] { key(v, L"Backspace", VK_BACK, false); }, [] {}); }  // the y of "hold Y"
    else if (c == "zoom") zoom_by((int)a);
}

static bool read_ipc(const std::wstring& path, bool first) {  // false: caught while it is being written, read it again
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    std::string t(GetFileSize(f, nullptr), '\0'); DWORD got = 0;
    ReadFile(f, t.data(), (DWORD)t.size(), &got, nullptr); CloseHandle(f); t.resize(got);
    size_t end = t.find_last_not_of(" \r\n\t");
    if (end == t.npos || t[end] != '}' || std::count(t.begin(), t.end(), '{') != std::count(t.begin(), t.end(), '}')) return false;
    std::smatch m;
    bool was_on = g_on;
    g_on = std::regex_search(t, std::regex(R"("active"\s*:\s*true)"));
    if (was_on && !g_on && g_dialog.t) set_menu(false);  // a call in that page must go on
    if (g_on && !was_on) { g_last_hash = 0; g_barpic.done = g_kbpic.done = 0; set_arrows(0, true); kb_show(false, 0, true); }  // reopened: Luau dropped its pictures, send fresh ones
    if (g_on && !was_on) { wake(); send_still(); send_turn(); send_eye(); if (g_picking && !g_eye) roll_render(); }  // photos taken meanwhile
    if (g_on != was_on) eye_update();
    bool cam = !first && std::regex_search(t, std::regex(R"("cam"\s*:\s*true)"));  // first: left over from last time
    if (cam != g_cellcam) { g_cellcam = cam; sources(); }
    if (std::regex_search(t, m, std::regex(R"("want"\s*:\s*(\d+))"))) g_want = std::stoll(m[1]);
    if (std::regex_search(t, m, std::regex(R"("bwant"\s*:\s*(\d+))"))) g_barpic.want = std::stoll(m[1]);
    if (std::regex_search(t, m, std::regex(R"("kwant"\s*:\s*(\d+))"))) g_kbpic.want = std::stoll(m[1]);
    if (std::regex_search(t, m, std::regex(R"("sid"\s*:\s*"([^"]*)\")"))) {
        if (!first && m[1] != g_sid) { g_last_seq = -1; set_arrows(0, true); send_still(); send_turn(); send_eye(); }  // script reloaded: its seq restarts at 1
        g_sid = m[1];
    }
    static const std::regex cmd(R"("(\d+ [a-z]+[^"]*)\")");
    long long newest = -1;
    for (auto it = std::sregex_iterator(t.begin(), t.end(), cmd); it != std::sregex_iterator(); ++it) {
        std::string s = (*it)[1];
        if (first) newest = max(newest, std::stoll(s)); else run(s);
    }
    if (first) g_last_seq = newest;  // commands already in the file at startup are stale
    return true;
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

static void screen_key(const std::wstring& a) {  // from the on-screen keyboard: "=<character>" or a name
    ICoreWebView2* v = g_focus;
    if (!v || !g_kb_open || a.empty()) return;
    if (a[0] == L'=') insert_text(v, a.substr(1));
    else {
        if (a == L"enter") key(v, L"Enter", VK_RETURN, true);
        else { int vk = a == L"del" ? VK_BACK : a == L"left" ? VK_LEFT : a == L"right" ? VK_RIGHT : 0; if (vk) key(v, key_name(vk), vk, false); }
        if (v == g_bar) bar_changed();
    }
    g_arrows_check = GetTickCount64() + 50;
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

// "Keyboard plays the page": outside text fields every key goes to the open tab as a real key held down / let go
// (arrows, WASD, space... for browser games). Home, End and F5 stay the browser's; Ctrl shortcuts too.
static bool g_game_down[256];
static void game_key(int vk, bool down) {
    wchar_t key[16] = {}, code[24] = {};
    if (vk >= 'A' && vk <= 'Z') { swprintf(key, 16, L"%c", vk + 32); swprintf(code, 24, L"Key%c", vk); }
    else if (vk >= '0' && vk <= '9') { swprintf(key, 16, L"%c", vk); swprintf(code, 24, L"Digit%c", vk); }
    else {
        struct { int vk; const wchar_t *k, *c; } names[] = {
            {VK_LEFT, L"ArrowLeft", L"ArrowLeft"}, {VK_RIGHT, L"ArrowRight", L"ArrowRight"}, {VK_UP, L"ArrowUp", L"ArrowUp"}, {VK_DOWN, L"ArrowDown", L"ArrowDown"},
            {VK_SPACE, L" ", L"Space"}, {VK_RETURN, L"Enter", L"Enter"}, {VK_ESCAPE, L"Escape", L"Escape"}, {VK_TAB, L"Tab", L"Tab"}, {VK_BACK, L"Backspace", L"Backspace"},
            {VK_LSHIFT, L"Shift", L"ShiftLeft"}, {VK_RSHIFT, L"Shift", L"ShiftRight"}, {VK_LCONTROL, L"Control", L"ControlLeft"}, {VK_RCONTROL, L"Control", L"ControlRight"},
            {VK_LMENU, L"Alt", L"AltLeft"}};
        for (auto& n : names) if (n.vk == vk) { wcscpy_s(key, n.k); wcscpy_s(code, n.c); }
        if (!key[0]) return;
    }
    Tab* t = active_tab();
    if (!t || (down && g_menu_open)) return;
    g_game_down[vk] = down;
    wchar_t b[200];
    swprintf(b, 200, L"{\"type\":\"%s\",\"key\":\"%s\",\"code\":\"%s\",\"windowsVirtualKeyCode\":%d}", down ? L"rawKeyDown" : L"keyUp", key, code, vk);
    cdp(t->v, L"Input.dispatchKeyEvent", b);
}
static void game_keys_up() { for (int vk = 0; vk < 256; vk++) if (g_game_down[vk]) game_key(vk, false); }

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
        const bool changed = d != down[vk];
        down[vk] = d;
        if (!d && g_game_down[vk]) { game_key(vk, false); continue; }
        if (changed && d && g_keys_known && game_keys() && !g_field && !ctrl && vk != VK_HOME && vk != VK_END && vk != VK_F5) {
            if (vk <= VK_F12) use_pad(false);
            if (vk != VK_SHIFT && vk != VK_CONTROL && vk != VK_MENU) game_key(vk, true);
            continue;
        }
        if (!pressed) continue;
        if (vk <= VK_F12) use_pad(false);  // higher codes include VK_GAMEPAD_*
        if (!text && !key_name(vk)) continue;
        if (ctrl) {
            if (vk == 'T' && ks[VK_SHIFT]) on_ui_msg(L"reopen");
            else if (vk == 'C' || vk == 'X') copy_out(vk == 'X');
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
        v->ExecuteScript(L"window.__vb?__vb.ca()+8*(__vb.kb()+1):0", new Cb<ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR>(
            [v](HRESULT hr, LPCWSTR r) -> HRESULT { 
                if (v != g_focus) return S_OK;
                const int n = SUCCEEDED(hr) && r ? _wtoi(r) : 0;
                int end = n / 8 - 1;  // see __vb.kb
                if (Tab* t = active_tab(); end >= 100000) end = t && v == t->v && t->field ? end - 100000 + t->field_end : -1;
                const ULONGLONG now = GetTickCount64();
                g_field = end >= 0;
                set_arrows((n & 7) | (end >= 0 ? 8 : 0));  // 8: a text field has the focus, Luau blocks the game's keys
                if (end >= 0 ? g_kb_open || (g_pad && now < g_kb_may) : g_kb_manual) {
                    Tab* t = active_tab();
                    double z = v == g_menu || !t ? ZOOM : t->zoom;
                    int over = v == g_bar || end < 0 ? 0 : (int)(end * z) + 30 - (PH - KB);  // px of the field under the keyboard
                    bool manual = g_kb_manual; kb_show(true, max(0, min(over, KB))); g_kb_manual = manual;
                } else if (g_kb_open) { if (++g_kb_miss > 2) kb_show(false, 0); else g_arrows_check = now + 120; }  // some sites swap the field for another one
                else if (now < g_kb_may) g_arrows_check = now + 200;
                return S_OK; }));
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

static void session() {  // from start to unload, or to a crash of WebView2
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = inst; wc.lpszClassName = L"vise_browser";
    RegisterClassW(&wc);
    // Off-screen but "visible" so Chromium keeps rendering; never activated, not in the taskbar.
    g_win = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"browser", WS_POPUP, -8000, -8000, W, H + 50 + KB, nullptr, nullptr, inst, nullptr);
    ShowWindow(g_win, SW_SHOWNOACTIVATE);

    std::wstring dir = g_root + L"scripts\\browser\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    for (const wchar_t* pat : {L"frame_*", L"bar_*", L"kb_*"}) {
        WIN32_FIND_DATAW fd; HANDLE fh = FindFirstFileW((dir + pat).c_str(), &fd);
        if (fh != INVALID_HANDLE_VALUE) { do DeleteFileW((dir + fd.cFileName).c_str()); while (FindNextFileW(fh, &fd)); FindClose(fh); }
    }
    CreateDirectoryW(g_data.c_str(), nullptr);
    for (auto* l : {&g_bm, &g_hist, &g_media, &g_perm}) l->clear();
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

    auto opt = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    opt->put_AreBrowserExtensionsEnabled(TRUE);
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, g_data.c_str(), opt.Get(),
        new Cb<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment*>(
            [](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
                if (FAILED(hr) || !env) { logs("browser: WebView2 runtime missing or failed"); return S_OK; }
                g_env = env; env->AddRef();
                create_ui(BAR_HTML, RECT{0, 0, W, BAR_H}, &g_barc, &g_bar, [] {
                    g_barc->put_IsVisible(TRUE);
                    // For all websites (see FULL_JS). From the bar, which stays: a tab takes the permission with it when it closes.
                    g_bar->CallDevToolsProtocolMethod(L"Browser.setPermission", L"{\"permission\":{\"name\":\"fullscreen\",\"allowWithoutGesture\":true},\"setting\":\"granted\"}",
                        new Cb<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler, HRESULT, LPCWSTR>([](HRESULT hr, LPCWSTR) -> HRESULT { if (FAILED(hr)) logs("browser: fullscreen permission failed"); return S_OK; }));
                    for (auto& e : g_perm) if (e.t == L"allow" && e.u.rfind(L"microphone ", 0) == 0) mic_state(e.u.substr(11), true, [] {});
                    create_ui(nullptr, RECT{0, BAR, W, H}, &g_menuc, &g_menu, [] {
                        create_ui(KB_HTML, RECT{0, H + 50, W, H + 50 + KB}, &g_kbc, &g_kb, [] { g_kbc->put_IsVisible(TRUE); });
                        auto old = std::make_shared<std::vector<Entry>>();
                        load_list(L"tabs.tsv", *old);
                        if (old->empty() || (*old)[0].u != L"tab") *old = {{L"tab", L"0"}};
                        load_ubo([old] { restore_tabs(old, 1); logs("browser: webview ready"); });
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
        if (!msg.hwnd && msg.message == WM_CAM_FRAME) { send_picture(); eye_picture(); continue; }
        if (!msg.hwnd && msg.message == WM_REC_ON) { if (g_rec.w.running()) send_rec(true); continue; }
        if (!msg.hwnd && msg.message == WM_REC_DONE) { rec_done(); continue; }
        if (!msg.hwnd && msg.message == WM_CAM_SOUND) { send_sound(); continue; }
        if (msg.message == WM_TIMER && msg.hwnd == g_win) {
            FILETIME now = stamp(ipc);
            if (CompareFileTime(&now, &last) != 0) { if (read_ipc(ipc, false)) last = now; }
            media_tick();
            tab_sound();
            close_byes();
            if (g_ubo_done || (g_ubo_then && GetTickCount64() - g_ubo_at > 8000)) {
                if (!g_ubo_done) logs("browser: ad filters did not answer");
                auto then = std::move(g_ubo_then); g_ubo_then = nullptr; g_ubo_done = false; release(g_uboc, g_ubov); if (then) then();
            }
            if (static ULONGLONG at; GetTickCount64() - at > 1000) { at = GetTickCount64(); save_tabs(); }
            DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            const bool front = g_on && pid == GetCurrentProcessId();
            g_mouse.listen(front); g_mouse.hold(front, setting(L"look", L"on") == L"on" && !g_aim);
            if (const bool show = front && g_aim && g_look; show != g_filter.w.running()) {
                if (!show) g_filter.stop(); else if (HWND w = game_window(g_win)) g_filter.start(w, logs);
            }
            if (int h = front ? 0 : Mouse::hid.exchange(0)) logs(("browser: kept V from the game (" + std::to_string(h) + ")").c_str());  // see mouse.h
            if (int x = g_mouse.x.exchange(0), y = g_mouse.y.exchange(0), w = g_mouse.wheel.exchange(0); front && (x || y || w))
                emit("browser_mouse", ("{\"x\":" + std::to_string(x) + ",\"y\":" + std::to_string(y) + ",\"wheel\":" + std::to_string(w) + "}").c_str());
            if (front) poll_typing();
            else { g_rep.stop(); g_keys_known = false; game_keys_up(); }  // phone closed or another window in front
            if (g_on) {
                capture_strip(g_barpic, g_bar);
                if (g_kb_open) capture_strip(g_kbpic, g_kb);
                capture_page();  // ponytail: JPEG files at up to ~24 fps; a shared GPU texture if it must be video-smooth
            }
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_restored = false;
    g_filter.stop(); g_mouse.listen(false); g_mouse.hold(false, false); g_eye = false; eye_update(); g_camera.stop(); g_sound.stop();
    for (Tab* t : g_tabs) { page_gone(t, nullptr, false); release(t->c, t->v); delete t; }
    g_tabs.clear();
    g_active = 0; g_menu_open = g_sub = g_picking = false; g_focus = g_last_view = g_pick.v = nullptr;
    g_cap_page = g_barpic.cap = g_kbpic.cap = 0; g_barpic.done = g_kbpic.done = 0; g_kb_open = false; g_kb_layout = nullptr; g_last_hash = 0;
    release(g_menuc, g_menu);
    release(g_kbc, g_kb);
    release(g_barc, g_bar);
    release(g_uboc, g_ubov); g_ubo_then = nullptr; g_ubo_done = false;
    if (g_ubo) { g_ubo->Release(); g_ubo = nullptr; }
    if (g_env) { g_env->Release(); g_env = nullptr; }
    DestroyWindow(g_win); g_win = nullptr;
    UnregisterClassW(L"vise_browser", inst);
}

static DWORD WINAPI ui_thread(void*) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    do { g_again = false; Sleep(g_rest); g_rest = 0; session(); } while (g_again);  // g_rest: holding on to a WebView2 engine keeps it alive
    CoUninitialize();
    return 0;
}

// The press on a phone tile (see phone_tile.h), on the game's script thread
typedef uint64_t (*read_fn)(void* queue, uint32_t channel, uint32_t* out);
static read_fn g_read; static PhoneTile g_tile;
static uint64_t on_read(void* queue, uint32_t channel, uint32_t* out) {
    uint64_t r = g_read(queue, channel, out);
    if (channel == 0xC44A10D7 && (r & 1) && out)
        if (uint32_t id = g_tile.event(out, GetTickCount64())) emit("phone_tile", ("{\"id\":" + std::to_string(id) + "}").c_str());
    return r;
}
static void hook_tile(const vise_host_api_v1* host) {
    // VISE 1.2 no longer loses presses (its fix 60b3893), and LMB checks the game's code while it starts, so leave that alone there.
    if (host->abi_minor >= 11) { logs("browser: phone tile presses: left to VISE"); return; }
    struct Hook { uint32_t size, flags; uint64_t rva; void* detour; void** original; const uint8_t* expected; uint32_t expected_len, reserved; };
    typedef vise_status (*reg_fn)(void*, const Hook*, uint64_t*);
    const size_t REGISTER = 0xD8;  // ABI 1.6
    static const uint8_t CODE[] = {0x41,0x56,0x56,0x57,0x53,0x48,0x83,0xec,0x28,0x48,0x8d,0x71,0x08,0x49,0x89,0xce};
    reg_fn reg = host->size >= REGISTER + sizeof(void*) ? *(reg_fn*)((char*)host + REGISTER) : nullptr;
    const Hook h{sizeof h, 0, 0x4035E90, (void*)on_read, (void**)&g_read, CODE, sizeof CODE, 0}; uint64_t id = 0;
    vise_status st = reg ? reg(host->ctx, &h, &id) : -1;
    logs(("browser: phone tile presses: " + (st ? "not read here (" + std::to_string(st) + "), fine if another mod does" : std::string("read from the game"))).c_str());
}

extern "C" __declspec(dllexport) vise_status vise_plugin_init(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    if (!host || !info) return 1;
    if (host->abi_major != 1) return 2;
    if (g_host) return 4;
    info->size = sizeof *info; info->abi_major = 1; info->abi_minor = 1;
    info->name = {"browser", 7}; info->version = {VERSION, sizeof VERSION - 1}; info->author = {"claude", 6};
    g_host = host;
    wchar_t p[MAX_PATH];
    HMODULE core = GetModuleHandleW(L"vise_core.dll");
    GetModuleFileNameW(core ? core : nullptr, p, MAX_PATH);
    g_root = p; g_root.resize(g_root.find_last_of(L'\\') + 1);
    g_data = g_root + L"browser_data\\";
    hook_tile(host);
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
