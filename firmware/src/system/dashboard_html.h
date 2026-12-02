#pragma once

// The Configuration Mode dashboard (web_gateway.cpp serves it at /): one page, three tabs
// (Setup, Tools, Device), laid out for a phone first. It only talks to the JSON API
// (/api/status, /api/settings, /api/info, the tool endpoints), so the page can change without
// touching the firmware's behavior. tools/dashboard_preview.py serves it on a PC with a
// fake API for quick layout work. Avoid two question marks in a row anywhere in it (trigraph).
static const char kDashboardHtml[] = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Cereb</title>
<style>
:root{--bg:#f4f5f7;--card:#fff;--text:#1b1f24;--muted:#5f6b7a;--line:#d8dde3;--accent:#1a73e8;
--accent-text:#fff;--ok:#1e8e3e;--bad:#d93025;--warn-bg:#fff4d6;--warn:#7a5600;--seg:#e8ebef}
@media (prefers-color-scheme:dark){:root{--bg:#12151a;--card:#1b2028;--text:#e6e9ef;--muted:#9aa4b2;
--line:#2c333d;--accent:#8ab4f8;--accent-text:#0b1220;--ok:#81c995;--bad:#f28b82;--warn-bg:#3a3020;
--warn:#fdd663;--seg:#262c36}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--text);font:16px/1.4 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
header{position:sticky;top:0;z-index:2;background:var(--bg);border-bottom:1px solid var(--line)}
.bar{max-width:600px;margin:0 auto;padding:12px 16px 0;display:flex;align-items:center;gap:8px}
.bar h1{font-size:18px;margin:0;flex:1;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.bar small{color:var(--muted);font-weight:400}
.dot{width:10px;height:10px;border-radius:50%;background:var(--muted);flex:none}
.dot.live{background:var(--ok)}
nav{max-width:600px;margin:0 auto;display:flex;padding:0 8px}
nav a{flex:1;text-align:center;padding:12px 4px;color:var(--muted);text-decoration:none;
border-bottom:3px solid transparent;font-weight:600}
nav a.on{color:var(--accent);border-color:var(--accent)}
main{max-width:600px;margin:0 auto;padding:12px 16px 96px}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:14px 16px;margin-bottom:12px}
.card h2{font-size:15px;margin:0 0 10px;color:var(--muted);font-weight:600;text-transform:uppercase;letter-spacing:.04em}
label.f{display:block;font-weight:600;margin:20px 0 6px}
.card>label.f:first-child{margin-top:0}
select,input[type=number],input[type=text],input[type=password]{width:100%;min-height:44px;font:inherit;color:var(--text);background:var(--card);
border:1px solid var(--line);border-radius:8px;padding:8px 10px}
.seg{display:flex;flex-wrap:wrap;gap:4px;background:var(--seg);border-radius:10px;padding:4px}
.seg button{flex:1 1 0;min-width:72px;min-height:40px;border:0;border-radius:8px;background:none;
color:var(--text);font:inherit;font-size:15px;cursor:pointer}
.seg button.on{background:var(--card);color:var(--accent);font-weight:600;box-shadow:0 1px 2px rgba(0,0,0,.2)}
.hint{color:var(--muted);font-size:14px;margin-top:6px}
.btn{min-height:44px;padding:0 18px;border-radius:8px;border:1px solid var(--line);background:var(--card);
color:var(--text);font:inherit;font-weight:600;cursor:pointer}
.btn.primary{background:var(--accent);border-color:var(--accent);color:var(--accent-text)}
.btn:disabled{opacity:.45;cursor:default}
.row{display:flex;flex-wrap:wrap;gap:8px;margin-top:10px}
details{margin-top:14px;border-top:1px solid var(--line);padding-top:10px}
summary{cursor:pointer;font-weight:600;min-height:32px;list-style-position:inside}
summary span{color:var(--muted);font-weight:400}
.banner{background:var(--warn-bg);color:var(--warn);border-radius:10px;padding:10px 12px;margin-bottom:12px;font-size:15px}
.savebar{position:fixed;left:0;right:0;bottom:0;background:var(--bg);border-top:1px solid var(--line)}
.savebar div{max-width:600px;margin:0 auto;padding:10px 16px;display:flex;align-items:center;gap:12px}
.savebar .btn{flex:none}
.savebar span{color:var(--muted);font-size:14px}
.out{margin-top:10px;font-size:14px;overflow-x:auto}
table{border-collapse:collapse;width:100%;font-size:14px}
th,td{text-align:left;padding:6px 8px;border-bottom:1px solid var(--line);vertical-align:top}
.tight th,.tight td{padding:6px 4px}
th{color:var(--muted);font-weight:600}
dl{display:grid;grid-template-columns:auto 1fr;gap:6px 14px;margin:0;font-size:15px}
dt{color:var(--muted)}dd{margin:0;word-break:break-word}
.pass{color:var(--ok);font-weight:700}.fail{color:var(--bad);font-weight:700}
input[type=file]{width:100%;font:inherit;font-size:14px}
.hide{display:none!important}
.row.fill{flex-wrap:nowrap}.row.fill .btn{flex:1 1 0;min-width:0;padding:0 6px}
.btn.sm{min-height:36px;padding:0 12px;font-size:14px}
input[type=range]{width:100%;min-height:44px;accent-color:var(--accent)}
canvas{display:block;width:100%;height:96px;margin-top:12px}
.key{font-weight:700}
</style></head><body>
<header><div class="bar"><h1 id="title">Cereb</h1><span class="dot" id="dot" title="board answering"></span></div>
<nav><a href="#setup" id="t-setup">Setup</a><a href="#tools" id="t-tools">Tools</a><a href="#device" id="t-device">Device</a></nav></header>
<main>
<div class="banner hide" id="btnsel"></div>

<section id="p-setup">
<div class="card">
<label class="f">Role</label>
<div class="seg" id="devrole" data-opts="NODE:Node|HUB:Hub"></div>
<div class="hint" id="rolehint"></div>

<div id="nodefields">
<label class="f">Mode</label>
<div class="seg" id="nodemode" data-opts="WIRED:Wired|WIRELESS:Wireless|PAIRED:Paired"></div>
<div class="hint" id="modehint"></div>

<div id="rolefields"><label class="f">Arm role</label>
<div class="seg" id="role" data-opts="AUTO:Auto|LEADER:Leader|FOLLOWER:Follower"></div>
<div class="hint" id="rolenote"></div></div>

<div id="typefields"><label class="f" for="devtype">Robot</label>
<select id="devtype"><option value="OTHER">Other (any servos)</option><option value="SO101_ARM">SO-101 arm</option>
<option value="LEAP_HAND">LEAP Hand</option><option value="MOCK">Mock (no motors, for testing)</option></select>
<div class="hint" id="typehint"></div></div>


<div id="busfields"><label class="f" for="motorbus">Motor bus</label>
<select id="motorbus"><option value="TTL">TTL (Feetech, Dynamixel)</option>
<option value="RS485">RS-485 (Dynamixel -R)</option><option value="CAN">CAN</option></select></div>

<div id="canfields"><label class="f" for="canrate">CAN bit rate</label>
<select id="canrate"><option value="1000000">1 Mbit/s</option><option value="800000">800 kbit/s</option>
<option value="500000">500 kbit/s</option><option value="250000">250 kbit/s</option>
<option value="125000">125 kbit/s</option><option value="100000">100 kbit/s</option></select></div>

<div id="baudfields"><label class="f" for="baudrate">Baud rate</label>
<select id="baudrate"><option value="1000000">1,000,000 (SO-101)</option><option value="4000000">4,000,000 (LEAP Hand)</option>
<option value="57600">57,600 (Dynamixel default)</option><option value="115200">115,200</option>
<option value="2000000">2,000,000</option><option value="3000000">3,000,000</option><option value="9600">9,600</option></select></div>
</div>

<div id="hubfields">
<label class="f">Hub mode</label>
<div class="seg" id="hubmode" data-opts="BRIDGE:Bridge|MONITOR:Monitor|DONGLE:Dongle|HOTSPOT:Hotspot"></div>
<div class="hint" id="hubhint"></div>
<div id="dongfields"><label class="f" for="dongssid">Network to join</label>
<input id="dongssid" type="text" maxlength="32" autocomplete="off" autocapitalize="none" spellcheck="false">
<label class="f" for="dongpass">Password</label>
<input id="dongpass" type="password" maxlength="63" autocomplete="new-password">
<div id="dongbandfields"><label class="f">Band</label>
<div class="seg" id="dongband" data-opts="AUTO:Auto|2G:2.4 GHz|5G:5 GHz"></div></div></div>
<div id="hotfields"><label class="f" for="hotssid">Hotspot name</label>
<input id="hotssid" type="text" maxlength="32" autocomplete="off" autocapitalize="none" spellcheck="false" placeholder="Cereb-net-XXXX">
<label class="f" for="hotpass">Password</label>
<input id="hotpass" type="password" maxlength="63" autocomplete="new-password">
<div class="hint">Empty: an open network. Otherwise 8-63 characters. Band and channel: Radio below.</div></div>
<div class="hint" id="wifihint">On the PC: <b>sudo cereb-usb-wifi</b> (docs/guides/usb-wifi.md).</div>
</div>

<details id="radio"><summary>Radio <span id="radiosum"></span></summary>
<div id="groupfields"><label class="f" for="group">Group</label>
<input id="group" type="number" min="0" max="255" inputmode="numeric">
<div class="hint">Boards only talk to boards of the same group (0-255).</div></div>
<div id="bandfields"><label class="f">WiFi band</label>
<div class="seg" id="band" data-opts="2G:2.4 GHz|5G:5 GHz"></div>
<div class="hint">5 GHz only if every board in the network is a C5 set to 5 GHz.</div></div>
<div id="channelfields"><label class="f" for="channel">Channel</label><select id="channel"></select>
<div class="hint">Auto picks the quietest channel at boot.</div></div>
<div class="hint" id="channelnote">The channel comes from the Hub or Leader.</div>
</details>
</div>
</section>

<section id="p-tools">
<div class="card" id="ledfields"><h2>Identify</h2>
<div class="hint">Drive this board's LED to find it.</div>
<div class="row fill"><button class="btn" onclick="setLed('fast')">Blink</button>
<button class="btn" onclick="setLed('on')">On</button><button class="btn" onclick="setLed('off')">Off</button>
<button class="btn" onclick="setLed('default')">Normal</button></div></div>
<div class="card" id="ttlscan"><h2>Find servos</h2>
<div class="hint">Pings every ID at the usual baud rates. Read only, about 4 s.</div>
<div class="row"><button class="btn" id="scanbtn" onclick="scanBus()">Scan bus</button></div>
<div class="out" id="scanout"></div></div>

<div class="card hide" id="srvcard"><h2 id="srvtitle">Servo</h2>
<div class="hint">Torque starts off: turn the joint by hand and watch. With torque on, the slider
moves it. If this page stops for 1.5 s, the servo stops and holds where it is.</div>
<dl id="srvread" style="margin-top:12px"></dl>
<canvas id="srvplot"></canvas>
<div class="hint"><span class="key" style="color:var(--accent)">&#9473;</span> position
<span class="key" style="color:var(--warn)">&#9473;</span> <span id="srvloadkey">load</span>, last 10 s</div>
<label class="f" for="srvgoal">Goal <span id="srvgoalv" class="hint"></span></label>
<input type="range" id="srvgoal" disabled>
<div class="row"><button class="btn primary" id="srvtq" onclick="srvTorque()">Torque on</button>
<button class="btn" onclick="srvClose()">Close</button></div>
<label class="f" for="srvspeed">Speed limit</label>
<select id="srvspeed"><option value="10">10&deg;/s</option><option value="30" selected>30&deg;/s</option>
<option value="90">90&deg;/s</option><option value="0">Full speed</option></select>
<div id="srvtlfields"><label class="f" for="srvtl">Torque limit</label>
<select id="srvtl"><option value="10">10%</option><option value="30" selected>30%</option>
<option value="50">50%</option><option value="100">100%</option></select></div>
<div class="out" id="srvmsg"></div></div>

<div class="card hide" id="actcard"><h2>Actions</h2>
<div class="hint">Built-in programs for the Robot picked on Setup. They move it: clear the space around it first.
If this page stops for 1.5 s, a run stops and holds.</div>
<label class="f" for="actsel">Action</label><select id="actsel"></select>
<div class="hint" id="actnone"></div>
<div id="actgeneric"><div class="row fill"><button class="btn primary" id="actstart" onclick="actDo({start:V('actsel'),arm:V('devtype')})">Start</button>
<button class="btn" id="actstop" onclick="actDo({stop:true})">Stop</button>
<button class="btn" id="actrelax" onclick="actDo({relax:true})">Relax</button>
<button class="btn" id="actcheck" onclick="actDo({check:true})">Check</button></div>
<dl id="actread" style="margin-top:12px"></dl>
<div class="out" id="actmsg"></div></div>
<div id="teachpanel" class="hide">
<div class="hint"><b>Record</b>: torque goes off; move the arm by hand, up to 30 s. <b>Play</b>: the arm
moves gently to the first pose, then repeats the motion and holds the last pose. Recordings stay
on the board. On a leader arm, playback is slow and weak.</div>
<label class="f" for="tslot">Recording</label><select id="tslot"></select>
<div class="row fill"><button class="btn primary" id="trec" onclick="teachDo({record:true})">Record</button>
<button class="btn" id="tstop" onclick="teachDo({stop:true})">Stop</button></div>
<div class="row fill"><button class="btn" id="tplay" onclick="teachDo({play:true})">Play</button>
<button class="btn" id="tloop" onclick="teachDo({play:true,loop:true})">Loop</button>
<button class="btn" id="trelax" onclick="teachDo({relax:true})">Relax</button></div>
<div class="row fill"><button class="btn" id="tdown" onclick="teachDown()">Download</button>
<button class="btn" id="tup" onclick="$('tfile').click()">Upload</button>
<button class="btn" id="tdel" onclick="teachDo({delete:true})">Delete</button></div>
<input type="file" id="tfile" accept=".csv,text/csv" class="hide">
<dl id="tread" style="margin-top:12px"></dl>
<div class="out" id="tmsg"></div></div></div>

<div class="card" id="rs485scan"><h2>RS-485 self-test</h2>
<div class="hint">Loopback on this board, 57,600 to 4M baud. Nothing needs to be connected.</div>
<div class="row"><button class="btn" onclick="rs485Test(this)">Run self-test</button></div>
<div class="out" id="rs485out"></div></div>

<div class="card" id="canscan"><h2>CAN</h2>
<div class="hint"><b>Listen</b>: receive only, every bit rate, safe on a live bus.<br>
<b>Self-test</b>: sends frames; run it with the CAN port free or on an idle bus.</div>
<div class="row fill"><button class="btn" onclick="canTool('/api/can_listen',this)">Listen</button>
<button class="btn" onclick="canTool('/api/can_selftest',this)">Self-test</button>
<button class="btn" onclick="pipOpen()">Watch PiPER</button></div>
<div class="out" id="canout"></div></div>

<div class="card hide" id="pipcard"><h2>AgileX PiPER</h2>
<div class="hint">Receive only: nothing is sent to the arm, so it can't move, enable or disable it.
Values more than a second old are greyed.</div>
<dl id="pipread" style="margin-top:12px"></dl>
<div class="out" id="piptab"></div>
<div class="row"><button class="btn" onclick="pipClose()">Close</button></div>
<div class="out" id="pipmsg"></div></div>

<div class="card hide" id="notools"><div class="hint">No tools for this board.</div></div>
</section>

<section id="p-device">
<div class="card"><h2>This board</h2><dl id="info"><dt>Loading</dt><dd></dd></dl></div>
<div class="card"><h2>Diagnostics</h2>
<div class="hint">A report to send in when something goes wrong: versions, settings (no passwords), resets, recent events and the board's log, including the end of the last run that crashed.</div>
<div class="row"><button class="btn primary" id="diagbtn" onclick="diagDownload()">Download diagnostics</button>
<button class="btn" onclick="diagCore()">Crash dump</button>
<button class="btn" id="diagclr" onclick="diagClear()">Clear</button></div>
<div class="out" id="diagmsg"></div></div>
<div class="card"><h2>Firmware update</h2>
<div class="hint">Pick the firmware.bin built for this board.</div>
<div class="row"><input type="file" id="fwfile" accept=".bin" onchange="checkImage()"></div>
<div class="out" id="fwinfo"></div>
<div class="row"><button class="btn primary" id="fwbtn" onclick="upload()" disabled>Upload &amp; reboot</button></div>
<div class="out" id="fwmsg"></div>
<div class="hint">A new image runs on trial: if it doesn't keep running for 15 s, the board goes back to this one.</div></div>
</section>
</main>

<div class="savebar" id="savebar"><div><button class="btn primary" id="savebtn" onclick="save()" disabled>Save &amp; reboot</button>
<span id="savemsg">No changes</span></div></div>

<script>
const $=id=>document.getElementById(id);
const show=(id,on)=>$(id).classList.toggle('hide',!on);
let INFO=null,IMG=null,SCAN=null,SAVED='',CONFIGURED=true,LASTBTN='',LASTOK=0,ROLE='',MAC='',SRV=null,PIP=false;

// Segmented buttons: data-opts="VALUE:Label|...", value kept in data-v.
function V(id){const e=$(id);return e.classList.contains('seg')?e.dataset.v:e.value;}
function setV(id,v){const e=$(id);if(!e.classList.contains('seg')){e.value=v;return;}
e.dataset.v=v;for(const b of e.children)b.classList.toggle('on',b.dataset.v===v);}
for(const e of document.querySelectorAll('.seg')){
for(const o of e.dataset.opts.split('|')){const[v,l]=o.split(':');const b=document.createElement('button');
b.type='button';b.dataset.v=v;b.textContent=l;b.onclick=()=>{setV(e.id,v);changed(e.id);};e.appendChild(b);}}
for(const id of ['devtype','motorbus','canrate','baudrate','group','channel','dongssid','dongpass','hotssid','hotpass'])
$(id).addEventListener('input',()=>changed(id));

const MODEHINT={WIRED:'USB passthrough to the motor bus. No Hub.',
WIRELESS:'Motor bus over the radio, through a Hub in Bridge mode.',
PAIRED:'Leader drives follower directly. No Hub or PC.'};
const HUBHINT={BRIDGE:'Connects wireless nodes to the PC.',MONITOR:'Listens to a paired leader and follower.',
DONGLE:'The PC\'s WiFi: joins a network (2.4 or 5 GHz on a C5).',
HOTSPOT:'Runs a WiFi network for other devices, routed to the PC.'};

function changed(id){const paired=V('nodemode')==='PAIRED';
// Paired drives the robot itself: picking one sets its bus and baud rate. Wired and wireless
// relay any servos, so there the robot is only a name and the Baud rate field stays as it is.
if(id==='devtype'&&paired){const t=V('devtype');
if(t==='SO101_ARM'||t==='LEAP_HAND')setV('motorbus','TTL');
if(t==='SO101_ARM')setV('baudrate','1000000');else if(t==='LEAP_HAND')setV('baudrate','4000000');}
// Mock is for paired mode only; paired runs only known arms (the SO-101 so far).
if(id==='nodemode'){const t=V('devtype');
if(!paired&&t==='MOCK')setV('devtype','OTHER');
if(paired&&t==='OTHER'){setV('devtype','SO101_ARM');setV('motorbus','TTL');setV('baudrate','1000000');}}
if(id==='band')fillChannels();
refresh();}

function fillChannels(v){const s=$('channel');const keep=v===undefined?s.value:String(v);
const list=V('band')==='5G'?[36,40,44,48]:[1,2,3,4,5,6,7,8,9,10,11];
s.innerHTML='<option value="0">Auto</option>'+list.map(c=>'<option value="'+c+'">'+c+'</option>').join('');
s.value=list.includes(parseInt(keep,10))?keep:'0';}

// Which fields each mode uses (docs/guides/configuring.md).
function refresh(){
const hub=V('devrole')==='HUB',m=V('nodemode'),bus=V('motorbus'),can=bus==='CAN';
$('rolehint').textContent=hub?'Plugged into the PC.':'On an arm or hand.';
show('nodefields',!hub);show('hubfields',hub);
$('modehint').textContent=MODEHINT[m]||'';$('hubhint').textContent=HUBHINT[V('hubmode')]||'';
show('typefields',!can);
for(const o of $('devtype').options){const off=(o.value==='MOCK'&&m!=='PAIRED')||(o.value==='OTHER'&&m==='PAIRED');o.hidden=off;o.disabled=off;}
$('typehint').textContent=m==='PAIRED'?'Paired supports the SO-101 arm so far.'
:'Any robot on this bus works. Picking one names it in the node list and offers its Actions (Tools).';
show('rolefields',m==='PAIRED'||(m==='WIRELESS'&&!can));
$('rolenote').textContent=m==='WIRELESS'?'Only names the PC link (/tmp/cereb/leader-XXXX).':'';
show('canfields',can);show('baudfields',!can);
const hm=V('hubmode'),wifi=hub&&(hm==='DONGLE'||hm==='HOTSPOT');
show('dongfields',hub&&hm==='DONGLE');show('hotfields',hub&&hm==='HOTSPOT');show('wifihint',wifi);
show('dongbandfields',!!(INFO&&INFO.has_5g));
// The dongle takes its network's channel; the hotspot uses band and channel but no group.
const radio=hub?hm!=='DONGLE':(m==='PAIRED'||m==='WIRELESS');show('radio',radio);
show('groupfields',!(hub&&hm==='HOTSPOT'));
const owner=hub||(m==='PAIRED'&&V('role')==='LEADER');
show('channelfields',owner);show('channelnote',!owner);
show('bandfields',!!(INFO&&INFO.has_5g));
const ch=V('channel');
$('radiosum').textContent=[hub&&hm==='HOTSPOT'?'':'group '+(V('group')||0),
INFO&&INFO.has_5g?(V('band')==='5G'?'5':'2.4')+' GHz':'',owner?(ch==='0'?'auto channel':'channel '+ch):''].filter(x=>x).join(', ');
// Tools: bus tools for nodes, by the motor bus picked here; Identify on boards with an LED.
show('ttlscan',!hub&&!can);show('actcard',!hub&&!can);if(!hub&&!can){actInit();actFill();}show('rs485scan',!hub&&bus==='RS485');show('canscan',!hub&&can);
if(PIP&&(hub||!can))pipClose();
show('ledfields',!!(INFO&&INFO.has_led));
show('notools',hub&&!(INFO&&INFO.has_led));
// Nothing changed: Reboot (into Run Mode). A board never saved needs Save even unchanged.
const now=JSON.stringify(form());const dirty=SAVED!==''&&now!==SAVED;
$('savebtn').disabled=SAVED==='';$('savebtn').textContent=dirty||!CONFIGURED?'Save & reboot':'Reboot';
if(!$('savemsg').dataset.busy)$('savemsg').textContent=SAVED===''?'Loading settings...':dirty?'Unsaved changes'
:!CONFIGURED?'Not saved yet':'No changes';}

function form(){return{device_role:V('devrole'),device_type:V('devtype'),baud_rate:parseInt(V('baudrate'),10),
motor_bus:V('motorbus'),can_bitrate:parseInt(V('canrate'),10),node_mode:V('nodemode'),role_pinned:V('role'),
hub_mode:V('hubmode'),
group:Math.min(255,Math.max(0,parseInt(V('group'),10)||0)),channel:parseInt(V('channel'),10)||0,wifi_band:V('band'),
dongle_ssid:V('dongssid'),dongle_band:V('dongband'),hotspot_ssid:V('hotssid'),
...(V('dongpass')?{dongle_pass:V('dongpass')}:{}),...(V('hotpass')?{hotspot_pass:V('hotpass')}:{})};}

async function loadSettings(){const j=await(await fetch('/api/settings')).json();
setV('devrole',j.device_role);setV('devtype',j.device_type);setV('baudrate',String(j.baud_rate));
setV('motorbus',j.motor_bus);setV('canrate',String(j.can_bitrate));setV('nodemode',j.node_mode);
setV('role',j.role_pinned);setV('hubmode',j.hub_mode);setV('group',j.group);setV('band',j.wifi_band||'2G');
setV('dongssid',j.dongle_ssid||'');setV('dongpass','');setV('dongband',j.dongle_band||'AUTO');
setV('hotssid',j.hotspot_ssid||'');setV('hotpass','');
$('dongpass').placeholder=j.dongle_pass_set?'Saved (leave empty to keep it)':'None (open network)';
$('hotpass').placeholder=j.hotspot_pass_set?'Saved (leave empty to keep it)':'None (open network)';
fillChannels(j.channel||0);
SAVED=JSON.stringify(form());CONFIGURED=j.configured!==false;ROLE=j.device_role;title();refresh();}

// The header names the board as saved, not as the form is being edited.
function title(){$('title').innerHTML='Cereb <small>'+(ROLE==='HUB'?'Hub':ROLE?'Node':'')+' '+MAC+'</small>';}
async function save(){if(SRV&&SRV.last&&SRV.last.torque&&!confirm('Servo '+SRV.s.id
+' is holding: saving turns its torque off, and a raised joint will drop. Save?'))return;
const m=$('savemsg');m.dataset.busy=1;$('savebtn').disabled=true;
if(CONFIGURED&&JSON.stringify(form())===SAVED){m.textContent='Rebooting...';
try{await fetch('/api/reboot',{method:'POST'});m.textContent='Rebooting into Run Mode...';}
catch(e){m.textContent='Not rebooted: '+e;$('savebtn').disabled=false;}return;}
m.textContent='Saving...';
try{const r=await fetch('/api/settings',{method:'POST',headers:{'Content-Type':'application/json'},
body:JSON.stringify(form())});
if(!r.ok){const e=await r.json().catch(()=>({}));m.textContent='Not saved: '+(e.error||r.status);$('savebtn').disabled=false;return;}
m.textContent='Saved. Rebooting...';}catch(e){m.textContent='Not saved: '+e;$('savebtn').disabled=false;}}

async function loadInfo(){INFO=await(await fetch('/api/info')).json();
const mb=$('motorbus');
for(const o of [...mb.options])if((o.value==='CAN'&&!INFO.has_can)||(o.value==='RS485'&&!INFO.has_rs485))o.remove();
show('busfields',mb.options.length>1);
const rows=[['Firmware',INFO.firmware_version+' (protocol '+INFO.protocol_version+')'],['Built',INFO.build_date],
['Board',INFO.board_name],['Hardware',INFO.hardware_version],
['Chip',INFO.chip_model+' rev '+INFO.chip_revision+', '+INFO.flash_mb+' MB flash'],['MAC',INFO.mac],
['Slot',INFO.running_slot+(INFO.trial?' (new image on trial)':'')],
['Last reset',INFO.reset_reason+', boot '+INFO.boot_count+(INFO.unexpected_resets?', '+INFO.unexpected_resets+' unexpected':'')]];
$('info').innerHTML=rows.map(r=>'<dt>'+r[0]+'</dt><dd>'+r[1]+'</dd>').join('');
refresh();}

async function diagDownload(){const m=$('diagmsg');m.textContent='Collecting...';
try{const r=await fetch('/api/diagnostics');if(!r.ok)throw r.status;const b=await r.blob();
const a=document.createElement('a');a.href=URL.createObjectURL(b);
a.download='cereb-diagnostics-'+(INFO?INFO.board_id:'board')+'-'+(INFO?INFO.mac.replace(/:/g,'').slice(-4):'')+'.json';
document.body.appendChild(a);a.click();a.remove();m.textContent='Saved ('+Math.round(b.size/1024)+' KB). Send this file with a description of what happened.';}
catch(e){m.textContent='Failed: '+e;}}
async function diagCore(){const m=$('diagmsg');m.textContent='Reading...';
try{const r=await fetch('/api/coredump');if(r.status===404){m.textContent='No crash dump saved.';return;}
if(!r.ok)throw r.status;const b=await r.blob();const a=document.createElement('a');a.href=URL.createObjectURL(b);
a.download='cereb-diagnostics-'+(INFO?INFO.board_id:'board')+'-'+(INFO?INFO.mac.replace(/:/g,'').slice(-4):'')+'.core';
document.body.appendChild(a);a.click();a.remove();m.textContent='Saved ('+Math.round(b.size/1024)+' KB). Send it with the report.';}
catch(e){m.textContent='Failed: '+e;}}
let DIAGCLR=0;
async function diagClear(){const b=$('diagclr'),m=$('diagmsg');
if(Date.now()-DIAGCLR>4000){DIAGCLR=Date.now();b.textContent='Tap again to clear';m.textContent='Clears the events, the saved crash log and crash dump, and the counters.';
setTimeout(()=>{b.textContent='Clear';},4000);return;}
DIAGCLR=0;b.textContent='Clear';
try{await fetch('/api/diagnostics/clear',{method:'POST'});m.textContent='Cleared.';loadInfo();}catch(e){m.textContent='Failed: '+e;}}

async function poll(){try{const j=await(await fetch('/api/status')).json();LASTOK=Date.now();
MAC=(j.mac||'').replace(/:/g,'').slice(-4);title();
// BOOT-button selection (configuring.md): mirror it in the form and say how to save it.
const bs=$('btnsel');
if(j.button_mode||j.button_note){bs.classList.remove('hide');
bs.textContent='BOOT button: '+(j.button_note||('selected '+j.button_mode+'. Hold BOOT 2 s to save and start it.'));
if(j.button_mode&&j.button_mode!==LASTBTN){LASTBTN=j.button_mode;
setV(V('devrole')==='HUB'?'hubmode':'nodemode',j.button_mode);refresh();}}
else bs.classList.add('hide');}catch(e){}}
setInterval(()=>$('dot').classList.toggle('live',Date.now()-LASTOK<2500),500);

function tab(){const t=(location.hash||'#setup').slice(1);const p=['setup','tools','device'].includes(t)?t:'setup';
for(const n of ['setup','tools','device']){show('p-'+n,n===p);$('t-'+n).classList.toggle('on',n===p);}
show('savebar',p==='setup');}
window.addEventListener('hashchange',tab);

async function setLed(mode){await fetch('/api/led',{method:'POST',headers:{'Content-Type':'application/json'},
body:JSON.stringify({mode:mode})});}

// 1000000 -> 1M, 57600 -> 57.6k: the scan table has to fit a phone.
function baudShort(b){return b>=1e6&&b%1e5===0?b/1e6+'M':b>=1e3&&b%100===0?b/1e3+'k':String(b);}
async function scanBus(){const b=$('scanbtn'),out=$('scanout');
if(SRV){if(SRV.last&&SRV.last.torque){out.textContent='Servo '+SRV.s.id+' is holding: turn its torque off or close it first.';return;}
SRV=null;show('srvcard',false);}
b.disabled=true;out.textContent='Scanning...';
try{const r=await fetch('/api/scan_bus',{method:'POST',headers:{'Content-Type':'application/json'},
body:JSON.stringify({motor_bus:V('motorbus')})});const j=await r.json();if(!r.ok)throw j.error||r.status;SCAN=j;}
catch(e){out.textContent='Scan failed: '+e;b.disabled=false;return;}
b.disabled=false;const f=SCAN.found;
let h=f.length+' servo'+(f.length===1?'':'s')+' found in '+(SCAN.ms/1000).toFixed(1)+' s';
if(f.length){h+='<table class="tight"><tr><th>ID</th><th>Protocol</th><th>Baud</th><th>Model</th><th>V</th><th></th></tr>';
f.forEach((s,i)=>{h+='<tr><td>'+s.id+'</td><td>'+s.protocol+'</td><td>'+baudShort(s.baud_rate)+'</td><td>'
+(s.model_name||s.model)+'</td><td>'+(s.voltage?s.voltage:'-')+'</td><td><button class="btn sm" onclick="srvOpen('+i
+')">Test</button></td></tr>';});h+='</table>';}
if(SCAN.suggested)h+='<div class="row">Looks like '+SCAN.suggested.device_type+' at '+SCAN.suggested.baud_rate
+' baud.</div><div class="row"><button class="btn" onclick="useScan()">Use these settings</button></div>';
else if(f.length)h+='<div class="hint">Not a known layout; set the robot and baud rate yourself.</div>';
out.innerHTML=h;}
// Test a servo (web_gateway.cpp /api/servo, motor/servo_tool.h): one request about every 150 ms
// carries what changed (torque, goal, limits) and brings back the readings.
function srvOpen(i){const s=SCAN.found[i];
if(SRV&&SRV.s!==s&&SRV.last&&SRV.last.torque){$('srvmsg').textContent='Servo '+SRV.s.id
+' is holding: turn its torque off or close it first.';return;}
const running=!!SRV;SRV={s:s,pend:{},hist:[],drag:false,last:null};
$('srvtitle').textContent='Servo '+s.id+' \u00b7 '+(s.model_name||s.model)+' \u00b7 '+s.baud_rate;
$('srvread').innerHTML='';$('srvmsg').textContent='Opening...';setSel('srvspeed',30);setSel('srvtl',30);
show('srvtlfields',s.protocol==='FEETECH');show('srvcard',true);
$('srvcard').scrollIntoView({behavior:'smooth',block:'start'});if(!running)srvLoop();}
async function srvLoop(){while(SRV){const t0=Date.now(),cur=SRV,p=cur.pend;cur.pend={};
const body=Object.assign({protocol:cur.s.protocol,baud_rate:cur.s.baud_rate,id:cur.s.id,motor_bus:V('motorbus')},p);
let j=null;try{j=await(await fetch('/api/servo',{method:'POST',headers:{'Content-Type':'application/json'},
body:JSON.stringify(body)})).json();}catch(e){}
if(SRV===cur)srvShow(j);
await new Promise(r=>setTimeout(r,Math.max(0,(j&&j.ok?150:1000)-(Date.now()-t0))));}}
function setSel(id,v){const e=$(id);v=String(v);
if(![...e.options].some(o=>o.value===v))e.add(new Option(id==='srvtl'?v+'%':v+'\u00b0/s',v));e.value=v;}
function srvShow(j){const m=$('srvmsg');
if(!j){m.innerHTML='<span class="fail">No answer from the board.</span>';return;}
if(!j.ok){m.innerHTML='<span class="fail">'+j.error+'</span>';return;}
SRV.last=j;const deg=v=>(v*360/j.steps_per_rev).toFixed(1)+'\u00b0';
const rows=[['Position',j.position+' ('+deg(j.position)+')'],['Goal',j.torque?j.goal+' ('+deg(j.goal)+')':'-'],
['Load',j.load_pct===undefined?'-':(j.load_pct>0?'+':'')+j.load_pct.toFixed(1)+'%'],
['Current',j.current_ma===undefined?'-':j.current_ma+' mA'],
['Speed',j.speed_dps+'\u00b0/s'+(j.moving?', moving':'')],
['Supply',j.voltage.toFixed(1)+' V, '+j.temp_c+' \u00b0C'],['Range',j.min+' to '+j.max]];
$('srvread').innerHTML=rows.map(r=>'<dt>'+r[0]+'</dt><dd>'+r[1]+'</dd>').join('');
const g=$('srvgoal');g.min=j.min;g.max=j.max;g.disabled=!j.torque;
if(!SRV.drag&&SRV.pend.goal===undefined)g.value=j.torque?j.goal:j.position;
$('srvgoalv').textContent=g.value+' ('+deg(+g.value)+')';
const b=$('srvtq');b.textContent=j.torque?'Torque off':'Torque on';b.classList.toggle('primary',!j.torque);
if(SRV.pend.speed_dps===undefined)setSel('srvspeed',j.speed_limit_dps);
if(j.torque_limit!==undefined&&SRV.pend.torque_limit===undefined)setSel('srvtl',j.torque_limit);
m.textContent=j.held?'The page was away: stopped, holding at '+j.goal+'.':'';
const now=Date.now();SRV.hist.push([now,j.position,j.load_pct===undefined?j.current_ma:j.load_pct]);
while(SRV.hist.length&&now-SRV.hist[0][0]>10000)SRV.hist.shift();srvPlot();}
// Position over the servo's range; load (or current) around a middle zero line, scaled to the
// largest seen in the window.
function srvPlot(){const c=$('srvplot'),w=c.clientWidth,h=96,dpr=window.devicePixelRatio||1;
c.width=w*dpr;c.height=h*dpr;const x=c.getContext('2d');x.scale(dpr,dpr);
const cs=getComputedStyle(document.documentElement),H=SRV.hist,j=SRV.last,now=Date.now();
const cur=j.load_pct===undefined,lmax=Math.max(cur?100:10,...H.map(p=>Math.abs(p[2])));
$('srvloadkey').textContent=(cur?'current':'load')+' (\u00b1'+Math.round(lmax)+(cur?' mA':'%')+')';
x.strokeStyle=cs.getPropertyValue('--line');x.lineWidth=1;x.beginPath();x.moveTo(0,h/2);x.lineTo(w,h/2);x.stroke();
const line=(col,f)=>{x.strokeStyle=col;x.lineWidth=2;x.beginPath();
H.forEach((p,i)=>{const X=w-(now-p[0])/10000*w,Y=f(p);if(i)x.lineTo(X,Y);else x.moveTo(X,Y);});x.stroke();};
line(cs.getPropertyValue('--accent'),p=>h-4-(p[1]-j.min)/Math.max(1,j.max-j.min)*(h-8));
line(cs.getPropertyValue('--warn'),p=>h/2-p[2]/lmax*(h/2-4));}
function srvTorque(){if(SRV&&SRV.last)SRV.pend.torque=!SRV.last.torque;}
async function srvClose(){if(!SRV)return;
if(SRV.last&&SRV.last.torque&&!confirm('Torque goes off: a raised joint will drop. Close?'))return;
SRV=null;show('srvcard',false);
try{await fetch('/api/servo',{method:'POST',headers:{'Content-Type':'application/json'},body:'{"release":true}'});}catch(e){}}
$('srvgoal').addEventListener('input',e=>{if(!SRV)return;SRV.drag=true;SRV.pend.goal=+e.target.value;
$('srvgoalv').textContent=e.target.value;});
$('srvgoal').addEventListener('change',()=>{if(SRV)SRV.drag=false;});
$('srvspeed').addEventListener('change',e=>{if(SRV)SRV.pend.speed_dps=+e.target.value;});
$('srvtl').addEventListener('change',e=>{if(SRV)SRV.pend.torque_limit=+e.target.value;});

// Actions (web_gateway.cpp /api/action, motor/action_tool.h): while a run goes, the page asks for
// its state twice a second; the board stops the run if it stops asking.
let ACTLIST=null,ACTLOOP=false;
const ACTSTATE={idle:'Idle',ramp:'Opening the hand',crawl:'Crawling',stand:'Standing up',
holding:'Holding the standing pose (torque on)',error:'Stopped'};
async function actReq(b){try{return await(await fetch('/api/action',{method:'POST',headers:{'Content-Type':'application/json'},
body:JSON.stringify(Object.assign({motor_bus:V('motorbus')},b))})).json();}catch(e){return null;}}
async function actInit(){if(ACTLIST)return;ACTLIST=[];const j=await actReq({});actShow(j);if(actRunning(j)&&!ACTLOOP)actLoop();}
// Only the actions for the Robot on Setup (no need to save it first).
function actFill(){if(!ACTLIST||!ACTLIST.length)return;const t=V('devtype'),sel=$('actsel'),cur=sel.value;
const mine=ACTLIST.filter(a=>a.arm===t),o=$('devtype').selectedOptions[0];
sel.innerHTML=mine.map(a=>'<option value="'+a.id+'">'+a.name+'</option>').join('');
if(mine.some(a=>a.id===cur))sel.value=cur;
$('actnone').textContent=mine.length?'':'No actions for '+(o?o.text:t)+'. Pick the Robot on Setup (no need to save).';
show('actsel',mine.length>0);actButtons();actPanel();}
// Teach and replay has its own controls (panel 'teach', /api/teach).
function actPanel(){const a=(ACTLIST||[]).find(x=>x.id===V('actsel'));const teach=!!a&&a.panel==='teach';
show('actgeneric',!teach);show('teachpanel',teach);if(teach)teachInit();}
let ACTLAST=null;
function actButtons(){const run=actRunning(ACTLAST),none=!$('actsel').options.length;
$('actstart').disabled=run||none;$('actstop').disabled=!run;$('actcheck').disabled=run||none;$('actsel').disabled=run;}
const actRunning=j=>!!j&&(j.state==='ramp'||j.state==='crawl'||j.state==='stand');
async function actDo(b){const m=$('actmsg');
if(b.relax&&!confirm('Torque goes off on every motor: a raised finger will drop. Relax?'))return;
m.textContent=b.check?'Reading every motor...':'';const j=await actReq(b);actShow(j);
if(j&&j.ok&&b.check)actCheck(j.motors);
if(actRunning(j)&&!ACTLOOP)actLoop();}
async function actLoop(){ACTLOOP=true;let j;
do{await new Promise(r=>setTimeout(r,500));j=await actReq({});actShow(j);}while(j===null||actRunning(j));
ACTLOOP=false;}
function actShow(j){const m=$('actmsg');
if(!j){m.innerHTML='<span class="fail">No answer from the board.</span>';return;}
ACTLAST=j;if(j.actions&&ACTLIST&&!ACTLIST.length){ACTLIST=j.actions;actFill();}
if(j.action&&[...$('actsel').options].some(o=>o.value===j.action))$('actsel').value=j.action;
const run=actRunning(j);let st=ACTSTATE[j.state]||j.state;
if(j.state==='crawl')st+=', '+j.elapsed_s+' / '+j.duration_s+' s';
$('actread').innerHTML='<dt>State</dt><dd>'+st+'</dd>';
actButtons();
if(j.error)m.innerHTML='<span class="fail">'+j.error+'</span>';}
// Teach and replay (web_gateway.cpp /api/teach, motor/teach_replay.h): asks for the state about
// three times a second while it records or plays; the board stops it if the page goes away.
let TINIT=false,TLOOP=false,TLAST=null;
const TSTATE={idle:'Idle',recording:'Recording',to_start:'Moving to the first pose',playing:'Playing',
holding:'Holding the last pose (torque on)'};
async function teachReq(b){try{return await(await fetch('/api/teach',{method:'POST',headers:{'Content-Type':'application/json'},
body:JSON.stringify(Object.assign({motor_bus:V('motorbus'),slot:+V('tslot')||1},b))})).json();}catch(e){return null;}}
const teachActive=j=>!!j&&(j.state==='recording'||j.state==='to_start'||j.state==='playing');
async function teachInit(){if(TINIT)return;TINIT=true;const j=await teachReq({});teachShow(j);if(teachActive(j)&&!TLOOP)teachLoop();}
async function teachDo(b){const sl=+V('tslot'),has=TLAST&&TLAST.slots&&TLAST.slots[sl-1]!==null;
const held=TLAST&&TLAST.state==='holding';
if(b.record&&(has||held)&&!confirm((has?'Recording '+sl+' is replaced. ':'')+(held?'Torque goes off: a raised arm drops. ':'')+'Record?'))return;
if(b.relax&&!confirm('Torque goes off on every joint: a raised arm drops. Relax?'))return;
if(b.delete&&!confirm('Delete recording '+sl+'?'))return;
$('tmsg').textContent='';const j=await teachReq(b);teachShow(j);if(teachActive(j)&&!TLOOP)teachLoop();}
async function teachLoop(){TLOOP=true;let j;
do{await new Promise(r=>setTimeout(r,300));j=await teachReq({});teachShow(j);}while(j===null||teachActive(j));
TLOOP=false;}
function teachShow(j){const m=$('tmsg');
if(!j){m.innerHTML='<span class="fail">No answer from the board.</span>';return;}
if(j.slots){TLAST=j;const sel=$('tslot'),cur=sel.value||String(j.slot||1);
sel.innerHTML=j.slots.map((d,i)=>'<option value="'+(i+1)+'">Recording '+(i+1)+' \u00b7 '
+(d===null?(j.state==='recording'&&j.slot===i+1?'recording...':'empty'):d.toFixed(1)+' s')+'</option>').join('');
sel.value=teachActive(j)?String(j.slot):cur;}
let st=TSTATE[j.state]||j.state;
if(j.state==='recording')st+=', '+j.elapsed_s.toFixed(1)+' / '+j.max_s+' s';
if(j.state==='playing')st+=', '+j.elapsed_s.toFixed(1)+' / '+j.duration_s.toFixed(1)+' s'+(j.loop?', looping':'');
$('tread').innerHTML='<dt>State</dt><dd>'+st+'</dd>';
const run=teachActive(j),sl=+$('tslot').value,empty=!j.slots||j.slots[sl-1]===null;
$('trec').disabled=run;$('tstop').disabled=!run;$('tplay').disabled=run||empty;$('tloop').disabled=run||empty;
$('tdown').disabled=run||empty;$('tup').disabled=run;$('tdel').disabled=run||empty;$('tslot').disabled=run;
if(!j.ok&&j.error)m.innerHTML='<span class="fail">'+j.error+'</span>';
else if(j.error)m.innerHTML='<span class="fail">'+j.error+'</span>';}
function teachDown(){const a=document.createElement('a');a.href='/api/teach/csv?slot='+V('tslot');
a.download='cereb-teach-'+V('tslot')+'.csv';document.body.appendChild(a);a.click();a.remove();}
$('tfile').addEventListener('change',async e=>{const f=e.target.files[0];e.target.value='';if(!f)return;
const sl=V('tslot'),m=$('tmsg');if(TLAST&&TLAST.slots[sl-1]!==null&&!confirm('Recording '+sl+' is replaced. Upload?'))return;
m.textContent='Uploading...';const fd=new FormData();fd.append('file',f);
let j=null;try{j=await(await fetch('/api/teach/csv?slot='+sl,{method:'POST',body:fd})).json();}catch(x){}
m.innerHTML=!j?'<span class="fail">No answer from the board.</span>':j.ok?'Uploaded to recording '+sl+'.':'<span class="fail">'+j.error+'</span>';
teachShow(await teachReq({}));});
$('tslot').addEventListener('change',()=>{if(TLAST)teachShow(TLAST);});
$('actsel').addEventListener('change',actPanel);
function actCheck(ms){const bad=ms.filter(x=>!x.ok).map(x=>x.id),err=ms.filter(x=>x.hw_error);
let h=(bad.length?'<span class="fail">No answer from motor'+(bad.length>1?'s ':' ')+bad.join(', ')+'.</span>'
:'All '+ms.length+' motors answered.')+'<table class="tight"><tr><th>ID</th><th>Angle</th><th>Torque</th><th>Error</th></tr>';
ms.forEach(x=>{h+='<tr><td>'+x.id+'</td><td>'+(x.ok?x.deg+'\u00b0':'-')+'</td><td>'+(x.ok?(x.torque?'on':'off'):'-')
+'</td><td>'+(x.hw_error?'<span class="fail">0x'+x.hw_error.toString(16)+'</span>':'')+'</td></tr>';});
$('actmsg').innerHTML=h+'</table>';}

function useScan(){if(V('motorbus')==='CAN')setV('motorbus','TTL');setV('devtype',SCAN.suggested.device_type);
setV('baudrate',String(SCAN.suggested.baud_rate));refresh();location.hash='#setup';}

async function canTool(path,b){const out=$('canout');out.textContent='Running...';b.disabled=true;
let j;try{const r=await fetch(path,{method:'POST',headers:{'Content-Type':'application/json'},
body:JSON.stringify({can_bitrate:parseInt(V('canrate'),10)})});j=await r.json();}
catch(e){out.textContent='Failed: '+e;b.disabled=false;return;}
b.disabled=false;
if(path==='/api/can_selftest'){out.innerHTML=(j.ok?'<span class="pass">PASS</span>':'<span class="fail">FAIL</span> '+j.error)
+(j.stats?'<div class="hint">'+j.received+' of '+j.sent+' frames back at '+j.bitrate+' bit/s, bus errors '
+j.stats.bus_errors+', TX errors '+j.stats.tx_error_counter+'</div>':'');return;}
let h=j.detected_bitrate?'Traffic at <b>'+j.detected_bitrate+'</b> bit/s':'No traffic at any bit rate';
h+='<table><tr><th>Bit rate</th><th>Frames</th><th>Errors</th><th>IDs (count)</th></tr>';
for(const r of j.rates)h+='<tr><td>'+r.bitrate+'</td><td>'+(r.frames===undefined?'-':r.frames)+'</td><td>'
+(r.bus_errors===undefined?'-':r.bus_errors)+'</td><td>'+(r.ids||[]).map(i=>'0x'+i.id.toString(16)
+(i.extended?' ext':'')+' ('+i.count+')').join(', ')+'</td></tr>';
out.innerHTML=h+'</table>';}

// Watch a PiPER (web_gateway.cpp /api/piper, motor/piper_watch.h): the arm's own feedback,
// listen-only, about 4 times a second.
const PIPMODE=['Standby','CAN control','Teach','Ethernet','WiFi','Remote','Linkage teach','Offline trajectory'];
const PIPARM=['Normal','Emergency stop','No solution','Singularity','Target past limit','Joint communication error',
'Joint brake not released','Collision','Overspeed in teach drag','Joint status error','Other error','Teach recording',
'Teach playback','Teach paused','Controller over temperature','Brake resistor over temperature'];
const PIPDRV=['low voltage','motor hot','over current','driver hot','collision protection','driver error','','stall protection'];
const PIPGRIP=['low voltage','motor hot','over current','driver hot','sensor error','driver error','',''];
function pipOpen(){show('pipcard',true);$('pipmsg').textContent='Listening...';
$('pipcard').scrollIntoView({behavior:'smooth',block:'start'});if(!PIP){PIP=true;pipLoop();}}
async function pipLoop(){while(PIP){const t0=Date.now();let j=null;
try{j=await(await fetch('/api/piper',{method:'POST',headers:{'Content-Type':'application/json'},
body:JSON.stringify({can_bitrate:parseInt(V('canrate'),10)})})).json();}catch(e){}
if(PIP)pipShow(j);await new Promise(r=>setTimeout(r,Math.max(0,(j&&j.ok?250:1000)-(Date.now()-t0))));}}
async function pipClose(){if(!PIP)return;PIP=false;show('pipcard',false);
try{await fetch('/api/piper',{method:'POST',headers:{'Content-Type':'application/json'},body:'{"release":true}'});}catch(e){}}
function pipBits(v,names){const r=[];names.forEach((n,i)=>{if(n&&(v>>i)&1)r.push(n);});return r;}
function pipJoints(v){const r=[];for(let i=0;i<6;i++)if((v>>i)&1)r.push('J'+(i+1));return r.join(', ');}
// A value with its age: greyed once more than a second old, '-' until heard.
function pipVal(t,age){return age===undefined?'-':age>1000?'<span class="hint">'+t+'</span>':t;}
function pipShow(j){const m=$('pipmsg');
if(!j){m.innerHTML='<span class="fail">No answer from the board.</span>';return;}
if(!j.ok){m.innerHTML='<span class="fail">'+j.error+'</span>';return;}
const s=j.status,rows=[['Feed',j.fps+' frames/s at '+j.bitrate+' bit/s'+(j.bus_errors?', '+j.bus_errors+' bus errors':'')]];
if(s){const st=PIPARM[s.arm_status]||('0x'+s.arm_status.toString(16));
const err=[pipJoints(s.limit_bits)&&'angle limit '+pipJoints(s.limit_bits),pipJoints(s.comm_bits)&&'no reply from '+pipJoints(s.comm_bits)].filter(x=>x);
rows.push(['Mode',pipVal(PIPMODE[s.ctrl_mode]||('0x'+s.ctrl_mode.toString(16)),s.age_ms)],
['Arm',pipVal(s.arm_status?'<span class="fail">'+st+'</span>':st,s.age_ms)],
['Errors',pipVal(err.length?'<span class="fail">'+err.join('; ')+'</span>':'none',s.age_ms)]);}
const v=j.joints.find(x=>x.volt!==undefined);if(v)rows.push(['Supply',pipVal(v.volt.toFixed(1)+' V',v.slow_age_ms)]);
$('pipread').innerHTML=rows.map(r=>'<dt>'+r[0]+'</dt><dd>'+r[1]+'</dd>').join('');
let h='<table><tr><th>Joint</th><th>Angle</th><th>Current</th><th>\u00b0C</th><th>Driver</th></tr>';
j.joints.forEach((o,i)=>{const bad=o.flags===undefined?[]:pipBits(o.flags,PIPDRV);
const drv=o.flags===undefined?undefined:(bad.length?'<span class="fail">'+bad.join(', ')+'</span>':(o.flags&64?'enabled':'disabled'));
h+='<tr><td>J'+(i+1)+'</td><td>'+pipVal(o.deg!==undefined&&o.deg.toFixed(2)+'\u00b0',o.angle_age_ms)+'</td><td>'
+pipVal(o.current_a!==undefined&&o.current_a.toFixed(2)+'\u00a0A',o.fast_age_ms)+'</td><td>'
+pipVal(o.motor_c+'\u00a0/\u00a0'+o.driver_c,o.slow_age_ms)+'</td><td>'+pipVal(drv,o.slow_age_ms)+'</td></tr>';});
const g=j.gripper;if(g){const bad=pipBits(g.flags,PIPGRIP);
h+='<tr><td>Grip</td><td>'+pipVal(g.mm.toFixed(1)+'\u00a0mm',g.age_ms)+'</td><td>'+pipVal(g.nm.toFixed(2)+'\u00a0N\u00b7m',g.age_ms)
+'</td><td></td><td>'+pipVal(bad.length?'<span class="fail">'+bad.join(', ')+'</span>':(g.flags&64?'enabled':'disabled'),g.age_ms)+'</td></tr>';}
$('piptab').innerHTML=h+'</table><div class="hint">\u00b0C: motor / driver temperature.</div>';
m.innerHTML=j.repeating_id!==undefined?'Only 0x'+j.repeating_id.toString(16)+', over and over: nothing acknowledges the arm\'s frames. '
+'This panel only listens; connect the PC\'s CAN adapter (or another node) too.'
:j.last_frame_ms<0||j.last_frame_ms>1000?(j.open_ms>1500?'Nothing heard at '+j.bitrate+' bit/s: check CAN-H/L, the bit rate (Listen finds it) and that the arm is on.':'Listening...')
:!j.piper_frames?'Traffic, but no PiPER feedback.':'';}

async function rs485Test(b){const out=$('rs485out');out.textContent='Running...';b.disabled=true;
let j;try{j=await(await fetch('/api/rs485_selftest',{method:'POST'})).json();}
catch(e){out.textContent='Failed: '+e;b.disabled=false;return;}
b.disabled=false;
out.innerHTML=(j.ok?'<span class="pass">PASS</span>':'<span class="fail">FAIL</span> '+j.error)+'<div class="hint">'
+(j.rates||[]).map(r=>r.baud+': '+r.received+' of '+r.sent+' back'+(r.mismatched?', '+r.mismatched+' changed':'')).join('<br>')+'</div>';}

// Parse build_info.h's CEREB_IMAGE_MARKER out of the picked .bin.
async function checkImage(){const f=$('fwfile').files[0],btn=$('fwbtn'),out=$('fwinfo');IMG=null;btn.disabled=true;
out.textContent='';if(!f)return;
const t=new TextDecoder('latin1').decode(await f.arrayBuffer());
const m=t.match(/CEREB-IMAGE;board=([^;]*);hw=([^;]*);fw=([^;]*);proto=([^;]*);/);
if(!m){out.innerHTML='<span class="fail">Not a Cereb firmware image.</span>';return;}
IMG={board:m[1],hw:m[2],fw:m[3],proto:m[4]};
let s='Firmware '+IMG.fw+' for '+IMG.board+' (hardware '+IMG.hw+', protocol '+IMG.proto+').';
if((IMG.board!==INFO.board_id&&IMG.board!==INFO.board_id_old)||IMG.hw!==INFO.hardware_version){out.innerHTML=s+'<br><span class="fail">Built for a different board: refused.</span>';return;}
if(IMG.proto!==String(INFO.protocol_version))s+='<br>The protocol changes: update the other boards too.';
out.innerHTML=s;btn.disabled=false;}
function upload(){const f=$('fwfile').files[0],msg=$('fwmsg');const fd=new FormData();fd.append('firmware',f);
const x=new XMLHttpRequest();
x.open('POST','/api/ota?board='+encodeURIComponent(IMG.board)+'&hw='+encodeURIComponent(IMG.hw));
x.upload.onprogress=e=>{msg.textContent='Uploading '+Math.round(100*e.loaded/e.total)+'%';};
x.onload=()=>{msg.textContent=x.responseText;};x.onerror=()=>{msg.textContent='Upload failed';};
$('fwbtn').disabled=true;x.send(fd);}

// Right after a reboot a request can fail; until settings arrive the form holds defaults and
// Save stays off, so keep asking.
async function load(fn){for(;;){try{return await fn();}catch(e){await new Promise(r=>setTimeout(r,1000));}}}
tab();setInterval(poll,1000);poll();load(loadInfo);load(loadSettings);
</script></body></html>
)HTML";
