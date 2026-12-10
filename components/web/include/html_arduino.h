#ifndef HTML_H
#define HTML_H

#ifndef PROGMEM
#define PROGMEM
#endif

#include "nr_lang.h"

#ifdef __cplusplus
extern "C" {
#endif

/* setup portal page in both languages: web.c picks one by g_kit.lang_en */
extern const char SETUP_HTML_EN[] PROGMEM = R"HTML(
<!DOCTYPE html><html><head><meta charset='utf-8'>
<meta name='viewport' content='width=device-width,initial-scale=1'>
)HTML"
"<title>NecRadio Setup</title>"
R"HTML(
<link rel="icon" type="image/svg+xml" href="/favicon.svg">
<link rel="shortcut icon" href="/favicon.ico">
<style>
body{font-family:Georgia,serif;background:#4a3020;color:#fff;margin:0;padding:20px;text-align:center}
h1{color:#ff8c00;margin-bottom:10px}
.subtitle{color:#aaa;margin-bottom:30px;font-size:14px}
.box{max-width:400px;margin:0 auto;background:rgba(255,255,255,0.1);padding:30px;border-radius:12px}
input{width:90%;padding:12px;margin:8px 0;font-size:16px;border:1px solid #ff8c00;border-radius:6px;background:#2a1a10;color:#fff;box-sizing:border-box}
button{width:90%;padding:14px;margin-top:15px;font-size:18px;background:#ff8c00;color:#000;border:none;border-radius:6px;cursor:pointer;font-weight:bold}
button:hover{background:#ffa500}
p{color:#aaa;font-size:14px}
</style></head><body>
)HTML"
R"HTML(<h1>NecRadio v{{FW}}</h1>
<div class='subtitle'>First-time WiFi Setup</div>
<div class='box'>
<h2>WiFi Configuration</h2>
<form action='/save' method='post'>
<input name='ssid' placeholder='WiFi SSID' required><br>
<input name='pass' type='password' placeholder='WiFi Password'><br>
<button type='submit'>Save &amp; Reboot</button>
</form>
<p>Enter your WiFi credentials and the device will reboot and connect.</p>
</div>
</body></html>
)HTML";

extern const char SETUP_HTML_RU[] PROGMEM = R"HTML(
<!DOCTYPE html><html><head><meta charset='utf-8'>
<meta name='viewport' content='width=device-width,initial-scale=1'>
)HTML"
"<title>NecRadio: настройка</title>"
R"HTML(
<link rel="icon" type="image/svg+xml" href="/favicon.svg">
<link rel="shortcut icon" href="/favicon.ico">
<style>
body{font-family:Georgia,serif;background:#4a3020;color:#fff;margin:0;padding:20px;text-align:center}
h1{color:#ff8c00;margin-bottom:10px}
.subtitle{color:#aaa;margin-bottom:30px;font-size:14px}
.box{max-width:400px;margin:0 auto;background:rgba(255,255,255,0.1);padding:30px;border-radius:12px}
input{width:90%;padding:12px;margin:8px 0;font-size:16px;border:1px solid #ff8c00;border-radius:6px;background:#2a1a10;color:#fff;box-sizing:border-box}
button{width:90%;padding:14px;margin-top:15px;font-size:18px;background:#ff8c00;color:#000;border:none;border-radius:6px;cursor:pointer;font-weight:bold}
button:hover{background:#ffa500}
p{color:#aaa;font-size:14px}
</style></head><body>
)HTML"
R"HTML(<h1>NecRadio v{{FW}}</h1>
<div class='subtitle'>Первая настройка WiFi</div>
<div class='box'>
<h2>Подключение к WiFi</h2>
<form action='/save' method='post'>
<input name='ssid' placeholder='Имя сети WiFi (SSID)' required><br>
<input name='pass' type='password' placeholder='Пароль WiFi'><br>
<button type='submit'>Сохранить и перезагрузить</button>
</form>
<p>Введите имя и пароль своей сети WiFi: радио перезагрузится и подключится к ней.</p>
</div>
</body></html>
)HTML";

extern const char FAVICON_SVG[] PROGMEM = R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64">
<rect width="64" height="64" rx="14" fill="#1a1008"/>
<rect x="7" y="20" width="50" height="36" rx="7" fill="#ff8c00"/>
<rect x="12" y="25" width="24" height="26" rx="4" fill="#2a1a10"/>
<circle cx="18" cy="32" r="1.4" fill="#c4a070"/>
<circle cx="24" cy="32" r="1.4" fill="#c4a070"/>
<circle cx="30" cy="32" r="1.4" fill="#c4a070"/>
<circle cx="18" cy="38" r="1.4" fill="#c4a070"/>
<circle cx="24" cy="38" r="1.4" fill="#c4a070"/>
<circle cx="30" cy="38" r="1.4" fill="#c4a070"/>
<circle cx="18" cy="44" r="1.4" fill="#c4a070"/>
<circle cx="24" cy="44" r="1.4" fill="#c4a070"/>
<circle cx="30" cy="44" r="1.4" fill="#c4a070"/>
<circle cx="49" cy="34" r="8" fill="#2a1a10"/>
<circle cx="49" cy="34" r="4.5" fill="#ffcc66"/>
<rect x="30" y="10" width="4" height="12" rx="1" fill="#ff8c00"/>
</svg>)SVG";

extern const char MAIN_HTML[] PROGMEM = R"HTML(
<!DOCTYPE html><html><head><meta charset='utf-8'>
<meta name='viewport' content='width=device-width,initial-scale=1'>
<title>NecRadio v{{FW}}</title>
<style>
body{font-family:Georgia,serif;color:#fff;margin:0;padding:0;min-height:100vh;background:#1a1008 center/cover no-repeat fixed}
.header{position:relative;background:rgba(255,140,0,0.92);padding:15px 64px;text-align:center;font-size:24px;font-weight:bold;color:#000}
.tabs{display:flex;justify-content:center;background:rgba(20,12,8,0.78);padding:0;flex-wrap:wrap}
.tab{padding:12px 14px;cursor:pointer;border:none;background:transparent;color:#aaa;font-size:15px;font-family:Georgia,serif}
.tab.active{color:#fff;border-bottom:3px solid #ff8c00}
.content{padding:20px;max-width:600px;margin:0 auto;background:rgba(20,12,8,0.55);border-radius:0 0 12px 12px}
.btn{padding:14px 20px;font-size:18px;background:#ff8c00;color:#000;border:none;border-radius:6px;cursor:pointer;font-weight:bold;margin:8px}
.btn:hover{background:#ffa500}
.btn-sm{padding:8px 14px;font-size:14px;background:#ff8c00;color:#000;border:none;border-radius:4px;cursor:pointer}
.btn-del{background:#cc3333;color:#fff}
.btn-wifi{background:#33cc66;color:#000}
.status{margin:15px 0;padding:10px;background:rgba(255,255,255,0.1);border-radius:6px;text-align:center}
input{width:90%;padding:10px;margin:5px 0;font-size:14px;border:1px solid #ff8c00;border-radius:4px;background:#2a1a10;color:#fff;box-sizing:border-box}
.station-card{padding:12px;margin:8px 0;background:rgba(255,255,255,0.08);border-radius:6px;cursor:pointer;border:2px solid transparent}
.station-card:hover{background:rgba(255,255,255,0.15)}
.station-card.current{border-color:#ff8c00}
.station-card.playing{border-color:#33cc66}
.sd-card-item{padding:12px;margin:8px 0;background:rgba(123,93,0,0.15);border-radius:6px;cursor:pointer;border:2px solid transparent;display:flex;align-items:center;justify-content:space-between}
.sd-card-item:hover{background:rgba(123,93,0,0.25)}
.sd-card-item.playing{border-color:#33cc66}
.sd-item-info{flex-grow:1;cursor:pointer}
.badge{float:right;font-size:12px;background:#33cc66;color:#000;padding:2px 8px;border-radius:3px;font-weight:bold}
.badge-sd{float:right;font-size:12px;background:#7B5D;color:#fff;padding:2px 8px;border-radius:3px;font-weight:bold}
.nowplay-row{display:flex;align-items:center;gap:12px;margin:12px 0}
.station-logo{width:56px;height:56px;border-radius:8px;object-fit:contain;background:#2a1a10;border:1px solid #ff8c00;flex-shrink:0}
.mg-logo{width:36px;height:36px;border-radius:6px;object-fit:contain;background:#2a1a10;border:1px solid #ff8c00;vertical-align:middle;margin-right:8px}
.marquee-box{overflow:hidden;white-space:nowrap;flex:1;margin:0;padding:12px;background:rgba(255,255,255,0.08);border-radius:6px;border:1px solid #ff8c00}
.marquee-text{display:inline-block;animation:marquee 18s linear infinite;padding-left:100%;font-size:16px;color:#ff8c00;font-weight:bold}
@keyframes marquee{0%{transform:translateX(0)}100%{transform:translateX(-100%)}}
.weather-box{overflow:hidden;white-space:nowrap;margin:12px 0;padding:10px;background:#ff8c00;border-radius:6px}
.weather-text{display:inline-block;animation:marquee 20s linear infinite;padding-left:100%;font-size:15px;color:#000;font-weight:bold}
.vol-bar-wrap{display:flex;align-items:center;justify-content:center;margin:15px 0}
.vol-btn{width:50px;height:50px;border-radius:50%;background:#ff8c00;color:#000;border:none;font-size:24px;font-weight:bold;cursor:pointer;margin:0 10px;flex-shrink:0}
.vol-btn:hover{background:#ffa500}
.vol-bar-container{flex-grow:1;max-width:300px;height:24px;background:#2a1a10;border-radius:12px;overflow:hidden;border:1px solid #ff8c00}
.vol-bar-fill{height:100%;background:linear-gradient(90deg,#33cc66,#ff8c00,#ff3333);border-radius:12px;transition:width 0.3s;display:flex;align-items:center;justify-content:center;color:#000;font-weight:bold;font-size:13px}
.ctrl-row{text-align:center;margin:10px 0}
.wifi-box{margin:15px 0;padding:20px;background:rgba(255,255,255,0.1);border-radius:8px}
.wifi-info{margin:10px 0;color:#ccc;font-size:15px}
.wifi-info b{color:#ff8c00}
.clock-block{text-align:center;margin:20px 0;padding:15px;background:rgba(0,0,0,0.4);border-radius:10px;border:1px solid #ff8c00}
.clock-time{font-size:32px;color:#ff8c00;font-weight:bold}
.clock-date{font-size:16px;color:#aaa}
.clock-tz{font-size:12px;color:#888}
.mqtt-box{margin:15px 0;padding:20px;background:rgba(255,255,255,0.1);border-radius:8px}
.mqtt-status{padding:10px;margin:10px 0;border-radius:6px;text-align:center;font-weight:bold}
.mqtt-on{background:#2d5a2d;color:#7fff7f}
.mqtt-off{background:#5a2d2d;color:#ff7f7f}
.settings-box{margin:15px 0;padding:20px;background:rgba(255,255,255,0.1);border-radius:8px}
.settings-row{display:flex;align-items:center;justify-content:space-between;margin:10px 0;padding:8px 0;border-bottom:1px solid rgba(255,140,0,0.2)}
.settings-label{font-size:16px;color:#ccc}
.settings-value{font-size:16px;color:#ff8c00;font-weight:bold}
.settings-hint{font-size:13px;color:#888;margin:6px 0 0;line-height:1.4}
.src-power{display:flex;align-items:center;justify-content:space-between;margin:8px 0 14px;padding:12px 16px;background:rgba(255,140,0,0.12);border:1px solid #ff8c00;border-radius:8px}
.src-power span{font-size:16px;color:#ccc}
.slider{width:70%;-webkit-appearance:none;height:8px;border-radius:4px;background:#2a1a10;outline:none;margin:10px 0}
.slider::-webkit-slider-thumb{-webkit-appearance:none;width:20px;height:20px;border-radius:50%;background:#ff8c00;cursor:pointer}
.switch{position:relative;width:60px;height:30px;display:inline-block}
.switch input{opacity:0;width:0;height:0}
.slider-sw{position:absolute;cursor:pointer;top:0;left:0;right:0;bottom:0;background:#cc3333;border-radius:30px;transition:.3s}
.slider-sw:before{position:absolute;content:"";height:22px;width:22px;left:4px;bottom:4px;background:#fff;border-radius:50%;transition:.3s}
input:checked + .slider-sw{background:#33cc66}
input:checked + .slider-sw:before{transform:translateX(30px)}
select{width:90%;padding:10px;margin:5px 0;font-size:14px;border:1px solid #ff8c00;border-radius:4px;background:#2a1a10;color:#fff;box-sizing:border-box}
.upload-box{margin:15px 0;padding:20px;background:rgba(255,255,255,0.1);border-radius:8px;text-align:center}
.upload-box input[type=file]{margin:10px 0;width:auto}
.progress{width:100%;height:20px;background:#2a1a10;border-radius:10px;overflow:hidden;margin:10px 0;display:none}
.progress-bar{height:100%;background:linear-gradient(90deg,#33cc66,#ff8c00);border-radius:10px;transition:width 0.3s;text-align:center;line-height:20px;color:#000;font-weight:bold;font-size:12px}
.ota-box{margin:15px 0;padding:20px;background:rgba(255,140,0,0.1);border:2px solid #ff8c00;border-radius:8px}
.ota-box h3{color:#ff8c00}
.debug-box{margin:15px 0;padding:15px;background:rgba(0,0,0,0.4);border-radius:8px;border:1px solid #ff8c00}
.debug-box h3{color:#ff8c00;font-size:14px;margin:0 0 8px}
.debug-line{font-size:13px;color:#aaa;margin:4px 0;font-family:monospace}
.weather-settings{margin:15px 0;padding:20px;background:rgba(255,140,0,0.08);border:2px solid #ff8c00;border-radius:8px}
.weather-settings h3{color:#ff8c00}
</style>
</head><body>
<div class='header'><span id='fwHead'>NecRadio v{{FW}}</span></div>
<div class='tabs'>
<button class='tab active' id='tab-ctrl' onclick='showTab("ctrl")'>PLAYER</button>
<button class='tab' id='tab-sd' onclick='showTab("sd")'>SD-USB</button>
<button class='tab' id='tab-dlna' onclick='showTab("dlna")'>DLNA</button>
<button class='tab' id='tab-fm' onclick='showTab("fm")'>FM</button>
<button class='tab' id='tab-bt' onclick='showTab("bt")'>Bluetooth</button>
<button class='tab' id='tab-clk' onclick='showTab("clk")'>Clock</button>
<button class='tab' id='tab-set' onclick='showTab("set")'>Settings</button>
<button class='tab' id='tab-mg' onclick='showTab("mg")'>Manage</button>
<button class='tab' id='tab-wf' onclick='showTab("wf")'>WiFi</button>
<button class='tab' id='tab-mq' onclick='showTab("mq")'>MQTT</button>
</div>
<div class='content'>
<div id='ctrl'>
<div class='src-power'><span>Audio</span><label class='switch'><input type='checkbox' class='pwr-any' onchange='setSrc("any",this.checked)'><span class='slider-sw'></span></label></div>
<div class='clock-block'>
<div class='clock-time' id='web-time'>--:--:--</div>
<div class='clock-date' id='web-date'>--/--/----</div>
<div class='clock-tz' id='web-tz'>TZ: loading...</div>
</div>
<div class='weather-box'><span class='weather-text' id='weatherText'>Погода загружается...</span></div>
<div class='nowplay-row'>
<img id='webLogo' class='station-logo' alt='logo' style='display:none'>
<div class='marquee-box'><span class='marquee-text' id='nowplaying'>Loading...</span></div>
</div>
<div class='status' id='status'>Loading...</div>
<div class='ctrl-row'>
<button class='btn' onclick='cmd("play")'>PLAY</button>
<button class='btn' onclick='cmd("stop")'>STOP</button>
</div>
<div class='ctrl-row'>
<button class='btn' onclick='cmd("prev")'>PREV</button>
<button class='btn' onclick='cmd("next")'>NEXT</button>
</div>
<div class='vol-bar-wrap'>
<button class='vol-btn' onclick='volDown()'>-</button>
<div class='vol-bar-container'><div class='vol-bar-fill' id='volfill' style='width:40%'>40%</div></div>
<button class='vol-btn' onclick='volUp()'>+</button>
</div>
<div id='st'>
<div class='src-power'><span>Internet radio</span><label class='switch'><input type='checkbox' id='pwr-st' onchange='setSrc("stream",this.checked)'><span class='slider-sw'></span></label></div>
<div id='stList'>Loading...</div>
</div>
</div>
<div id='sd' style='display:none'>
<div class='src-power'><span>SD-USB player</span><label class='switch'><input type='checkbox' id='pwr-sd' onchange='setSrc("sd",this.checked)'><span class='slider-sw'></span></label></div>
<div class='upload-box'>
<h3>Upload Music (SD)</h3>
<input type='file' id='sdUpload' multiple accept='.mp3,.wav,.m4a,.flac,.ogg,.aac,.opus'><br>
<button class='btn' onclick='uploadSd()'>Upload to SD</button>
<div class='progress' id='uploadProgress'>
<div class='progress-bar' id='uploadBar' style='width:0%'>0%</div>
</div>
<p id='uploadMsg' style='color:#aaa;font-size:14px'></p>
<p id='crashNote' style='color:#ffb4a2;font-size:13px;margin:8px 0'></p>
</div>
<div style='text-align:center;margin-bottom:10px'>
<button class='btn-sm' onclick='rescanSd()'>Rescan SD-USB</button>
</div>
<div id='sdList'>Loading...</div>
</div>
<div id='dlna' style='display:none'>
<div class='src-power'><span>DLNA</span><label class='switch'><input type='checkbox' id='pwr-dlna' onchange='setSrc("dlna",this.checked)'><span class='slider-sw'></span></label></div>
<div class='settings-box'>
<h3>Manual server</h3>
<input id='dlnaUrl' placeholder='192.168.1.10 or 192.168.1.10:8200'>
<button class='btn' onclick='addDlna()'>Add server</button>
<p class='settings-hint'>IP of the NAS with MiniDLNA. Port 8200 is tried if omitted. Saved and used on Scan.</p>
<div id='dlnaSaved'></div>
</div>
<div style='text-align:center;margin-bottom:10px'>
<button class='btn-sm' onclick='scanDlna()'>Scan LAN</button>
<button class='btn-sm' onclick='upDlna()'>Up</button>
</div>
<p class='settings-hint' id='dlnaStatus'>MiniDLNA / ReadyNAS / Plex DLNA on the same WiFi. MP3/AAC from the server, not a raw SMB share.</p>
<div id='dlnaList'>Loading...</div>
</div>
<div id='fm' style='display:none'>
<div class='src-power'><span>FM tuner</span><label class='switch'><input type='checkbox' id='pwr-fm' onchange='setSrc("fm",this.checked)'><span class='slider-sw'></span></label></div>
<div class='clock-block'>
<div class='clock-time' id='fmFreq'>--.-</div>
<div class='clock-date' id='fmRds'>RDS</div>
<div class='clock-tz' id='fmMeta'>RDA5807M</div>
</div>
<div class='status' id='fmStatus'>Loading...</div>
<div class='vol-bar-wrap'>
<button class='vol-btn' onclick='volDown();setTimeout(refreshFm,200)'>-</button>
<div class='vol-bar-container'><div class='vol-bar-fill' id='fmVolFill' style='width:40%'>40%</div></div>
<button class='vol-btn' onclick='volUp();setTimeout(refreshFm,200)'>+</button>
</div>
<div class='settings-box'>
<label class='settings-label'>Volume</label>
<input type='range' class='slider' id='fmVolSlider' min='0' max='100' step='1' value='40' oninput='fmVolLive()' onchange='fmVolSlide()'>
<span class='settings-value' id='fmVolVal'>40%</span>
</div>
<div class='ctrl-row'>
<button class='btn' onclick='fmSeek("down")'>SEEK -</button>
<button class='btn' onclick='fmStep(-10)'>-0.1</button>
<button class='btn' onclick='fmStep(10)'>+0.1</button>
<button class='btn' onclick='fmSeek("up")'>SEEK +</button>
</div>
<div class='ctrl-row'>
<button class='btn' onclick='fetch("/fmon").then(()=>refreshFm())'>FM ON</button>
<button class='btn' onclick='fetch("/fmoff").then(()=>refreshFm())'>FM OFF</button>
<button class='btn' onclick='fmScan()'>SCAN</button>
<button class='btn' onclick='fetch("/fmstar").then(()=>refreshFm())'>STAR</button>
</div>
<div class='settings-box'>
<label class='settings-label'>Frequency (MHz)</label>
<input type='range' class='slider' id='fmSlider' min='8750' max='10800' step='10' value='10170' oninput='fmSlideLive()' onchange='fmSlide()'>
<span class='settings-value' id='fmSlideVal'>101.70</span>
</div>
<h3>Favorites</h3>
<div id='fmFavs'>No favorites</div>
<h3>Scan results</h3>
<div id='fmScan'>Press SCAN</div>
<p style='color:#aaa;font-size:14px;text-align:center'>RDA5807M: SDA=GPIO15, SCL=GPIO16, VCC=3.3V, GND. ANT needs a wire ~75cm (do not rely on headphone jack). L/R analog to a small amp — NS4168 is I2S only. Weak RSSI forces MONO. WiFi next to the module adds hiss; keep the antenna away from the ESP32.</p>
</div>
<div id='bt' style='display:none'>
<div class='src-power'><span>Bluetooth</span><label class='switch'><input type='checkbox' id='pwr-bt' onchange='setSrc("bt",this.checked)'><span class='slider-sw'></span></label></div>
<div class='clock-block'>
<div class='clock-time' id='btState'>BT</div>
<div class='clock-date' id='btPhone'>Phone</div>
<div class='clock-tz' id='btTrack'>Play from phone</div>
</div>
<div class='status' id='btStatus'>Loading...</div>
<div class='ctrl-row'>
<button class='btn' onclick='fetch("/bton").then(()=>refreshBt())'>BT ON</button>
<button class='btn' onclick='fetch("/btoff").then(()=>refreshBt())'>BT OFF</button>
</div>
<div class='ctrl-row'>
<button class='btn' onclick='btCmd("prev")'>PREV</button>
<button class='btn' onclick='btCmd("play")'>PLAY</button>
<button class='btn' onclick='btCmd("pause")'>PAUSE</button>
<button class='btn' onclick='btCmd("stop")'>STOP</button>
<button class='btn' onclick='btCmd("next")'>NEXT</button>
</div>
<p class='settings-hint'>Second ESP32 only. Pair as <b>NecRadio</b>. UART: IO17 → RX0 (GPIO3), IO18 ← TX0 (GPIO1), GND. Unplug RX0/TX0 to flash the companion.</p>
</div>
<div id='clk' style='display:none'>
<div class='src-power'><span>Audio</span><label class='switch'><input type='checkbox' class='pwr-any' onchange='setSrc("any",this.checked)'><span class='slider-sw'></span></label></div>
<div class='settings-box'>
<h3>Дата и время (офлайн)</h3>
<div style='text-align:center;margin:6px 0 10px'>
<div id='clkNow' style='font-size:2em;font-weight:bold;color:#ff8c00;letter-spacing:2px'>--:--:--</div>
<div id='clkNowDate' style='opacity:.85'>--.--.----</div>
<div class='settings-hint' id='clkSyncHint'>Ждём время...</div>
</div>
<button class='btn' type='button' onclick='clockFromDevice()'>Взять время с телефона / компьютера</button>
<div class='settings-row' style='display:block;margin-top:10px'>
<label class='settings-label'>Дата</label><br>
<input type='date' id='clkDate'>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Время</label><br>
<input type='time' id='clkTime' step='1'>
</div>
<button class='btn' onclick='saveClockTime()'>Установить вручную</button>
<div class='settings-row' style='display:block;margin-top:14px'>
<label class='settings-label'>Часовой пояс</label><br>
<select id='clkTz'><option value='auto'>Авто (по IP-адресу)</option></select>
<button class='btn-sm' onclick='saveTz()'>Применить</button>
<div class='settings-hint' id='clkTzHint'></div>
</div>
<p class='settings-hint'>Без интернета часы идут от заданного времени до выключения питания. После перезагрузки установите снова (кнопка сверху — одно нажатие) или дождитесь NTP. При появлении интернета время само уточнится по NTP.</p>
</div>
<div class='settings-box'>
<h3>Alarm</h3>
<div class='settings-row'>
<span class='settings-label'>Enabled</span>
<label class='switch'><input type='checkbox' id='alOn'><span class='slider-sw'></span></label>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Start (play)</label><br>
<input type='number' id='alH' min='0' max='23' style='width:80px'> :
<input type='number' id='alM' min='0' max='59' style='width:80px'>
</div>
<div class='settings-row'>
<span class='settings-label'>Stop playback</span>
<label class='switch'><input type='checkbox' id='alOffOn'><span class='slider-sw'></span></label>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Stop time</label><br>
<input type='number' id='alOffH' min='0' max='23' style='width:80px'> :
<input type='number' id='alOffM' min='0' max='59' style='width:80px'>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Days (Mon=bit0)</label><br>
<span id='alDaysBtns'></span>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Station</label><br>
<select id='alSt'></select>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Volume</label>
<input type='range' class='slider' id='alVol' min='5' max='100' value='40'>
<span class='settings-value' id='alVolVal'>40%</span>
</div>
<button class='btn' onclick='saveAlarm()'>Save alarm</button>
<p class='settings-hint'>Start plays the station at that time. Stop turns radio/FM off. Same days apply to both. Screensaver clock is unchanged. Needs time (NTP or Set clock).</p>
</div>
<div class='settings-box'>
<h3>Точное время</h3>
<div class='settings-row'>
<span class='settings-label'>Объявлять каждый час</span>
<label class='switch'><input type='checkbox' id='chOn'><span class='slider-sw'></span></label>
</div>
<div class='settings-row'>
<span class='settings-label'>Круглосуточно</span>
<label class='switch'><input type='checkbox' id='ch24' onchange='chUpd()'><span class='slider-sw'></span></label>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>С</label>
<select id='chFrom' onchange='chUpd()'></select>
<label class='settings-label' style='margin-left:12px'>до</label>
<select id='chTo' onchange='chUpd()'></select>
<span class='settings-hint' style='margin-left:8px'>включительно</span>
</div>
<p class='settings-hint' id='chHint'></p>
<button class='btn' onclick='saveChime()'>Сохранить</button>
<button class='btn' type='button' onclick='testHourChime()'>Проверить сейчас</button>
<p class='settings-hint'>Файлы <code>/mayak/mayak-HH-00.mp3</code> на SD. Если «С» больше «до» (например 22 → 6), объявления идут через полночь.</p>
</div>
</div>
<div id='set' style='display:none'>
<div class='src-power'><span>Audio</span><label class='switch'><input type='checkbox' class='pwr-any' onchange='setSrc("any",this.checked)'><span class='slider-sw'></span></label></div>
<div class='debug-box' id='debugBox'>
<h3>Debug Info</h3>
<div class='debug-line' id='debugDebug'>debug: ...</div>
<div class='debug-line' id='debugLasthost'>lasthost: ...</div>
<div class='debug-line' id='debugHeap'>freeheap: ...</div>
<div class='debug-line' id='debugPsram'>freepsram: ...</div>
<div class='debug-line' id='debugCrash'>reset: ...</div>
</div>
<div class='weather-settings'>
<h3>Weather Settings</h3>
<div class='settings-row'>
<span class='settings-label'>Manual coordinates</span>
<label class='switch'>
<input type='checkbox' id='weatherManual'>
<span class='slider-sw'></span>
</label>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Latitude:</label><br>
<input type='text' id='weatherLat' placeholder='e.g. 45.35'>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Longitude:</label><br>
<input type='text' id='weatherLon' placeholder='e.g. 11.03'>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>City name:</label><br>
<input type='text' id='weatherCity' placeholder='e.g. Санкт-Петербург'>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Weather provider:</label><br>
<select id='weatherProvider'>
<option value='0'>Open-Meteo</option>
<option value='1'>Open-Meteo ICON (DWD)</option>
<option value='2'>Open-Meteo GFS</option>
<option value='3'>wttr.in</option>
<option value='4'>7Timer</option>
<option value='5'>OpenWeatherMap</option>
</select>
<p class='settings-hint'>Open-Meteo, ICON, GFS, wttr.in and 7Timer need no key. OpenWeatherMap needs a free API key from openweathermap.org (Current Weather + 5 day forecast).</p>
</div>
<div class='settings-row' style='display:block' id='owmKeyRow'>
<label class='settings-label'>OpenWeatherMap API key:</label><br>
<input type='text' id='weatherOwmKey' placeholder='paste API key' autocomplete='off' spellcheck='false'>
<p class='settings-hint'>Create a free key at https://home.openweathermap.org/api_keys and paste it here. Used only when OpenWeatherMap is selected.</p>
</div>
<button class='btn' onclick='saveWeather()'>Save Weather Settings</button>
</div>
<div class='settings-box'>
<h3>Autoplay</h3>
<div class='settings-row'>
<span class='settings-label'>Fixed station on boot</span>
<label class='switch'>
<input type='checkbox' id='autoplaySwitch'>
<span class='slider-sw'></span>
</label>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>On boot (when switch is ON):</label><br>
<select id='autoplayStation'></select>
<p class='settings-hint'>ON — always start this source (internet, SD, FM, Bluetooth or last DLNA track). OFF — resume whatever played last.</p>
</div>
<div class='settings-row'>
<span class='settings-label'>Voice greeting on boot</span>
<label class='switch'>
<input type='checkbox' id='bootHelloSwitch'>
<span class='slider-sw'></span>
</label>
</div>
<p class='settings-hint'>Plays <code>hello.mp3</code> from SPIFFS (<code>data/hello.mp3</code>, ESP32 Sketch Data Upload) or from the SD card (root or /music), then starts radio.</p>
<div class='settings-row'>
<span class='settings-label'>Hourly time signal</span>
<label class='switch'>
<input type='checkbox' id='hourChimeSwitch' checked>
<span class='slider-sw'></span>
</label>
</div>
<button class='btn' type='button' onclick='testHourChime()'>Play time signal now</button>
<p class='settings-hint'>Copy folder <code>mayak</code> to the SD card root. Every hour (hours are set in the <b>Clock</b> tab) plays <code>/mayak/mayak-HH-00.mp3</code>, then radio continues. Turn off if you do not need it.</p>
</div>
<div class='settings-box' id='dacBox' style='display:none'>
<h3>Speaker / DAC</h3>
<div class='settings-row'>
<span class='settings-label'>External DAC (PCM5102)</span>
<label class='switch'>
<input type='checkbox' id='dacSwitch' onchange='applyDac()'>
<span class='slider-sw'></span>
</label>
</div>
<p class='settings-hint'>OFF — onboard speaker (NS4168). ON — external DAC on IO43 BCK (P1 TX by USB), IO9 LCK, IO14 DIN. Radio uses that DAC; Bluetooth takes the same lines and gives them back when it turns off. No firmware flash. Applies at once.</p>
</div>
<div class='settings-box'>
<h3>Screensaver</h3>
<div class='settings-row'>
<span class='settings-label'>Clock after 1 minute idle</span>
<label class='switch'>
<input type='checkbox' id='saverSwitch'>
<span class='slider-sw'></span>
</label>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Часы на заставке, сек</label><br>
<input type='number' id='saverClock' min='5' max='3600' style='width:90px'>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Погода на заставке, сек (0 — не показывать)</label><br>
<input type='number' id='saverWx' min='0' max='600' style='width:90px'>
</div>
<p class='settings-hint'>ON — wallpaper + clock if no encoder, touch or web command. OFF — stay on the main screen. Заставка показывает часы, потом погоду, и так по кругу; длительность каждой страницы задаётся выше.</p>
</div>
<div class='settings-box'>
<h3>Touchscreen</h3>
<div class='settings-row'>
<span class='settings-label'>Touch and on-screen buttons</span>
<label class='switch'>
<input type='checkbox' id='touchSwitch' onchange='applyTouch()'>
<span class='slider-sw'></span>
</label>
</div>
<p class='settings-hint'>OFF — hide PREV/PLAY/STOP/NEXT/LIST/HOME, ignore the panel. Encoder: turn=volume, click=pause/play, hold=tabs, double-click then turn=stations (plays at once, 5 s idle back to volume).</p>
<div class='settings-row'>
<span class='settings-label'>Поворот тача на 90°</span>
<button class='btn' type='button' onclick='turnTouch90()'>Повернуть</button>
<span id='touchRotNow' data-q='0' style='margin-left:12px'>0°</span>
</div>
<div class='settings-row'>
<span class='settings-label'>Поворот дисплея на 180</span>
<label class='switch'>
<input type='checkbox' id='dispRot180' onchange='applyDispRot()'>
<span class='slider-sw'></span>
</label>
</div>
<div class='settings-row'>
<span class='settings-label'>Зеркало тача по горизонтали</span>
<label class='switch'>
<input type='checkbox' id='touchMx' onchange='applyTouchMx()'>
<span class='slider-sw'></span>
</label>
</div>
<p class='settings-hint'>Сразу, без перепрошивки. Кнопка каждый раз поворачивает нажатия ещё на 90°: 0°, 90°, 180°, 270° и снова 0°. Картинка при этом не двигается. Поворот дисплея переворачивает картинку. Зеркало меняет только лево и право: PLAY перестаёт попадать в NEXT.</p>
<div id='tcalBox' style='display:none;margin-top:12px'>
<h3>Калибровка тачскрина</h3>
<p class='settings-hint' id='tcalHint'>...</p>
<button class='btn' onclick='tcal("start")'>Начать калибровку</button>
<button class='btn btn-del' onclick='tcal("reset")'>Сбросить</button>
<p class='settings-hint'>Если нажатия смещены: нажмите «Начать», на экране радио по очереди появятся 4 крестика в углах — нажимайте точно в центр каждого (лучше стилусом). Если тач повёрнут, калибровка сама включит поворот на 90°, 180° или 270°. Без веба: держите палец на экране 3 секунды сразу после включения радио.</p>
</div>
</div>
<div class='settings-box'>
<h3>Энкодер</h3>
<div class='settings-row'>
<span class='settings-label'>Поменять пины A и B</span>
<label class='switch'>
<input type='checkbox' id='encSwap' onchange='applyEncSwap()'>
<span class='slider-sw'></span>
</label>
</div>
<p class='settings-hint'>Сразу, без перепрошивки. Вращение меняется на обратное: вправо становится влево. Кнопка энкодера не меняется.</p>
</div>
<div class='settings-box'>
<h3>Фон веб-интерфейса</h3>
<p class='settings-hint'>Выберите JPG или PNG с компьютера, до 180 КБ. Картинка растягивается на всю страницу и остаётся после перезагрузки.</p>
<input type='file' id='webBgFile' accept='image/jpeg,image/png,.jpg,.jpeg,.png'><br>
<button class='btn' type='button' onclick='uploadWebBg()'>Поставить фон</button>
<button class='btn btn-del' type='button' onclick='resetWebBg()'>Вернуть стандартный</button>
<p id='webBgMsg' style='color:#aaa;font-size:14px'></p>
</div>
<div class='settings-box'>
<h3>Display tickers</h3>
<div class='settings-row'>
<span class='settings-label'>Weather scrolling line</span>
<label class='switch'>
<input type='checkbox' id='scrollWxSwitch'>
<span class='slider-sw'></span>
</label>
</div>
<div class='settings-row'>
<span class='settings-label'>Track scrolling line</span>
<label class='switch'>
<input type='checkbox' id='scrollTrackSwitch'>
<span class='slider-sw'></span>
</label>
</div>
<p class='settings-hint'>Only the TFT. Web player tickers stay on.</p>
</div>
<div class='settings-box'>
<h3>Mixer (Tone Control)</h3>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Bass</label>
<input type='range' class='slider' id='bassSlider' min='-12' max='6' value='0' oninput='updateTone()'>
<span class='settings-value' id='bassVal'>0 dB</span>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Mid</label>
<input type='range' class='slider' id='midSlider' min='-12' max='6' value='0' oninput='updateTone()'>
<span class='settings-value' id='midVal'>0 dB</span>
</div>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Treble</label>
<input type='range' class='slider' id='trebleSlider' min='-12' max='6' value='0' oninput='updateTone()'>
<span class='settings-value' id='trebleVal'>0 dB</span>
</div>
</div>
<div class='settings-box'>
<h3>Display Brightness</h3>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Brightness</label>
<input type='range' class='slider' id='brightnessSlider' min='10' max='100' value='80' oninput='updateBrightness()'>
<span class='settings-value' id='brightnessVal'>80%</span>
</div>
</div>
<div class='settings-box'>
<h3>Background picture</h3>
<p style='color:#aaa;font-size:14px'>PNG only, max 200KB. Best 480×320. Scales to fill the screen. No file = brown.</p>
<input type='file' id='bgFile' accept='.png,image/png'><br>
<button class='btn' onclick='uploadBg()'>Upload PNG</button>
<button class='btn btn-del' onclick='deleteBg()'>Remove (brown)</button>
<p id='bgMsg' style='color:#aaa;font-size:14px'></p>
</div>
<div class='settings-box'>
<h3>Конфигурация пульта</h3>
<p class='settings-hint'>Нажми «Жду кнопку», нажми клавишу на пульте, выбери действие в списке и «Назначить». Удержание работает для громкости и яркости.</p>
<p id='irHw' style='color:#fa4;font-size:14px'></p>
<div class='settings-row'>
<button class='btn' type='button' id='irLearnBtn' onclick='irLearnToggle()'>Жду кнопку</button>
</div>
<p id='irLast' style='color:#aaa;font-size:15px'>Кнопка не нажата</p>
<div class='settings-row' style='display:block'>
<label class='settings-label'>Действие</label><br>
<select id='irAct' onchange='irActChanged()'></select>
</div>
<div class='settings-row' id='irStRow' style='display:none'>
<label class='settings-label'>Станция</label><br>
<select id='irStation'></select>
</div>
<button class='btn' type='button' onclick='irBind()'>Назначить на эту кнопку</button>
<div id='irMaps'></div>
</div>
<button class='btn' onclick='saveSettings()'>Save Settings</button>
<div class='ota-box'>
<h3>Firmware Update (OTA)</h3>
<p class='settings-hint'>Now running <b id='fwVer'>v{{FW}}</b>. This replaces only the program. WiFi, stations, alarm, MQTT, weather, wallpaper and volume stay.</p>
<p style='color:#aaa;font-size:14px'>Stop playback. Use the file <b>NecRadio.ino.bin</b> from Export compiled Binary. Do not use Erase Flash. First install of this OTA layout: USB once, then only the web.</p>
<input type='file' id='otaFile' accept='.bin'><br>
<button class='btn' onclick='startOta()'>Install update</button>
<div class='progress' id='otaProgress'>
<div class='progress-bar' id='otaBar' style='width:0%'>0%</div>
</div>
<p id='otaMsg' style='color:#aaa;font-size:14px'></p>
</div>
</div>
<div id='mg' style='display:none'>
<div class='src-power'><span>Audio</span><label class='switch'><input type='checkbox' class='pwr-any' onchange='setSrc("any",this.checked)'><span class='slider-sw'></span></label></div>
<div class='settings-box'>
<h3>Search stations (Radio Browser)</h3>
<input type='text' id='rbCountry' list='rbCountries' placeholder='Country, e.g. Portugal or PT'>
<datalist id='rbCountries'>
<option value='Portugal'><option value='Russia'><option value='Romania'><option value='Moldova'>
<option value='Italy'><option value='Germany'><option value='France'><option value='Ukraine'>
<option value='Spain'><option value='United Kingdom'><option value='United States'><option value='Poland'>
<option value='Netherlands'><option value='Belgium'><option value='Austria'><option value='Greece'>
<option value='Turkey'><option value='Brazil'><option value='Canada'><option value='Australia'>
</datalist>
<select id='rbTag'>
<option value=''>All genres</option>
<option value='pop'>Pop</option>
<option value='rock'>Rock</option>
<option value='jazz'>Jazz</option>
<option value='classical'>Classical</option>
<option value='news'>News</option>
<option value='talk'>Talk</option>
<option value='dance'>Dance</option>
<option value='electronic'>Electronic</option>
<option value='hits'>Hits</option>
<option value='oldies'>Oldies</option>
<option value='folk'>Folk</option>
<option value='metal'>Metal</option>
<option value='hip hop'>Hip hop</option>
<option value='blues'>Blues</option>
<option value='reggae'>Reggae</option>
<option value='latin'>Latin</option>
<option value='country'>Country</option>
<option value='chillout'>Chillout</option>
</select>
<button class='btn' onclick='rbSearch()'>Search</button>
<button class='btn-sm' onclick='rbPage(-1)'>&lt;&lt; Prev</button>
<button class='btn-sm' onclick='rbPage(1)'>Next &gt;&gt;</button>
<button class='btn' onclick='rbAddSelected()'>Add selected to my list</button>
<p class='settings-hint' id='rbHint'>Type a country. Genre empty = all stations of that country. Scroll or Next for more. Ticks stay while you page.</p>
<div id='rbList' style='max-height:380px;overflow:auto' onscroll='rbOnScroll()'></div>
</div>
<h3>Add Station</h3>
<input id='nName' placeholder='Station Name'><br>
<input id='nUrl' placeholder='Stream URL'><br>
<input id='nLogo' placeholder='Logo URL (optional, http/https)'><br>
<button class='btn-sm' onclick='addSt()'>ADD</button>
<hr style='border-color:#ff8c00'>
<h3>Stations</h3>
<div id='mgList'>Loading...</div>
<hr style='border-color:#ff8c00'>
<button class='btn' onclick='saveMyStations()'>Сохранить мои станции</button>
<p class='settings-hint'>Станет новым дефолтом на радио (Reset to Preset). Скачается preset_stations.txt — сохрани его в папку data проекта, чтобы прошивка тоже брала этот список.</p>
<button class='btn' onclick='document.getElementById("stFile").click()'>Выбрать файл со списком станций</button>
<input id='stFile' type='file' accept='.txt,text/plain' style='display:none' onchange='importStations(this)'>
<p class='settings-hint'>Формат как preset_stations.txt: имя, URL, логотип. Текущий список в Manage будет заменён.</p>
<button class='btn btn-del' onclick='resetPreset()'>Reset to Preset File</button>
</div>
<div id='wf' style='display:none'>
<div class='src-power'><span>Audio</span><label class='switch'><input type='checkbox' class='pwr-any' onchange='setSrc("any",this.checked)'><span class='slider-sw'></span></label></div>
<div class='wifi-box'>
<h3>WiFi Settings</h3>
<div class='wifi-info' id='wifiInfo'>Loading...</div>
<hr style='border-color:#ff8c00;margin:15px 0'>
<h3>Reconfigure WiFi</h3>
<p style='color:#aaa;font-size:14px'>Enter new WiFi credentials to switch networks.</p>
<input id='wfSsid' placeholder='New WiFi SSID'><br>
<input id='wfPass' type='password' placeholder='New WiFi Password'><br>
<button class='btn btn-wifi' onclick='saveWifi()'>Save &amp; Reboot</button>
<hr style='border-color:#ff8c00;margin:15px 0'>
<h3>Reset to Setup Mode</h3>
<button class='btn btn-del' onclick='resetWifi()'>Reset WiFi &amp; Reboot</button>
</div>
</div>
<div id='mq' style='display:none'>
<div class='src-power'><span>Audio</span><label class='switch'><input type='checkbox' class='pwr-any' onchange='setSrc("any",this.checked)'><span class='slider-sw'></span></label></div>
<div class='mqtt-box'>
<h3>MQTT Settings (Home Assistant)</h3>
<div class='mqtt-status' id='mqttStatus'>Loading...</div>
<input id='mBroker' placeholder='MQTT Broker IP (e.g. 192.168.1.50)'><br>
<input id='mPort' placeholder='Port (default 1883)' value='1883'><br>
<input id='mUser' placeholder='Username (optional)'><br>
<input id='mPass' type='password' placeholder='Password (optional)'><br>
<button class='btn' onclick='saveMqtt()'>Save MQTT Settings</button>
<br><br>
<button class='btn btn-wifi' onclick='sendDiscovery()'>Send Discovery (Re-register in HA)</button>
<p style='margin-top:12px;opacity:.85'>Ищи устройство в HA: Settings → Devices &amp; Services → MQTT → Devices (NecRadio). Нужна интеграция MQTT, не только Mosquitto.</p>
</div>
</div>
</div>
<script>
function showTab(t){
 document.getElementById('tab-ctrl').className='tab';
 document.getElementById('tab-sd').className='tab';
 document.getElementById('tab-dlna').className='tab';
 document.getElementById('tab-fm').className='tab';
 document.getElementById('tab-bt').className='tab';
 document.getElementById('tab-clk').className='tab';
 document.getElementById('tab-set').className='tab';
 document.getElementById('tab-mg').className='tab';
 document.getElementById('tab-wf').className='tab';
 document.getElementById('tab-mq').className='tab';
 document.getElementById('tab-'+t).className='tab active';
 document.getElementById('ctrl').style.display=t==='ctrl'?'block':'none';
 document.getElementById('sd').style.display=t==='sd'?'block':'none';
 document.getElementById('dlna').style.display=t==='dlna'?'block':'none';
 document.getElementById('fm').style.display=t==='fm'?'block':'none';
 document.getElementById('bt').style.display=t==='bt'?'block':'none';
 document.getElementById('clk').style.display=t==='clk'?'block':'none';
 document.getElementById('set').style.display=t==='set'?'block':'none';
 document.getElementById('mg').style.display=t==='mg'?'block':'none';
 document.getElementById('wf').style.display=t==='wf'?'block':'none';
 document.getElementById('mq').style.display=t==='mq'?'block':'none';
 if(t==='ctrl')loadSt();
 if(t==='sd')loadSd();
 if(t==='dlna')loadDlna();
 if(t==='fm')refreshFm();
 if(t==='bt')refreshBt();
 if(t==='clk')loadClock();
 if(t==='mg'){loadSt();loadRb();}
 if(t==='set'){loadSettings();irStart();}
 else irStop();
 if(t==='wf')refresh();
 if(t==='mq')refreshMqtt();
}
function cmd(c){fetch('/'+c).then(r=>r.text()).then(()=>refresh());}
function setSrc(src,on){fetch('/srcpower?src='+encodeURIComponent(src)+'&on='+(on?1:0)).then(()=>refresh());}
function applySrcSwitches(d){
 var p=!!d.playing,s=d.source||'stream';
 var any=p||!!d.fmOn||!!d.btOn;
 function set(id,on){var e=document.getElementById(id);if(e&&document.activeElement!==e)e.checked=!!on;}
 set('pwr-st',p&&s==='stream');
 set('pwr-sd',p&&s==='sd');
 set('pwr-dlna',p&&s==='dlna');
 set('pwr-fm',!!d.fmOn);
 set('pwr-bt',!!d.btOn);
 document.querySelectorAll('.pwr-any').forEach(function(e){if(document.activeElement!==e)e.checked=any;});
}
function fmFmt(raw){return (raw/100).toFixed(2);}
function refreshFm(){
 fetch('/api/fm').then(r=>r.json()).then(d=>{
  document.getElementById('fmFreq').textContent=d.freq+' MHz';
  document.getElementById('fmRds').textContent=d.scanning?('SCAN '+((d.scan&&d.scan.length)||0)):(d.rds||'(no RDS)');
  var st=d.present?(d.on?'ON':'OFF'):'MODULE NOT FOUND';
  if(d.present)st+=' | '+(d.stereo?'STEREO':'MONO')+' | RSSI '+d.rssi;
  if(d.scanning)st+=' | scanning';
  document.getElementById('fmMeta').textContent='RDA5807M';
  document.getElementById('fmStatus').innerHTML='<b>'+st+'</b>';
  if(typeof d.vol==='number'){
   var vf=document.getElementById('fmVolFill');
   if(vf){vf.style.width=d.vol+'%';vf.textContent=d.vol+'%';}
   var vs=document.getElementById('fmVolSlider');
   if(vs&&document.activeElement!==vs){vs.value=d.vol;document.getElementById('fmVolVal').textContent=d.vol+'%';}
  }
  var sl=document.getElementById('fmSlider');
  if(sl&&d.freqRaw){sl.value=d.freqRaw;document.getElementById('fmSlideVal').textContent=d.freq;}
  var fv='',favs=d.favs||[];
  if(!favs.length)fv='No favorites. Tune a station and press STAR.';
  else favs.forEach(function(f,i){
   var on=i===d.favIndex;
   fv+='<div class="station-card'+(on?' current':'')+'"><b>'+fmFmt(f.f)+'</b> '+ (f.n||'') +
    ' <button class="btn-sm" onclick="fetch(\'/fmfav?i='+i+'\').then(()=>refreshFm())">PLAY</button>'+
    ' <button class="btn-sm btn-del" onclick="fetch(\'/fmfavdel?i='+i+'\').then(()=>refreshFm())">DEL</button></div>';
  });
  document.getElementById('fmFavs').innerHTML=fv;
  var sc='',scan=d.scan||[];
  if(!scan.length)sc=d.scanning?'Scanning...':'Press SCAN';
  else scan.forEach(function(f,i){
   sc+='<div class="station-card"><b>'+fmFmt(f)+'</b> MHz '+
    '<button class="btn-sm" onclick="fetch(\'/fmscango?i='+i+'\').then(()=>refreshFm())">TUNE</button>'+
    '<button class="btn-sm" onclick="fetch(\'/fmscango?i='+i+'\').then(()=>fetch(\'/fmstar\').then(()=>refreshFm()))">STAR</button></div>';
  });
  document.getElementById('fmScan').innerHTML=sc;
 });
}
function fmSlideLive(){
 var v=document.getElementById('fmSlider').value;
 document.getElementById('fmSlideVal').textContent=fmFmt(v);
}
function fmSlide(){
 var v=document.getElementById('fmSlider').value;
 fetch('/fm?freq='+fmFmt(v)).then(()=>setTimeout(refreshFm,400));
}
function fmStep(s){fetch('/fm?step='+s).then(()=>setTimeout(refreshFm,300));}
function fmSeek(d){fetch('/fmseek?d='+d).then(()=>setTimeout(refreshFm,800));}
function fmVolLive(){
 var v=document.getElementById('fmVolSlider').value;
 document.getElementById('fmVolVal').textContent=v+'%';
}
function fmVolSlide(){
 var v=document.getElementById('fmVolSlider').value;
 fetch('/vol?v='+v).then(()=>setTimeout(refreshFm,200));
}
function fmScan(){fetch('/fmscan').then(()=>setTimeout(refreshFm,400));}
function btCmd(c){fetch('/btcmd?c='+c).then(()=>setTimeout(refreshBt,300));}
function refreshBt(){
 fetch('/api/bt').then(r=>r.json()).then(d=>{
  document.getElementById('btState').textContent=d.status||'BT';
  document.getElementById('btPhone').textContent=d.phone||(d.connected?'Connected':(d.present?'Waiting for phone':'NO MODULE'));
  var tr='';
  if(d.artist)tr+=d.artist+' - ';
  tr+=d.title||'Play from phone';
  document.getElementById('btTrack').textContent=tr;
  var st=d.present?(d.on?'ON':'OFF'):'SECOND ESP32 NOT FOUND';
  if(d.connected)st+=' | connected';
  if(d.playing)st+=' | playing';
  document.getElementById('btStatus').innerHTML='<b>'+st+'</b>';
 }).catch(function(){});
}
function volUp(){fetch('/vol?d=up').then(r=>r.text()).then(()=>refresh());}
function volDown(){fetch('/vol?d=down').then(r=>r.text()).then(()=>refresh());}
function applyFw(fw){
 if(!fw)return;
 var lab='NecRadio v'+fw;
 document.title=lab;
 var h=document.getElementById('fwHead');
 if(h)h.textContent=lab;
 var fv=document.getElementById('fwVer');
 if(fv)fv.textContent='v'+fw;
}
var saverOn=false,wakeAt=0;
function webWake(){
 var t=Date.now();
 if(t-wakeAt<800) return;
 wakeAt=t;
 fetch('/wake').catch(function(){});
}
document.addEventListener('pointerdown',webWake);
document.addEventListener('keydown',webWake);
document.addEventListener('mousemove',function(){ if(saverOn) webWake(); });
function refresh(){
 fetch('/status').then(r=>r.json()).then(d=>{
  saverOn=!!d.saver;
  applyFw(d.fw);
  applySrcSwitches(d);
  var s='<b>'+(d.station||'')+'</b>';
  var kb=/(\d+)\s*kbps/.exec(d.media||'');
  if(d.codec)s+=' <span style="color:#ff8c00">['+d.codec+']'+(kb?' '+kb[1]+' kbps':'')+'</span>';
  s+='<br>'+(d.playing?'Playing':'Stopped')+' | IP: '+(d.ip||'');
  if(d.mqtt)s+=' | MQTT: '+d.mqtt;
  if(d.mqttErr&&d.mqtt!=='on')s+=' '+d.mqttErr;
  if(d.source)s+=' | Src: '+d.source;
  document.getElementById('status').innerHTML=s;
  var vf=document.getElementById('volfill');
  if(vf){vf.style.width=d.vol+'%';vf.textContent=d.vol+'%';}
  var np='';
  if(d.artist)np+=d.artist+' - ';
  np+=d.title||d.station||'';
  var npe=document.getElementById('nowplaying');
  if(npe)npe.textContent=np;
  var lg=document.getElementById('webLogo');
  if(lg){
   if(d.logo){
    if(lg.getAttribute('data-u')!==d.logo){lg.src=d.logo;lg.setAttribute('data-u',d.logo);}
    lg.style.display='block';
   }else{
    lg.removeAttribute('src');lg.removeAttribute('data-u');lg.style.display='none';
   }
  }
  var wi=document.getElementById('wifiInfo');
  if(wi)wi.innerHTML='<b>SSID:</b> '+(d.ssid||'')+'<br><b>IP:</b> '+(d.ip||'')+'<br><b>Signal:</b> '+(d.rssi||'')+' dBm';
  var wt=document.getElementById('web-time');
  if(wt&&d.time)wt.textContent=d.time;
  var wd=document.getElementById('web-date');
  if(wd&&d.date)wd.textContent=d.date;
  var wz=document.getElementById('web-tz');
  if(wz&&d.tz)wz.textContent='TZ: '+d.tz;
  if(d.debug)document.getElementById('debugDebug').textContent='debug: '+d.debug;
  if(d.lasthost)document.getElementById('debugLasthost').textContent='lasthost: '+d.lasthost;
  if(d.freeheap)document.getElementById('debugHeap').textContent='freeheap: '+d.freeheap+' bytes';
  if(d.freepsram)document.getElementById('debugPsram').textContent='freepsram: '+d.freepsram+' bytes';
  var dc=document.getElementById('debugCrash'); if(dc) dc.textContent=d.crash||'reset: (none)';
  var cn=document.getElementById('crashNote'); if(cn) cn.textContent=d.crash||'';
  if(d.weatherText){
   var we=document.getElementById('weatherText');
   if(we)we.textContent=d.weatherText;
  }
  var tfm=document.getElementById('tab-fm');
  if(tfm) tfm.style.display=(d.fmEnabled===false)?'none':'';
  var tbt=document.getElementById('tab-bt');
  if(tbt) tbt.style.display=(d.btEnabled===false)?'none':'';
 }).catch(function(){});
}
function refreshMqtt(){
 fetch('/mqttstatus').then(r=>r.json()).then(d=>{
  var el=document.getElementById('mqttStatus');
  if(d.enabled&&d.connected){
   el.className='mqtt-status mqtt-on';
   el.textContent='CONNECTED to '+d.broker+':'+d.port+(d.discovery?' — discovery sent':' — sending discovery...');
  }else if(d.enabled){
   el.className='mqtt-status mqtt-off';
   el.textContent='DISCONNECTED '+d.broker+':'+d.port+(d.error?(' — '+d.error):'');
  }else{
   el.className='mqtt-status mqtt-off';
   el.textContent='MQTT NOT CONFIGURED';
  }
  if(d.broker)document.getElementById('mBroker').value=d.broker;
  if(d.port)document.getElementById('mPort').value=d.port;
  if(d.user)document.getElementById('mUser').value=d.user;
 });
}
function saveMqtt(){
 var b=document.getElementById('mBroker').value;
 var p=document.getElementById('mPort').value;
 var u=document.getElementById('mUser').value;
 var pa=document.getElementById('mPass').value;
 if(!b)return;
 fetch('/mqttsave?broker='+encodeURIComponent(b)+'&port='+encodeURIComponent(p)+'&user='+encodeURIComponent(u)+'&pass='+encodeURIComponent(pa)).then(()=>{
  alert('MQTT settings saved! Reconnecting...');
  setTimeout(refreshMqtt,2000);
 });
}
function sendDiscovery(){
 fetch('/mqttdiscovery').then(r=>r.text()).then(d=>{
  alert('Discovery sent! Check Home Assistant -> Settings -> Devices & Services -> MQTT');
 });
}
function loadSt(){
 fetch('/api/stations').then(r=>r.json()).then(d=>{
  var h='';
  for(var i=0;i<d.length;i++){
   var s=d[i];
   if(s.url && s.url.startsWith('sd:'))continue;
   var cls='station-card';
   if(s.current)cls+=' current';
   if(s.playing)cls+=' playing';
   h+='<div class="'+cls+'" onclick="playSt('+s.idx+')">';
   if(s.playing)h+='<span class="badge">PLAYING</span>';
   if(s.logo)h+='<img class="mg-logo" src="'+s.logo+'" alt="">';
   h+='<b>'+s.name+'</b></div>';
  }
  if(document.getElementById('stList'))document.getElementById('stList').innerHTML=h;
  if(document.getElementById('mgList')){
   var m='',vis=[];
   for(var i=0;i<d.length;i++){if(!(d[i].url&&d[i].url.startsWith('sd:')))vis.push(d[i].idx);}
   for(var i=0;i<d.length;i++){
    var s=d[i];
    if(s.url && s.url.startsWith('sd:'))continue;
    var k=vis.indexOf(s.idx),up=k>0?vis[k-1]:-1,dn=k<vis.length-1?vis[k+1]:-1;
    m+='<div class="station-card'+(s.idx===mgSel?' current':'')+'" id="mgc'+s.idx+'">';
    m+='<div style="float:right;text-align:right">';
    m+='<button class="btn-sm" title="Вверх" '+(up<0?'disabled style="opacity:.3"':'')+' onclick="mvSt('+s.idx+','+up+')">&#9650;</button> ';
    m+='<button class="btn-sm" title="Вниз" '+(dn<0?'disabled style="opacity:.3"':'')+' onclick="mvSt('+s.idx+','+dn+')">&#9660;</button>';
    m+='</div>';
    if(s.logo)m+='<img class="mg-logo" src="'+escA(s.logo)+'" alt="">';
    m+='<span style="opacity:.6">'+(k+1)+'.</span> <b>'+escH(s.name)+'</b><br><small style="word-break:break-all">'+escH(s.url)+'</small>';
    m+='<div id="mge'+s.idx+'" style="display:none;margin-top:8px">';
    m+='<input id="en'+s.idx+'" value="'+escA(s.name)+'" placeholder="Название">';
    m+='<input id="eu'+s.idx+'" value="'+escA(s.url)+'" placeholder="URL потока">';
    m+='<button class="btn-sm" onclick="saveEdit('+s.idx+')">Сохранить</button> ';
    m+='<button class="btn-sm" style="background:#555;color:#fff" onclick="togEdit('+s.idx+')">Отмена</button>';
    m+='</div>';
    m+='<div style="margin-top:8px"><button class="btn-sm" onclick="togEdit('+s.idx+')">Изменить</button> ';
    m+='<button class="btn-sm btn-del" onclick="delSt('+s.idx+')">DELETE</button></div>';
    m+='<input placeholder="Logo URL" value="'+escA(s.logo||'')+'" id="lg'+s.idx+'" onclick="event.stopPropagation()">';
    m+='<button class="btn-sm" onclick="saveLogo('+s.idx+')">Save logo</button>';
    m+='</div>';
   }
   document.getElementById('mgList').innerHTML=m;
   if(mgSel>=0){var c=document.getElementById('mgc'+mgSel);if(c&&c.scrollIntoView)c.scrollIntoView({block:'nearest'});}
  }
 });
}
function loadSd(){
 fetch('/api/sdlist').then(r=>r.json()).then(d=>{
  var items=d.items||(Array.isArray(d)?d:[]);
  var h='';
  if(d.path)h+='<p style="color:#aaa;text-align:center">'+escH(d.path)+'</p>';
  if(items.length===0){
   h+='<p style="color:#aaa;text-align:center">Папок и файлов нет.</p>';
  }
  for(var i=0;i<items.length;i++){
   var s=items[i];
   h+='<div class="sd-card-item';
   if(s.playing)h+=' playing';
   h+='">';
   h+='<span class="badge-sd">'+(s.dir?'ПАПКА':(s.usb?'USB':'SD'))+'</span> ';
   if(s.playing)h+='<span class="badge">PLAYING</span> ';
   if(s.dir){
    h+='<div class="sd-item-info" onclick="openSd('+s.idx+')">';
    h+='<b>'+escH(s.name)+'</b></div>';
   }else{
    h+='<div class="sd-item-info" onclick="playSd('+s.idx+')">';
    h+='<b>'+escH(s.name)+'</b></div>';
    h+='<button class="btn-sm btn-del" onclick="deleteSd('+s.idx+')">DELETE</button>';
   }
   h+='</div>';
  }
  if(document.getElementById('sdList'))document.getElementById('sdList').innerHTML=h;
 });
}
function uploadSd(){
 var files=document.getElementById('sdUpload').files;
 if(!files||files.length===0){alert('Select files first');return;}
 var prog=document.getElementById('uploadProgress');
 var bar=document.getElementById('uploadBar');
 var msg=document.getElementById('uploadMsg');
 prog.style.display='block';
 var done=0;
 var total=files.length;
 function showErr(text){
  msg.style.color='#ff6666';
  msg.textContent=text;
 }
 function uploadNext(){
  if(done>=total){
   bar.style.width='100%';
   bar.textContent='100%';
   msg.style.color='#33cc66';
   msg.textContent=total+' OK';
   setTimeout(loadSd,500);
   setTimeout(function(){prog.style.display='none';},3000);
   return;
  }
  var xhr=new XMLHttpRequest();
  xhr.open('POST','/sdupload',true);
  xhr.timeout=120000;
  xhr.upload.onprogress=function(e){
   if(!e.lengthComputable)return;
   var pct=Math.round(((done+(e.loaded/e.total))/total)*100);
   bar.style.width=pct+'%';
   bar.textContent=pct+'%';
  };
  xhr.onload=function(){
   var t=(xhr.responseText||'').replace(/^\s+|\s+$/g,'');
   if(xhr.status>=200&&xhr.status<300){
    done++;
    uploadNext();
   }else{
    showErr((t||('HTTP '+xhr.status))+' — '+files[done].name);
   }
  };
  xhr.onerror=function(){ showErr('Connection lost: '+files[done].name); };
  xhr.ontimeout=function(){ showErr('Connection lost: '+files[done].name); };
  var fd=new FormData();
  fd.append('file',files[done]);
  msg.style.color='#aaa';
  msg.textContent='Uploading: '+files[done].name;
  xhr.send(fd);
 }
 uploadNext();
}
function deleteSd(idx){
 if(!confirm('Delete this file from SD card?'))return;
 fetch('/sddelete?idx='+idx).then(r=>r.text()).then(t=>{
  loadSd();
 });
}
function rescanSd(){
 fetch('/sdrescan').then(r=>r.text()).then(()=>{loadSd();});
}
function playSd(idx){fetch('/playsd?idx='+idx).then(()=>{loadSd();refresh();});}
function openSd(idx){fetch('/sdopen?idx='+idx).then(()=>loadSd());}
var dlnaTimer=null;
function loadDlna(){
 fetch('/api/dlna').then(r=>r.json()).then(d=>{
  var st=document.getElementById('dlnaStatus');
  if(st)st.textContent=d.status||'';
  var h='';
  if(!d.list||d.list.length===0){
   h='<p style="color:#aaa;text-align:center">'+(d.searching?'Searching LAN...':'No server. Add NAS IP above, or Scan LAN.')+'</p>';
  }
  for(var i=0;i<(d.list||[]).length;i++){
   var s=d.list[i];
   h+='<div class="sd-card-item';
   if(s.playing)h+=' playing';
   h+='">';
   h+='<span class="badge-sd">'+(s.folder?'DIR':'FILE')+'</span> ';
   if(s.playing)h+='<span class="badge">PLAYING</span> ';
   h+='<div class="sd-item-info" onclick="openDlna('+s.idx+','+(s.folder?'true':'false')+')">';
   h+='<b>'+s.name+'</b>';
   h+='</div></div>';
  }
  var el=document.getElementById('dlnaList');
  if(el)el.innerHTML=h;
  var sh='';
  for(var j=0;j<(d.saved||[]).length;j++){
   var sv=d.saved[j];
   sh+='<div class="settings-row"><span class="settings-label" style="font-size:13px;word-break:break-all">'+sv.url+'</span>';
   sh+='<button class="btn-sm btn-del" onclick="delDlna('+sv.idx+')">DEL</button></div>';
  }
  var se=document.getElementById('dlnaSaved');
  if(se)se.innerHTML=sh;
  if(d.searching||d.busy){
   if(!dlnaTimer)dlnaTimer=setInterval(loadDlna,800);
  }else if(dlnaTimer){clearInterval(dlnaTimer);dlnaTimer=null;}
 }).catch(function(){});
}
function scanDlna(){fetch('/dlnascan').then(()=>loadDlna());}
function upDlna(){fetch('/dlnaup').then(()=>setTimeout(loadDlna,200));}
function addDlna(){
 var u=(document.getElementById('dlnaUrl').value||'').trim();
 if(!u){alert('Enter NAS IP or http://ip:8200');return;}
 fetch('/dlnaadd?url='+encodeURIComponent(u)).then(()=>{
  if(!dlnaTimer)dlnaTimer=setInterval(loadDlna,800);
  loadDlna();
 });
}
function delDlna(idx){fetch('/dlnadel?idx='+idx).then(()=>loadDlna());}
function openDlna(idx,folder){
 if(folder)fetch('/dlnaopen?idx='+idx).then(()=>setTimeout(loadDlna,400));
 else fetch('/dlnaplay?idx='+idx).then(()=>{loadDlna();refresh();});
}
function uploadBg(){
 var f=document.getElementById('bgFile').files[0];
 var msg=document.getElementById('bgMsg');
 if(!f){msg.textContent='Choose a PNG first';msg.style.color='#ff6666';return;}
 if(f.size>200000){msg.textContent='Max 200KB';msg.style.color='#ff6666';return;}
 var fd=new FormData();
 fd.append('file',f);
 msg.textContent='Uploading...';msg.style.color='#aaa';
 fetch('/bgupload',{method:'POST',body:fd}).then(r=>r.text()).then(t=>{
  if(t==='OK'){msg.textContent='Background applied';msg.style.color='#33cc66';}
  else{msg.textContent=t||'decode failed';msg.style.color='#ff6666';}
 }).catch(()=>{msg.textContent='Upload error';msg.style.color='#ff6666';});
}
function deleteBg(){
 fetch('/bgdelete').then(()=>{
  document.getElementById('bgMsg').textContent='Brown background';
  document.getElementById('bgMsg').style.color='#aaa';
 });
}
function showWebBg(){
 document.body.style.backgroundImage="url('/webbg.jpg?t="+Date.now()+"')";
 document.body.style.backgroundSize='cover';
 document.body.style.backgroundPosition='center';
 document.body.style.backgroundRepeat='no-repeat';
 document.body.style.backgroundAttachment='fixed';
}
function uploadWebBg(){
 var f=document.getElementById('webBgFile').files[0];
 var msg=document.getElementById('webBgMsg');
 if(!f){msg.textContent='Сначала выберите файл';msg.style.color='#ff6666';return;}
 if(f.size>180*1024){msg.textContent='Максимум 180 КБ';msg.style.color='#ff6666';return;}
 var fd=new FormData();
 fd.append('file',f);
 msg.textContent='Загрузка...';msg.style.color='#aaa';
 fetch('/webbgupload',{method:'POST',body:fd}).then(r=>r.text()).then(t=>{
  if(t==='OK'){msg.textContent='Фон обновлён';msg.style.color='#33cc66';showWebBg();}
  else{msg.textContent=t||'Не удалось';msg.style.color='#ff6666';}
 }).catch(function(){msg.textContent='Ошибка загрузки';msg.style.color='#ff6666';});
}
function resetWebBg(){
 fetch('/webbgreset').then(function(){
  document.getElementById('webBgMsg').textContent='Стандартный фон';
  document.getElementById('webBgMsg').style.color='#aaa';
  showWebBg();
 });
}
var irTimer=null,irLearnOn=false,irActs=[
 ['playpause','Вкл / выкл (play/pause)'],
 ['play','Включить (играть)'],
 ['stop','Выключить (стоп)'],
 ['next','Следующий'],
 ['prev','Предыдущий'],
 ['volup','Громкость +'],
 ['voldown','Громкость −'],
 ['mute','Без звука'],
 ['tab:main','Вкладка: главная'],
 ['tab:menu','Вкладка: меню вкладок'],
 ['tab:list','Вкладка: станции'],
 ['tab:sd','Вкладка: SD/USB'],
 ['tab:dlna','Вкладка: DLNA'],
 ['tab:fm','Вкладка: FM'],
 ['tab:bt','Вкладка: Bluetooth'],
 ['tab:clock','Вкладка: часы'],
 ['tab:weather','Вкладка: погода'],
 ['tab:search','Вкладка: поиск'],
 ['tab:nexttab','Следующая вкладка'],
 ['src:stream','Источник: интернет'],
 ['src:sd','Источник: SD/USB'],
 ['src:fm','Источник: FM'],
 ['src:bt','Источник: Bluetooth'],
 ['src:dlna','Источник: DLNA'],
 ['brightup','Яркость +'],
 ['brightdown','Яркость −'],
 ['station','Станция из списка']
];
function irActLabel(a){
 for(var i=0;i<irActs.length;i++) if(irActs[i][0]===a) return irActs[i][1];
 if(a&&a.indexOf('station:')===0) return 'Станция #'+a.slice(8);
 return a||'';
}
function irFillActs(){
 var s=document.getElementById('irAct');
 if(!s||s.options.length) return;
 for(var i=0;i<irActs.length;i++){
  var o=document.createElement('option');
  o.value=irActs[i][0]; o.text=irActs[i][1];
  s.appendChild(o);
 }
}
function irActChanged(){
 var r=document.getElementById('irStRow');
 if(r) r.style.display=(document.getElementById('irAct').value==='station')?'block':'none';
}
function irFillStations(d){
 var s=document.getElementById('irStation');
 if(!s) return;
 s.innerHTML='';
 for(var i=0;i<(d||[]).length;i++){
  if(d[i].url&&String(d[i].url).indexOf('sd:')===0) continue;
  var o=document.createElement('option');
  o.value=String(d[i].idx); o.text=d[i].name||('#'+d[i].idx);
  s.appendChild(o);
 }
}
function irDraw(d){
 var hw=document.getElementById('irHw');
 if(hw) hw.textContent=d.hw?('Пульт: GPIO'+(d.pin)+' (VS1838).'):'Пульт не в этой прошивке. Прошей с галкой ИК.';
 var btn=document.getElementById('irLearnBtn');
 irLearnOn=!!d.learn;
 if(btn) btn.textContent=irLearnOn?'Слушаю пульт… нажми ещё раз чтобы стоп':'Жду кнопку';
 var last=document.getElementById('irLast');
 if(last){
  if(d.lastOk) last.textContent='Кнопка: адрес '+d.lastAddr+'  код '+d.lastCmd+' (0x'+Number(d.lastCmd).toString(16).toUpperCase()+')';
  else last.textContent=irLearnOn?'Нажми кнопку на пульте…':'Кнопка не нажата';
 }
 var box=document.getElementById('irMaps');
 if(!box) return;
 var m=d.maps||[];
 if(!m.length){ box.innerHTML='<p class="settings-hint">Пока нет назначений. Если список пуст, работают стандартные кнопки пульта (громкость, next/prev, play).</p>'; return; }
 var h='';
 for(var i=0;i<m.length;i++){
  h+='<div class="settings-row"><span class="settings-label">код '+m[i].cmd+' → '+irActLabel(m[i].act)+'</span>';
  h+='<button class="btn btn-del" type="button" onclick="irDel('+m[i].i+')">Удалить</button></div>';
 }
 box.innerHTML=h;
}
function irPoll(){
 fetch('/api/ir').then(r=>r.json()).then(irDraw).catch(function(){});
}
function irStart(){
 irFillActs();
 fetch('/api/stations').then(r=>r.json()).then(irFillStations).catch(function(){});
 irPoll();
 if(irTimer) clearInterval(irTimer);
 irTimer=setInterval(irPoll,500);
}
function irStop(){
 if(irTimer){clearInterval(irTimer);irTimer=null;}
 if(irLearnOn) fetch('/api/irlearn?on=0');
}
function irLearnToggle(){
 fetch('/api/irlearn?on='+(irLearnOn?0:1)).then(r=>r.json()).then(irDraw);
}
function irBind(){
 fetch('/api/ir').then(r=>r.json()).then(d=>{
  if(!d.lastOk){alert('Сначала нажми «Жду кнопку», потом клавишу на пульте.');return;}
  var act=document.getElementById('irAct').value;
  if(act==='station'){
   var st=document.getElementById('irStation').value;
   if(st===''){alert('Нет станции в списке');return;}
   act='station:'+st;
  }
  fetch('/api/irbind?addr='+d.lastAddr+'&cmd='+d.lastCmd+'&act='+encodeURIComponent(act)).then(r=>r.json()).then(irDraw);
 });
}
function irDel(i){ fetch('/api/irdel?i='+i).then(r=>r.json()).then(irDraw); }
function loadSettings(){
 fetch('/api/settings').then(r=>r.json()).then(d=>{
  document.getElementById('autoplaySwitch').checked=d.autoplay;
  if(document.getElementById('bootHelloSwitch'))document.getElementById('bootHelloSwitch').checked=d.bootHello!==false;
  if(document.getElementById('hourChimeSwitch'))document.getElementById('hourChimeSwitch').checked=d.hourChime!==false;
  if(document.getElementById('dacBox')){
   document.getElementById('dacBox').style.display=d.i2sExtAvail?'block':'none';
   if(document.getElementById('dacSwitch'))document.getElementById('dacSwitch').checked=!!d.i2sExt;
  }
  document.getElementById('saverSwitch').checked=d.screensaver;
  if(document.getElementById('saverClock'))document.getElementById('saverClock').value=(d.saverClock!=null)?d.saverClock:60;
  if(document.getElementById('saverWx'))document.getElementById('saverWx').value=(d.saverWx!=null)?d.saverWx:20;
  applyFw(d.fw);
  if(document.getElementById('touchSwitch'))document.getElementById('touchSwitch').checked=d.touchUi!==false;
  if(document.getElementById('touchRotNow')){
   var q=(parseInt(d.touchRot,10)||0)&3;
   document.getElementById('touchRotNow').setAttribute('data-q',q);
   document.getElementById('touchRotNow').textContent=(q*90)+'\u00B0';
  }
  if(document.getElementById('dispRot180'))document.getElementById('dispRot180').checked=!!d.dispRot180;
  if(document.getElementById('touchMx'))document.getElementById('touchMx').checked=!!d.touchMx;
  if(document.getElementById('encSwap'))document.getElementById('encSwap').checked=!!d.encSwap;
  tcal('');
  if(document.getElementById('scrollWxSwitch'))document.getElementById('scrollWxSwitch').checked=d.scrollWx!==false;
  if(document.getElementById('scrollTrackSwitch'))document.getElementById('scrollTrackSwitch').checked=d.scrollTrack!==false;
  document.getElementById('bassSlider').value=d.bass;
  document.getElementById('midSlider').value=d.mid;
  document.getElementById('trebleSlider').value=d.treble;
  document.getElementById('brightnessSlider').value=d.brightness;
  document.getElementById('bassVal').textContent=d.bass+' dB';
  document.getElementById('midVal').textContent=d.mid+' dB';
  document.getElementById('trebleVal').textContent=d.treble+' dB';
  document.getElementById('brightnessVal').textContent=d.brightness+'%';
 });
 fetch('/api/weather').then(r=>r.json()).then(d=>{
  document.getElementById('weatherManual').checked=d.manual;
  document.getElementById('weatherLat').value=d.lat||'';
  document.getElementById('weatherLon').value=d.lon||'';
  document.getElementById('weatherCity').value=d.city||'';
  if(document.getElementById('weatherProvider'))document.getElementById('weatherProvider').value=d.provider||0;
  if(document.getElementById('weatherOwmKey'))document.getElementById('weatherOwmKey').value=d.owmkey||'';
 });
 Promise.all([fetch('/api/stations').then(r=>r.json()),fetch('/api/sdlist').then(r=>r.json()).catch(function(){return [];})]).then(function(arr){
  var d=arr[0], sd=arr[1]||[];
  if(sd.items)sd=sd.items;
  var sel=document.getElementById('autoplayStation');
  sel.innerHTML='';
  function addOpt(v,t){var o=document.createElement('option');o.value=v;o.text=t;sel.appendChild(o);}
  addOpt('fm','FM Radio');
  addOpt('bt','Bluetooth');
  addOpt('dlna','DLNA (last track)');
  for(var i=0;i<sd.length;i++){
   if(sd[i].dir)continue;
   addOpt('sd:'+(sd[i].path||''), 'SD: '+(sd[i].name||sd[i].path||('track '+i)));
  }
  for(var i=0;i<d.length;i++){
   if(d[i].url && d[i].url.startsWith('sd:'))continue;
   addOpt(String(d[i].idx), d[i].name);
  }
  fetch('/api/settings').then(r2=>r2.json()).then(s2=>{
   var src=parseInt(s2.autoplaySrc,10);
   if(src===2)sel.value='fm';
   else if(src===3)sel.value='bt';
   else if(src===4)sel.value='dlna';
   else if(src===1)sel.value='sd:'+(s2.autoplayUrl||'');
   else sel.value=String(s2.autoplayStation);
  });
 });
}
function saveWeather(){
 var m=document.getElementById('weatherManual').checked?1:0;
 var lat=document.getElementById('weatherLat').value;
 var lon=document.getElementById('weatherLon').value;
 var city=document.getElementById('weatherCity').value;
 var prov=document.getElementById('weatherProvider').value;
 var key=document.getElementById('weatherOwmKey')?document.getElementById('weatherOwmKey').value:'';
 fetch('/api/saveweather?manual='+m+'&lat='+encodeURIComponent(lat)+'&lon='+encodeURIComponent(lon)+'&city='+encodeURIComponent(city)+'&provider='+prov+'&owmkey='+encodeURIComponent(key)).then(()=>{
  alert('Weather settings saved! Fetching weather...');
  setTimeout(refresh,3000);
 });
}
function updateTone(){
 var b=document.getElementById('bassSlider').value;
 var m=document.getElementById('midSlider').value;
 var t=document.getElementById('trebleSlider').value;
 document.getElementById('bassVal').textContent=b+' dB';
 document.getElementById('midVal').textContent=m+' dB';
 document.getElementById('trebleVal').textContent=t+' dB';
 fetch('/api/tone?bass='+b+'&mid='+m+'&treble='+t);
}
function updateBrightness(){
 var v=document.getElementById('brightnessSlider').value;
 document.getElementById('brightnessVal').textContent=v+'%';
 fetch('/api/brightness?val='+v);
}
function testHourChime(){
 fetch('/api/hourchime').then(r=>{
  if(r.ok)alert('Playing time signal');
  else alert('No /mayak file on SD. Copy the mayak folder to the card root.');
 }).catch(()=>alert('Radio not reachable'));
}
function applyDac(){
 var dac=document.getElementById('dacSwitch')&&document.getElementById('dacSwitch').checked?1:0;
 fetch('/api/savesettings?i2sExt='+dac);
}
function applyTouch(){
 var tch=document.getElementById('touchSwitch')&&document.getElementById('touchSwitch').checked?1:0;
 fetch('/api/savesettings?touchUi='+tch);
}
function turnTouch90(){
 var el=document.getElementById('touchRotNow');
 var q=el?(parseInt(el.getAttribute('data-q'),10)||0):0;
 q=(q+1)&3;
 fetch('/api/savesettings?touchRot='+q).then(function(){
  if(!el)return;
  el.setAttribute('data-q',q);
  el.textContent=(q*90)+'\u00B0';
 });
}
function applyDispRot(){
 var v=document.getElementById('dispRot180')&&document.getElementById('dispRot180').checked?1:0;
 fetch('/api/savesettings?dispRot180='+v);
}
function applyTouchMx(){
 var v=document.getElementById('touchMx')&&document.getElementById('touchMx').checked?1:0;
 fetch('/api/savesettings?touchMx='+v);
}
function applyEncSwap(){
 var v=document.getElementById('encSwap')&&document.getElementById('encSwap').checked?1:0;
 fetch('/api/savesettings?encSwap='+v);
}
function saveSettings(){
 var ap=document.getElementById('autoplaySwitch').checked?1:0;
 var raw=document.getElementById('autoplayStation').value;
 var src='stream',st=0,sdpath='';
 if(raw==='fm')src='fm';
 else if(raw==='bt')src='bt';
 else if(raw==='dlna')src='dlna';
 else if(raw.indexOf('sd:')===0){src='sd';sdpath=raw.substring(3);}
 else st=raw;
 var bh=document.getElementById('bootHelloSwitch')&&document.getElementById('bootHelloSwitch').checked?1:0;
 var hc=document.getElementById('hourChimeSwitch')&&document.getElementById('hourChimeSwitch').checked?1:0;
 var sv=document.getElementById('saverSwitch').checked?1:0;
 var swx=document.getElementById('scrollWxSwitch').checked?1:0;
 var strk=document.getElementById('scrollTrackSwitch').checked?1:0;
 var dac=document.getElementById('dacSwitch')&&document.getElementById('dacSwitch').checked?1:0;
 var tch=document.getElementById('touchSwitch')&&document.getElementById('touchSwitch').checked?1:0;
 fetch('/api/savesettings?autoplay='+ap+'&src='+src+'&station='+st+'&sdpath='+encodeURIComponent(sdpath)+'&bootHello='+bh+'&hourChime='+hc+'&screensaver='+sv+'&saverClock='+Math.max(5,Math.min(3600,parseInt(document.getElementById('saverClock').value)||60))+'&saverWx='+Math.max(0,Math.min(600,parseInt((document.getElementById('saverWx').value===''?'20':document.getElementById('saverWx').value))||0))+'&scrollWx='+swx+'&scrollTrack='+strk+'&i2sExt='+dac+'&touchUi='+tch).then(()=>{
  alert('Settings saved!');
 });
}
function startOta(){
 var fileInput=document.getElementById('otaFile');
 var file=fileInput.files[0];
 if(!file){alert('Select a .bin file first');return;}
 if(!file.name.endsWith('.bin')){alert('Please select a .bin file');return;}
 var prog=document.getElementById('otaProgress');
 var bar=document.getElementById('otaBar');
 var msg=document.getElementById('otaMsg');
 prog.style.display='block';
 bar.style.width='0%';
 bar.textContent='0%';
 msg.textContent='Uploading firmware...';
 msg.style.color='#aaa';
 var xhr=new XMLHttpRequest();
 xhr.open('POST','/update',true);
 xhr.setRequestHeader('Content-Type','application/octet-stream');
 xhr.upload.onprogress=function(e){
  if(e.lengthComputable){
   var pct=Math.round((e.loaded/e.total)*100);
   bar.style.width=pct+'%';
   bar.textContent=pct+'%';
  }
 };
 xhr.onload=function(){
  if(xhr.status==200){
   bar.style.width='100%';
   bar.textContent='Done!';
   msg.textContent='Update complete! Rebooting...';
   msg.style.color='#33cc66';
   document.body.innerHTML='<h1 style="color:#ff8c00;text-align:center;margin-top:100px">Update complete! Rebooting...<br>Please wait 30 seconds.</h1>';
  }else{
   msg.textContent='Update failed: '+xhr.responseText;
   msg.style.color='#ff6666';
  }
 };
 xhr.onerror=function(){
  msg.textContent='Network error during update';
  msg.style.color='#ff6666';
 };
 xhr.send(file);
}
var alDaysMask=31;
var clkBase=null,clkAt=0,clkTimer=null,clkEdited=false;
function clkPad(n){return ('0'+n).slice(-2);}
/* device time from /api/clock; then ticks locally, re-read every 30 s while the tab is open */
function fillClockTime(d){
 tzFill(d);
 var hint=document.getElementById('clkSyncHint');
 var src=['не задано','интернет (NTP)','установлено вручную'][d.timeSrc|0]||'';
 if(hint){
  hint.textContent=d.synced?('Источник: '+src):'Время не задано — нажмите кнопку ниже или дождитесь NTP';
  hint.style.color=d.synced?'':'#ff6666';
 }
 clkBase=d.y?new Date(d.y,d.mo-1,d.d,d.hh,d.mm,d.ss):null;
 clkAt=Date.now();
 clkTick();
 if(!clkEdited){
  var t=clkBase||new Date();
  document.getElementById('clkDate').value=t.getFullYear()+'-'+clkPad(t.getMonth()+1)+'-'+clkPad(t.getDate());
  document.getElementById('clkTime').value=clkPad(t.getHours())+':'+clkPad(t.getMinutes())+':'+clkPad(t.getSeconds());
 }
 if(!clkTimer)clkTimer=setInterval(function(){
  var tab=document.getElementById('clk');
  if(!tab||tab.style.display==='none'){clearInterval(clkTimer);clkTimer=null;return;}
  clkTick();
  if(Date.now()-clkAt>30000)fetch('/api/clock').then(r=>r.json()).then(fillClockTime).catch(function(){});
 },1000);
}
function clkTick(){
 var a=document.getElementById('clkNow'),b=document.getElementById('clkNowDate');
 if(!a||!b)return;
 if(!clkBase){a.textContent='--:--:--';b.textContent='--.--.----';return;}
 var t=new Date(clkBase.getTime()+(Date.now()-clkAt));
 var wd=['вс','пн','вт','ср','чт','пт','сб'][t.getDay()];
 a.textContent=clkPad(t.getHours())+':'+clkPad(t.getMinutes())+':'+clkPad(t.getSeconds());
 b.textContent=wd+', '+clkPad(t.getDate())+'.'+clkPad(t.getMonth()+1)+'.'+t.getFullYear();
}
var tzLoaded=false;
function tzFill(d){
 var sel=document.getElementById('clkTz');if(!sel)return;
 var set=function(){
  sel.value=d.tzManual?d.tz:'auto';
  var h=document.getElementById('clkTzHint');
  if(h)h.textContent=d.tzManual?('Выбран вручную: '+d.tz):('Определён по IP: '+(d.tz||'?')+'. Без интернета остаётся последний найденный.');
 };
 if(tzLoaded){set();return;}
 fetch('/api/tzlist').then(r=>r.json()).then(l=>{
  l.forEach(function(z){var o=document.createElement('option');o.value=z;o.textContent=z;sel.appendChild(o);});
  tzLoaded=true;set();
 }).catch(function(){});
}
function saveTz(){
 var v=document.getElementById('clkTz').value;
 fetch('/api/tzset?name='+encodeURIComponent(v)).then(r=>{
  if(!r.ok)return r.text().then(t=>{throw t;});
  return r.json();
 }).then(d=>{fillClockTime(d);alert(v==='auto'?'Часовой пояс: авто по IP':'Часовой пояс: '+v);})
 .catch(e=>alert('Не применено: '+e));
}
function clkSend(y,mo,d,hh,mm,ss,msg){
 return fetch('/api/clockset?y='+y+'&mo='+mo+'&d='+d+'&hh='+hh+'&mm='+mm+'&ss='+ss).then(r=>{
  if(!r.ok)return r.text().then(t=>{throw t;});
  return r.json();
 }).then(d=>{
  clkEdited=false;
  fillClockTime(d);
  alert(msg);
 }).catch(e=>alert('Время не установлено: '+e));
}
function clockFromDevice(){
 var t=new Date();
 clkSend(t.getFullYear(),t.getMonth()+1,t.getDate(),t.getHours(),t.getMinutes(),t.getSeconds(),
  'Время взято с этого устройства: '+t.toLocaleString());
}
function saveClockTime(){
 var dv=document.getElementById('clkDate').value,tv=document.getElementById('clkTime').value;
 if(!dv||!tv){alert('Укажите дату и время');return;}
 var ds=dv.split('-'),ts=tv.split(':');
 clkSend(+ds[0],+ds[1],+ds[2],+ts[0],+ts[1],+(ts[2]||0),'Часы установлены');
}

function loadClock(){
 fetch('/api/stations').then(r=>r.json()).then(st=>{
  var sel=document.getElementById('alSt');
  if(!sel)return;
  sel.innerHTML='';
  st.forEach(function(s){
   sel.innerHTML+='<option value="'+s.idx+'">'+s.name+'</option>';
  });
  return fetch('/api/clock');
 }).then(r=>r.json()).then(d=>{
  document.getElementById('alOn').checked=d.alarmOn;
  document.getElementById('alH').value=d.alarmH;
  document.getElementById('alM').value=d.alarmM;
  document.getElementById('alOffOn').checked=!!d.alarmOffOn;
  document.getElementById('alOffH').value=d.alarmOffH;
  document.getElementById('alOffM').value=d.alarmOffM;
  document.getElementById('alVol').value=d.alarmVol;
  document.getElementById('alVolVal').textContent=d.alarmVol+'%';
  document.getElementById('alSt').value=d.alarmSt;
  alDaysMask=d.alarmDays|0;
  renderAlDays();
  chFill(d);
  clkEdited=false;
  fillClockTime(d);
 });
 ['clkDate','clkTime'].forEach(function(id){var e=document.getElementById(id);if(e)e.oninput=function(){clkEdited=true;};});
 document.getElementById('alVol').oninput=function(){
  document.getElementById('alVolVal').textContent=this.value+'%';
 };
}
function chFill(d){
 var f=document.getElementById('chFrom'),t=document.getElementById('chTo');
 if(!f||!t)return;
 if(!f.options.length){
  for(var i=0;i<24;i++){
   var s=(i<10?'0':'')+i+':00';
   f.innerHTML+='<option value="'+i+'">'+s+'</option>';
   t.innerHTML+='<option value="'+i+'">'+s+'</option>';
  }
 }
 var from=(d.chimeFrom!=null)?d.chimeFrom:7,to=(d.chimeTo!=null)?d.chimeTo:21;
 document.getElementById('chOn').checked=d.chimeOn!==false;
 document.getElementById('ch24').checked=(from===0&&to===23);
 f.value=from;t.value=to;
 chUpd();
}
function chUpd(){
 var all=document.getElementById('ch24').checked;
 var f=document.getElementById('chFrom'),t=document.getElementById('chTo');
 f.disabled=all;t.disabled=all;
 var a=+f.value,b=+t.value,p=function(x){return (x<10?'0':'')+x+':00';};
 var h=document.getElementById('chHint');
 if(all)h.textContent='Каждый час, круглосуточно';
 else if(a<=b)h.textContent='Каждый час с '+p(a)+' до '+p(b);
 else h.textContent='Каждый час с '+p(a)+' до '+p(b)+' (через полночь)';
}
function saveChime(){
 var on=document.getElementById('chOn').checked?1:0;
 var all=document.getElementById('ch24').checked;
 var f=all?0:document.getElementById('chFrom').value;
 var t=all?23:document.getElementById('chTo').value;
 fetch('/api/alarmsave?chon='+on+'&chf='+f+'&cht='+t).then(r=>{
  if(!r.ok)throw new Error(r.status);
  var hs=document.getElementById('hourChimeSwitch');if(hs)hs.checked=!!on;
  alert('Сохранено');
  loadClock();
 }).catch(e=>alert('Не сохранено: '+e));
}
function renderAlDays(){
 var names=['Mo','Tu','We','Th','Fr','Sa','Su'];
 var h='';
 for(var i=0;i<7;i++){
  var on=(alDaysMask>>i)&1;
  h+='<button class="btn-sm" style="margin:4px;background:'+(on?'#ff8c00':'#2a1a10')+'" onclick="togDay('+i+')">'+names[i]+'</button>';
 }
 document.getElementById('alDaysBtns').innerHTML=h;
}
function togDay(i){alDaysMask^=(1<<i);renderAlDays();}
function saveAlarm(){
 var on=document.getElementById('alOn').checked?1:0;
 var h=document.getElementById('alH').value;
 var m=document.getElementById('alM').value;
 var v=document.getElementById('alVol').value;
 var st=document.getElementById('alSt').value;
 var offon=document.getElementById('alOffOn').checked?1:0;
 var oh=document.getElementById('alOffH').value;
 var om=document.getElementById('alOffM').value;
 fetch('/api/alarmsave?on='+on+'&h='+h+'&m='+m+'&vol='+v+'&st='+st+'&days='+alDaysMask+'&offon='+offon+'&oh='+oh+'&om='+om).then(()=>loadClock());
}
function loadRb(done){
 fetch('/api/clock').then(r=>r.json()).then(d=>{
  var hint=document.getElementById('rbHint');
  if(hint)hint.textContent=(d.rbStatus||'')+'  selected '+(d.rbPick||0);
  var html='';
  (d.results||[]).forEach(function(x,i){
   html+='<div class="station-card" style="border-color:'+(x.picked?'#ff8c00':'transparent')+'">';
   html+='<label><input type="checkbox" '+(x.picked?'checked':'')+' onchange="rbMark('+i+')"> '+x.name+'</label></div>';
  });
  if(!html) html='<p style="color:#aaa;text-align:center">'+(d.rbBusy?'Searching...':(d.rbStatus||'No results'))+'</p>';
  var list=document.getElementById('rbList');
  if(list){
   var keep=list.scrollTop;
   list.innerHTML=html;
   if(!window.rbJumpTop)list.scrollTop=keep;
   window.rbJumpTop=false;
  }
  if(done)done(d);
 });
}
function rbPoll(){
 var n=0;
 var t=setInterval(function(){
  n++;
  loadRb(function(d){
   if((d&&!d.rbBusy&&n>=1)||n>=40)clearInterval(t);
  });
 },500);
}
function rbPage(d){
 window.rbJumpTop=true;
 fetch('/api/rbpage?d='+d).then(function(){rbPoll();});
}
function rbOnScroll(){
 var el=document.getElementById('rbList');
 if(!el||el._lock)return;
 if(el.scrollTop+el.clientHeight>=el.scrollHeight-8){
  el._lock=true;
  rbPage(1);
  setTimeout(function(){el._lock=false;},1500);
 }
}
function rbSearch(){
 var c=document.getElementById('rbCountry').value.trim();
 var g=document.getElementById('rbTag').value;
 var url='/api/rbsearch?country='+encodeURIComponent(c)+'&tag='+encodeURIComponent(g);
 document.getElementById('rbHint').textContent='Searching...';
 var list=document.getElementById('rbList');
 if(list)list.innerHTML='<p style="color:#aaa;text-align:center">Searching...</p>';
 fetch(url).then(function(){rbPoll();});
}
function rbMark(i){fetch('/api/rbmark?i='+i).then(r=>r.json()).then(function(){loadRb();});}
function rbAddSelected(){
 fetch('/api/rbadd').then(r=>r.text()).then(function(n){
  document.getElementById('rbHint').textContent='Added '+n+' to my stations';
  loadSt();
  loadRb();
 });
}
function playSt(idx){fetch('/play?idx='+idx).then(()=>{loadSt();refresh();});}
function addSt(){
 var n=document.getElementById('nName').value.trim();
 var u=document.getElementById('nUrl').value.trim();
 var l=document.getElementById('nLogo').value.trim();
 if(!n||!u){alert('Enter name and URL');return;}
 fetch('/add?name='+encodeURIComponent(n)+'&url='+encodeURIComponent(u)+'&logo='+encodeURIComponent(l)).then(()=>{
  document.getElementById('nName').value='';
  document.getElementById('nUrl').value='';
  document.getElementById('nLogo').value='';
  loadSt();
  alert('Station added!');
 });
}
function tcal(act){
 if(act==='reset'&&!confirm('Сбросить калибровку тачскрина?'))return;
 fetch('/api/touchcal'+(act?'?do='+act:'')).then(r=>r.json()).then(d=>{
  var b=document.getElementById('tcalBox');if(!b)return;
  b.style.display=d.supported?'block':'none';
  document.getElementById('tcalHint').textContent=d.calibrated?'Статус: откалиброван':'Статус: стандартные настройки (без калибровки)';
  if(act==='start')alert('Смотрите на экран радио: нажимайте в центр каждого из 4 крестиков');
 }).catch(function(){});
}
function saveLogo(idx){
 var el=document.getElementById('lg'+idx);
 if(!el)return;
 fetch('/setlogo?idx='+idx+'&logo='+encodeURIComponent(el.value)).then(()=>{
  loadSt();
  refresh();
 });
}
var mgSel=-1;
function escH(t){return String(t==null?'':t).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');}
function escA(t){return escH(t).replace(/"/g,'&quot;').replace(/'/g,'&#39;');}
function mvSt(from,to){
 if(to<0)return;
 fetch('/stmove?from='+from+'&to='+to).then(r=>{
  if(!r.ok)throw new Error(r.status);
  mgSel=to;loadSt();refresh();
 }).catch(e=>alert('Не перемещено: '+e));
}
function togEdit(idx){
 var e=document.getElementById('mge'+idx);
 if(e)e.style.display=e.style.display==='none'?'block':'none';
}
function saveEdit(idx){
 var n=document.getElementById('en'+idx).value.trim();
 var u=document.getElementById('eu'+idx).value.trim();
 if(!n||!u){alert('Введите название и URL');return;}
 fetch('/stedit?idx='+idx+'&name='+encodeURIComponent(n)+'&url='+encodeURIComponent(u)).then(r=>{
  if(!r.ok)throw new Error(r.status);
  mgSel=idx;loadSt();refresh();
 }).catch(e=>alert('Не сохранено: '+e));
}
function delSt(idx){if(confirm('Delete this station?')){fetch('/del?idx='+idx).then(()=>loadSt());}}
function importStations(inp){
 var f=inp.files&&inp.files[0];
 inp.value='';
 if(!f)return;
 var r=new FileReader();
 r.onload=function(){
  fetch('/importstations',{method:'POST',headers:{'Content-Type':'text/plain; charset=utf-8'},body:r.result}).then(function(x){
   return x.text().then(function(t){ return {ok:x.ok,t:t}; });
  }).then(function(d){
   if(!d.ok){ alert(d.t||'Файл не принят'); return; }
   loadSt();
   refresh();
   alert('Список заменён, станций: '+d.t);
  }).catch(function(){ alert('Не удалось загрузить файл'); });
 };
 r.readAsText(f);
}
function saveMyStations(){
 fetch('/savepreset').then(function(r){
  if(!r.ok) throw new Error('save');
  return r.blob();
 }).then(async function(b){
  if(window.showSaveFilePicker){
   try{
    var h=await window.showSaveFilePicker({suggestedName:'preset_stations.txt',types:[{description:'Stations',accept:{'text/plain':['.txt']}}]});
    var w=await h.createWritable();
    await w.write(b);
    await w.close();
    alert('Сохранено как дефолт на радио и файл перезаписан.');
    return;
   }catch(e){ if(e&&e.name==='AbortError') return; }
  }
  var a=document.createElement('a');
  a.href=URL.createObjectURL(b);
  a.download='preset_stations.txt';
  a.click();
  URL.revokeObjectURL(a.href);
  alert('Сохранено как дефолт на радио. Скачанный preset_stations.txt положи в data в папке проекта (замени файл).');
 }).catch(function(){ alert('Не удалось сохранить станции'); });
}
function resetPreset(){
 if(confirm('Reset station list to preset file? This will delete all manually added stations and reboot.')){
  fetch('/resetpreset').then(()=>{
   document.body.innerHTML='<h1 style="color:#ff8c00;text-align:center;margin-top:100px">Resetting... Rebooting...</h1>';
  });
 }
}
function saveWifi(){
 var s=document.getElementById('wfSsid').value;
 var p=document.getElementById('wfPass').value;
 if(!s)return;
 fetch('/wifisave?ssid='+encodeURIComponent(s)+'&pass='+encodeURIComponent(p)).then(()=>{
  document.body.innerHTML='<h1 style="color:#ff8c00;text-align:center;margin-top:100px">Saved! Rebooting...</h1>';
 });
}
function resetWifi(){
 if(confirm('Reset WiFi settings and reboot into setup mode?')){
  fetch('/wifireset').then(()=>{
   document.body.innerHTML='<h1 style="color:#ff8c00;text-align:center;margin-top:100px">Rebooting into Setup Mode...</h1>';
  });
 }
}
setTimeout(refresh, 500);
setTimeout(loadSt, 700);
setTimeout(showWebBg,2500);
setInterval(function(){
 refresh();
 if(document.getElementById('fm')&&document.getElementById('fm').style.display!=='none')refreshFm();
},3000);
</script>
</body></html>
)HTML";

#ifdef __cplusplus
}
#endif

#endif // HTML_H
