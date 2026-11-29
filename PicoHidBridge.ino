// ============================================================================
//  Pico HID 桥
//
//  一块 Pico 2 W，USB 插在被控电脑上充当键盘+鼠标，
//  WiFi 从局域网里收指令，指令格式见 HidProtocol.cpp。
//
//  为什么这样设计：
//    Pico 的 USB 口既被当"HID 输出"，又要在另一台机器上收指令，
//    两者共用一根线做不到。所以把指令通道挪到 WiFi，USB 只负责装成 HID 设备。
//    这样 Pico 插在被控电脑上，指令可以来自任意一台同网段机器。
//
//  ── 编译 ───────────────────────────────────────────────────────
//    最省事：双击项目根目录的 build.bat（arduino-cli 已放在 tools\ 里）。
//
//    手动编译的关键选项（core 4.7.1）：
//      Board        : Raspberry Pi Pico W（或 Pico 2 W）
//      USB Stack    : Pico SDK      ← 默认值，保持不动
//                     ⚠ 不能选 Adafruit TinyUSB：4.7.1 里 Keyboard/Mouse
//                     两个库跟 TinyUSB 互斥，会直接 #error。
//      IP/Bluetooth : IPv4 Only（不需要蓝牙，选这个最省资源）
//      Flash Size   : Pico W 选 2MB (no FS)，Pico 2 W 选 4MB (no FS)
//
//  需要 core 4.x（3.3.x 的 API 不兼容）。
//  实测占用（Pico W 2MB）：400KB flash (19%) / 74KB RAM (28%)。
//
//  ── 配网 ───────────────────────────────────────────────────────
//    首次开机没有配置 → 自动进 AP 模式，广播 WiFi 热点：
//        SSID : PicoHID-XXXX       （XXXX 是芯片唯一 ID 后四位）
//        密码 : pico12345
//      连上后浏览器打开 http://192.168.42.1/ ，页面里填 WiFi 名称和密码。
//    之后每次开机自动连。想重新配：上电时按住 BOOT 键（GPIO 15）再插电，
//    或者开机后 3 秒内连续按两次板载键。
//
//  ── 指令 HTTP 接口 ─────────────────────────────────────────────
//    GET  /cmd?line=KEY:A          执行一条指令
//    POST /cmd           body 为一条指令A
//    GET  /status                   返回 JSON 状态
//    GET  /                         返回页头（浏览器友好）
//    GET  /cmd?line=... 也支持直接用浏览器地址栏试。
//
//    curl -s "http://<pico-ip>/cmd?line=KEY:A"
//    curl -s -X POST --data "MOUSE:MOVE:300,0" http://<pico-ip>/cmd
//
//  返回：{"ok":true} 或 {"ok":false,"err":"..."}
//
//  ── 额外一条调试通道：USB 串口 ─────────────────────────────────
//    同一个 USB 线还能走 CDC 串口，波特率随意。开个串口终端敲指令也一样生效，
//    方便调试（USB HID 和 CDC 在 TinyUSB 上可以同时存在）。
// ============================================================================

#include <WiFi.h>
#include <WebServer.h>
#include <EEPROM.h>

#include <Keyboard.h>
#include <Mouse.h>

#include <pico/mutex.h>
#include <pico/multicore.h>

#include "HidProtocol.h"
#include "ApSta.h"

// ── 可调参数 ─────────────────────────────────────────────────
static const char *AP_SSID_PREFIX = "PicoHID-";
static const char *AP_PASSWORD    = "pico12345";
static const char *HID_DEVICE_NAME = "Pico HID Bridge";

static const unsigned KEY_HOLD_MS   = 40;   // 单次按键按住时长
static const unsigned DOUBLE_GAP_MS = 60;   // 双击间隔
static const unsigned LED_ON_MS     = 20;   // 每次键鼠动作亮灯时长
static const unsigned LED_OFF_MS    = 30;   // 两次亮灯之间至少熄灭多久
static const int      HID_AXIS_MAX  = 127;  // USB HID 单报告每轴上限
static const size_t   MAX_LINE      = 256;

static const int BOOT_BUTTON_PIN = 15;      // 上电时按住 = 强制进 AP 模式

// 配置在 EEPROM 模拟区里的布局
static const int EEPROM_SIZE  = 512;
static const int CFG_MAGIC    = 0x50484331; // "PHC1"
static const int CFG_ADDR     = 0;

struct WifiConfig {
  uint32_t magic;
  char     ssid[33];
  char     pass[64];
};

// ── 全局状态 ─────────────────────────────────────────────────
static WebServer  server(80);
static WifiConfig cfg;
static bool       apMode = false;
static char       chipIdSuffix[5];

// ═══════════════════════════════════════════════════════════════
//  跨核扫描状态
//
//  WiFi 扫描会阻塞调用的那个核（实测 550ms 左右）。放到 Core 1 上执行，
//  Core 0 的 WebServer 就不会被卡住。
//
//  Core 1 只做一件事：收到请求 → 扫描 → 把结果写进共享结构 → 标记完成。
//  Core 0 只读共享结构，从不调用扫描 API 本身。
//
//  实测结论（Pico W / core 4.7.1，见 README）：AP 模式下扫描能成功，
//  且热点不会中断，所以扫描期间手机不会掉线。
// ═══════════════════════════════════════════════════════════════

static const int MAX_SCAN_RESULTS = 20;

struct ScanResult {
  char    ssid[33];
  int8_t  rssi;
  uint8_t encType;     // 0=开放, 非0=加密
};

struct ScanShared {
  ScanResult items[MAX_SCAN_RESULTS];
  int        count      = 0;   // 结果条数
  bool       scanning   = false;
  bool       done       = false;   // 本轮已完成（Core 0 读完后清掉）
  uint32_t   requestSeq = 0;   // Core 0 递增表示"请扫一次"
  uint32_t   doneSeq    = 0;   // Core 1 完成后填成对应的序号
  bool       rescanPending = false;  // 扫描期间又来了强制请求
};

static ScanShared scanShared;
static mutex_t   scanMutex;
static bool      core1Ready = false;

static void requestScan(bool force);

// ═══════════════════════════════════════════════════════════════
//  配置读写
// ═══════════════════════════════════════════════════════════════

static void loadConfig() {
  EEPROM.begin(EEPROM_SIZE);
  EEPROM.get(CFG_ADDR, cfg);
  if (cfg.magic != CFG_MAGIC) {
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = CFG_MAGIC;
  }
  cfg.ssid[sizeof(cfg.ssid) - 1] = '\0';
  cfg.pass[sizeof(cfg.pass) - 1] = '\0';
}

static bool saveConfig() {
  EEPROM.put(CFG_ADDR, cfg);
  return EEPROM.commit();
}

static void clearWifiConfig() {
  memset(cfg.ssid, 0, sizeof(cfg.ssid));
  memset(cfg.pass, 0, sizeof(cfg.pass));
  cfg.magic = CFG_MAGIC;
  saveConfig();
}

static bool haveWifiConfig() {
  return cfg.magic == CFG_MAGIC && cfg.ssid[0] != '\0';
}

// ═══════════════════════════════════════════════════════════════
//  指令执行：把解析结果落到 USB HID 上
// ═══════════════════════════════════════════════════════════════

static void tapKey(uint8_t code) {
  Keyboard.press(code);
  delay(KEY_HOLD_MS);
  Keyboard.release(code);
}

// HID 单次报告每轴最多 ±127 像素。用户要 500 像素，就拆成 4 份发，
// 否则会被静默截断成 127。
static void moveMouse(int dx, int dy) {
  while (dx != 0 || dy != 0) {
    int stepX = constrain(dx, -HID_AXIS_MAX, HID_AXIS_MAX);
    int stepY = constrain(dy, -HID_AXIS_MAX, HID_AXIS_MAX);
    Mouse.move(stepX, stepY);
    dx -= stepX;
    dy -= stepY;
    if (dx != 0 || dy != 0) delay(1);
  }
}

// ── 板载灯：每执行一条键鼠指令闪一下（动机与参数见 README「板载灯」）──
// 非阻塞：只记截止时刻，灭灯交给 loop()。LED_OFF_MS 暗期保证高频指令
// 是可分辨的闪烁而不是一片长亮。
static unsigned long ledOnUntil = 0;   // 非 0 = 灯正亮着，到这个时刻灭
static unsigned long ledNextAt  = 0;   // 最早的允许再亮时刻

static void ledFlash() {
  unsigned long now = millis();
  if ((long)(now - ledNextAt) < 0) return;   // 还在暗期里，这一条不亮
  // 灯还亮着（loop() 还没轮到灭灯）就别再写 HIGH，只顺延暗期起点
  if (ledOnUntil != 0) {
    ledNextAt = now + LED_ON_MS + LED_OFF_MS;
    return;
  }
  digitalWrite(LED_BUILTIN, HIGH);
  ledOnUntil = now + LED_ON_MS;
  ledNextAt  = now + LED_ON_MS + LED_OFF_MS;
}

// 到点灭灯。loop() 每轮调一次。
static void ledUpdate() {
  if (ledOnUntil != 0 && (long)(millis() - ledOnUntil) >= 0) {
    digitalWrite(LED_BUILTIN, LOW);
    ledOnUntil = 0;
  }
}

// 把一条已解析的键鼠动作落到 USB HID 上。
// 返回 true 表示执行成功；失败时 reason 指向原因文本。
static bool runHidAction(const HidAction &a, const char **reason) {
  switch (a.kind) {
    case HidAction::KEY_TAP:
      tapKey(a.key);
      return true;

    case HidAction::KEY_COMBO:
      for (uint8_t i = 0; i < a.modCount; i++) Keyboard.press(a.mods[i]);
      tapKey(a.key);
      for (uint8_t i = a.modCount; i > 0; i--) Keyboard.release(a.mods[i - 1]);
      return true;

    case HidAction::KEY_DOWN:
      Keyboard.press(a.key);
      return true;

    case HidAction::KEY_UP:
      Keyboard.release(a.key);
      return true;

    case HidAction::MOUSE_CLICK:
      Mouse.click(a.button);
      return true;

    case HidAction::MOUSE_DOUBLE:
      Mouse.click(a.button);
      delay(DOUBLE_GAP_MS);
      Mouse.click(a.button);
      return true;

    case HidAction::MOUSE_DOWN:
      Mouse.press(a.button);
      return true;

    case HidAction::MOUSE_UP:
      Mouse.release(a.button);
      return true;

    case HidAction::MOUSE_MOVE:
      moveMouse(a.dx, a.dy);
      return true;

    case HidAction::MOUSE_WHEEL: {
      int dir  = a.wheel > 0 ? 1 : -1;
      int cnt  = a.wheel > 0 ? a.wheel : -a.wheel;
      while (cnt-- > 0) {
        Mouse.move(0, 0, (signed char)dir);
        delay(5);
      }
      return true;
    }

    case HidAction::TEXT:
      Keyboard.print(a.text);
      return true;

    case HidAction::RELEASE_ALL:
      Keyboard.releaseAll();
      Mouse.release(MOUSE_ALL);
      return true;

    default:
      *reason = "internal: unhandled action";
      return false;
  }
}

// 闪灯的语义是「执行了一次键鼠动作」，所以触发点就放在这个唯一的动作边界上：
// 只要 HID 真的动了就闪，与 dispatch 链的顺序无关；以后加网络类指令也不会误闪。
static bool executeAction(const HidAction &a, const char **reason) {
  if (!runHidAction(a, reason)) return false;
  ledFlash();
  return true;
}

// 一条指令的完整处理流程，HTTP 和串口两条通道共用。
// 返回 JSON 风格的结果串写入 reply，msg 为 human 可读的简要说明。
static bool handleLine(const char *line, String &reply) {
  HidAction act;
  char textBuf[MAX_LINE + 1];

  parseCommand(line, act, textBuf, sizeof(textBuf));

  if (act.err) {
    reply = String("ERR ") + act.err;
    return false;
  }

  if (act.kind == HidAction::NONE) {
    reply = "";           // 空行，静默
    return true;
  }

  if (act.kind == HidAction::PING) {
    reply = "pong";
    return true;
  }

  if (act.kind == HidAction::HELP) {
    reply =
      "KEY:<key>  KEYDOWN:<key>  KEYUP:<key>\n"
      "MOUSE:LEFT_CLICK|RIGHT_CLICK|MIDDLE_CLICK|DOUBLE_CLICK\n"
      "MOUSE:LEFT_DOWN|LEFT_UP|RIGHT_DOWN|RIGHT_UP|MIDDLE_DOWN|MIDDLE_UP\n"
      "MOUSE:MOVE:<dx>,<dy>   MOUSE:WHEEL:<n>\n"
      "TEXT:<text>   RELEASE_ALL   PING   HELP   STATUS";
    return true;
  }

  if (act.kind == HidAction::WIFI_SCAN) {
    // 语义：有缓存就返回缓存；没缓存则发起扫描并回 "scanning"。
    // 想强制重扫用 WIFI:SCAN:FORCE。
    requestScan(act.forceRescan);

    mutex_enter_blocking(&scanMutex);
    int  cnt     = scanShared.count;
    bool pending = (scanShared.requestSeq != scanShared.doneSeq) || scanShared.scanning;
    ScanResult copy[MAX_SCAN_RESULTS];
    if (!pending) memcpy(copy, scanShared.items, sizeof(ScanResult) * cnt);
    mutex_exit(&scanMutex);

    if (pending) {
      reply = "scanning... 约 1 秒后再发一次 WIFI:SCAN 取结果";
      return true;
    }
    reply = "found " + String(cnt);
    for (int i = 0; i < cnt; i++) {
      reply += "\n  ";
      reply += copy[i].ssid[0] ? copy[i].ssid : "(hidden)";
      reply += " ";
      reply += String((int)copy[i].rssi);
      reply += "dBm";
      reply += copy[i].encType ? " [locked]" : " [open]";
    }
    return true;
  }

  if (act.kind == HidAction::STATUS) {
    // AP 常开，STA 可能同时在线，所以两个都要报
    reply  = "mode=AP+STA ";
    reply += "ap=";
    reply += apStaAPRunning() ? apStaAPIP().toString() : String("off");
    reply += " sta=";
    if (WiFi.status() == WL_CONNECTED) {
      reply += WiFi.localIP().toString();
      reply += " rssi=";
      reply += String(WiFi.RSSI());
    } else {
      reply += "off";
    }
    reply += " clients=";
    reply += String(apStaClientCount());
    reply += " uptime=";
    reply += String(millis() / 1000);
    reply += "s";
    return true;
  }

  const char *reason = nullptr;
  if (!executeAction(act, &reason)) {
    reply = String("ERR ") + (reason ? reason : "unknown");
    return false;
  }
  reply = "OK";
  return true;
}

// ═══════════════════════════════════════════════════════════════
//  HTTP 处理
// ═══════════════════════════════════════════════════════════════

static String jsonEscape(const String &s) {
  String o;
  o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if (c == '\n')        { o += "\\n"; }
    else if (c == '\r')        { o += "\\r"; }
    else if (c == '\t')        { o += "\\t"; }
    else if ((unsigned char)c < 0x20) { /* 丢掉其它控制字符 */ }
    else                       { o += c; }
  }
  return o;
}

static void sendResult(bool ok, const String &msg, const String &raw) {
  String body = "{\"ok\":";
  body += ok ? "true" : "false";
  if (!ok) {
    body += ",\"err\":\"";
    body += jsonEscape(msg);
    body += "\"";
  } else if (msg.length()) {
    body += ",\"msg\":\"";
    body += jsonEscape(msg);
    body += "\"";
  }
  body += "}";
  (void)raw;
  server.send(ok ? 200 : 400, "application/json; charset=utf-8", body);
}

static void handleCmd() {
  String line;

  if (server.hasArg("line")) {
    line = server.arg("line");
  } else if (server.method() == HTTP_POST && server.hasArg("plain")) {
    line = server.arg("plain");
  } else if (server.uri().length() > 5) {
    // 支持 /cmd/KEY:A 这种路径写法
    line = server.uri().substring(5);
  }

  if (line.length() == 0) {
    sendResult(false, "empty command", "");
    return;
  }
  if (line.length() > MAX_LINE) {
    sendResult(false, "line too long", "");
    return;
  }

  String reply;
  bool ok = handleLine(line.c_str(), reply);
  sendResult(ok, reply, line);
  // 顺手在串口打一行，方便观察
  Serial.printf("[%s] %s -> %s\n", ok ? "ok" : "err", line.c_str(), reply.c_str());
}

static void handleStatus() {
  bool staUp = (WiFi.status() == WL_CONNECTED);

  String body = "{";
  body += "\"ap_running\":"; body += apStaAPRunning() ? "true" : "false";
  body += ",\"ap_ip\":\"";   body += apStaAPIP().toString();          body += "\"";
  body += ",\"sta_up\":";    body += staUp ? "true" : "false";
  body += ",\"ssid\":\"";    body += jsonEscape(WiFi.SSID().c_str()); body += "\"";
  body += ",\"ip\":\"";      body += WiFi.localIP().toString();       body += "\"";
  body += ",\"rssi\":";      body += String(staUp ? WiFi.RSSI() : 0);
  body += ",\"clients\":";   body += String(apStaClientCount());
  body += ",\"uptime_ms\":"; body += String(millis());
  body += "}";
  server.send(200, "application/json; charset=utf-8", body);
}

// 配网页面。表单提交到 /save，成功或失败都在这里回显。
static const char PAGE_HEAD[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Pico HID 配网</title>
<style>
body{font-family:system-ui,sans-serif;max-width:26rem;margin:2rem auto;padding:0 1rem;background:#111;color:#eee}
h1{font-size:1.2rem;margin-bottom:1.2rem}
label{display:block;margin:.8rem 0 .2rem;font-size:.9rem;color:#aaa}
input{width:100%;box-sizing:border-box;padding:.6rem;border:1px solid #444;border-radius:6px;background:#1c1c1c;color:#eee;font-size:1rem}
button{margin-top:1.2rem;width:100%;padding:.7rem;border:0;border-radius:6px;background:#3b82f6;color:#fff;font-size:1rem;cursor:pointer}
button:active{background:#2563eb}
.note{margin-top:1rem;font-size:.8rem;color:#888;line-height:1.5}
.err{color:#f87171}
.ok{color:#4ade80}
.scan{margin-top:.6rem;background:#374151}
.list{list-style:none;padding:0;margin:.6rem 0 0}
.list li{padding:.5rem;border:1px solid #333;border-radius:6px;margin-bottom:.4rem;cursor:pointer;display:flex;justify-content:space-between;font-size:.9rem}
.list li:hover{background:#1f2937}
.list .r{color:#888;font-size:.8rem}
</style></head><body>
<h1>Pico HID 配网</h1>
)HTML";

static void sendConfigPage();

static void handleRoot() {
  // 根页面始终是配网页。
  //
  // 曾经的逻辑是「STA 连上就显示指令页，否则显示配网页」，但那把配网
  // 入口藏到了 /config —— 而配网恰恰是「STA 没连上或想换网络」时才要
  // 用的功能，等于在最需要的时候找不到入口。
  //
  // 现在 / 永远给配网页，指令页挪到 /cmd 上的 interface（见 /ui）。
  // 已连 STA 时在配网页顶部提示当前网络，并给出指令页链接。
  sendConfigPage();
}

// 指令操作页（需要 STA 已联网才有意义，但 AP 上也能用）
static void sendCommandPage() {
  String html = FPSTR(PAGE_HEAD);
  if (WiFi.status() == WL_CONNECTED) {
    html += "<p class='ok'>已连接：";
    html += WiFi.SSID();
    html += " / ";
    html += WiFi.localIP().toString();
    html += "</p>";
  } else {
    html += "<p class='note'>STA 未联网（AP 可达，指令照常生效）</p>";
  }
  html += "<p class='note'><a href='/' style='color:#3b82f6'>← 配网设置</a></p>";
  html += "<label>指令</label><input id='c' placeholder='KEY:A'>";
  html += "<button onclick=\"f()\">发送</button>";
  html += "<div class='note' id='r'></div>";
  html += "<script>function f(){var v=document.getElementById('c').value;"
          "fetch('/cmd?line='+encodeURIComponent(v)).then(r=>r.text())"
          ".then(t=>{document.getElementById('r').textContent=t})}</script>";
  html += "</body></html>";
  server.send(200, "text/html; charset=utf-8", html);
}

// 配网页。/ 和 /config 都指向它：AP 上是从根进来，STA 上是从 /config 进来。
static void sendConfigPage() {
  String html = FPSTR(PAGE_HEAD);

  // 顶部状态：告诉用户现在在哪个网络里，避免「改完不知道连到哪了」
  if (WiFi.status() == WL_CONNECTED) {
    html += "<p class='ok'>当前：";
    html += WiFi.SSID();
    html += " / ";
    html += WiFi.localIP().toString();
    html += "</p>";
  } else {
    html += "<p class='note'>STA 未联网 —— 请在下面填写要连接的 WiFi</p>";
  }
  if (apStaAPRunning()) {
    html += "<p class='note'>热点：";
    html += apStaAPIP().toString();
    html += "　<a href='/ui' style='color:#3b82f6'>指令页 →</a></p>";
  }

  html += "<form method='POST' action='/save'>";
  html += "<label>WiFi 名称</label><input id='s' name='s' required maxlength='32'>";
  html += "<button type='button' class='scan' onclick='scan()'>扫描附近 WiFi</button>";
  html += "<ul class='list' id='list'></ul>";
  html += "<label>WiFi 密码</label><input name='p' type='password' maxlength='63'>";
  html += "<button>保存并重启</button></form>";
  html += "<div class='note'>只支持 2.4GHz 频段。密码留空表示开放网络。<br>"
          "保存后设备会重启并尝试连接。</div>";
  // 扫描：先轮询 /scan 拿到结果，再渲染成可点的列表
  html += "<script>"
          "function esc(s){return s.replace(/[&<>\"']/g,function(c){"
          "return{'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;',\"'\":'&#39;'}[c]})}"
          "function scan(){"
          "var b=document.querySelector('.scan'),l=document.getElementById('list');"
          "b.textContent='扫描中…';b.disabled=true;l.innerHTML='';"
          "var tries=0,first=true;"
          "function poll(){"
          // 只有第一轮触发扫描，后续只取结果，避免反复触发
          "var url=first?'/scan?force=1':'/scan';first=false;"
          "fetch(url).then(r=>r.json()).then(d=>{"
          "if(d.scanning){if(++tries<40){setTimeout(poll,300);return;}"
          "b.textContent='超时，重试';b.disabled=false;return;}"
          "b.textContent='重新扫描';b.disabled=false;"
          "if(!d.nets||!d.nets.length){l.innerHTML=\"<li>没扫到网络，再点一次重试</li>\";return;}"
          "d.nets.forEach(function(n){"
          "var li=document.createElement('li');"
          "li.innerHTML='<span>'+esc(n.ssid||'(隐藏网络)')+'</span>'"
          "+'<span class=r>'+n.rssi+'dBm'+(n.enc?' 🔒':'')+'</span>';"
          "li.onclick=function(){if(n.ssid){document.getElementById('s').value=n.ssid;"
          "l.innerHTML='';}};"
          "l.appendChild(li);});"
          "}).catch(function(){b.textContent='扫描失败';b.disabled=false;});"
          "}"
          "poll();"
          "}"
          "</script></body></html>";
  server.send(200, "text/html; charset=utf-8", html);
}

// ═══════════════════════════════════════════════════════════════
//  扫描接口
//
//  GET /scan?start=1   请求扫描（幂等：已在扫则不重复发起）
//  GET /scan           读结果；scanning=true 表示还在扫
//                      返回 {"scanning":bool,"nets":[{"ssid","rssi","enc"}]}
// ═══════════════════════════════════════════════════════════════

// force=false：已有结果就复用，没有才扫（幂等）
// force=true ：丢弃缓存强制重扫。正在扫时只置一个"扫完再来一次"标记。
static void requestScan(bool force) {
  if (!core1Ready) return;
  mutex_enter_blocking(&scanMutex);
  bool busy = scanShared.scanning || scanShared.requestSeq != scanShared.doneSeq;
  bool haveResult = scanShared.done && !busy;

  if (busy) {
    // 正在扫：如果是强制请求，记一笔，等这轮结束后再扫一次
    if (force) scanShared.rescanPending = true;
  } else if (!haveResult || force) {
    scanShared.done    = false;
    scanShared.count   = 0;
    scanShared.rescanPending = false;
    scanShared.requestSeq++;
  }
  mutex_exit(&scanMutex);
}

static void handleScan() {
  // start=1  → 需要结果：有缓存就复用，没有才扫（幂等，前端轮询用这个）
  // force=1  → 丢弃缓存强制重扫（想拿最新列表时用）
  bool wantStart = server.hasArg("start");
  bool wantForce = server.hasArg("force");

  if (wantStart || wantForce) {
    requestScan(wantForce);
  }

  bool scanning;
  int  count = 0;
  ScanResult copy[MAX_SCAN_RESULTS];

  mutex_enter_blocking(&scanMutex);
  scanning = scanShared.scanning || (scanShared.requestSeq != scanShared.doneSeq);
  if (!scanning && scanShared.done) {
    count = scanShared.count;
    memcpy(copy, scanShared.items, sizeof(ScanResult) * count);
  }
  mutex_exit(&scanMutex);

  String body = "{\"scanning\":";
  body += scanning ? "true" : "false";
  body += ",\"nets\":[";
  for (int i = 0; i < count; i++) {
    if (i) body += ",";
    body += "{\"ssid\":\"";
    body += jsonEscape(copy[i].ssid);
    body += "\",\"rssi\":";
    body += String((int)copy[i].rssi);
    body += ",\"enc\":";
    body += copy[i].encType ? "true" : "false";
    body += "}";
  }
  body += "]}";
  server.send(200, "application/json; charset=utf-8", body);
}

static void handleSave() {
  String ssid = server.arg("s");
  String pass = server.arg("p");
  ssid.trim();

  if (ssid.length() == 0 || ssid.length() > 32 || pass.length() > 63) {
    server.send(400, "text/html; charset=utf-8",
                "<meta charset='utf-8'><body style='font-family:system-ui;"
                "background:#111;color:#eee;padding:2rem'>"
                "<p style='color:#f87171'>参数不合法</p>"
                "<p><a href='/' style='color:#3b82f6'>返回</a></p></body>");
    return;
  }

  memset(cfg.ssid, 0, sizeof(cfg.ssid));
  memset(cfg.pass, 0, sizeof(cfg.pass));
  cfg.magic = CFG_MAGIC;
  strncpy(cfg.ssid, ssid.c_str(), sizeof(cfg.ssid) - 1);
  strncpy(cfg.pass, pass.c_str(), sizeof(cfg.pass) - 1);

  bool ok = saveConfig();
  Serial.printf("[save] ssid=[%s] commit=%d\n", cfg.ssid, (int)ok);

  if (!ok) {
    server.send(500, "text/html; charset=utf-8",
                "<meta charset='utf-8'><body style='font-family:system-ui;"
                "background:#111;color:#eee;padding:2rem'>"
                "<p style='color:#f87171'>写入 Flash 失败</p></body>");
    return;
  }

  String page = "<meta charset='utf-8'><body style='font-family:system-ui;"
                "background:#111;color:#eee;padding:2rem'>"
                "<p style='color:#4ade80'>已保存，正在重启…</p>"
                "<p style='color:#888;font-size:.85rem'>SSID: ";
  page += cfg.ssid;
  page += "</p></body>";
  server.send(200, "text/html; charset=utf-8", page);

  delay(1500);      // 给浏览器收完响应的时间，也让串口日志刷出去
  rp2040.restart();
}

static void handleNotFound() {
  server.send(404, "application/json; charset=utf-8",
              "{\"ok\":false,\"err\":\"not found\"}");
}

// ═══════════════════════════════════════════════════════════════
//  WiFi 启动
// ═══════════════════════════════════════════════════════════════

// AP 常开：无视 STA 是否连上，启动后就一直广播。
// 这样现场部署时，不管换了什么 WiFi、连不连得上，手机总能连上热点改配置。
//
// 注意不能再用 WiFi.softAP()：它内部先 end() 复位芯片，会把 STA 拆掉。
// 这里走 ApSta 模块，用 cyw43 原生 API + 自建 netif。
static void startAP() {
  char apSsid[32];
  snprintf(apSsid, sizeof(apSsid), "%s%s", AP_SSID_PREFIX, chipIdSuffix);

  if (!apStaStartAP(apSsid, AP_PASSWORD)) {
    Serial.println("AP 启动失败");
    apMode = true;      // 仍标记为 AP 模式，至少让状态输出说得通
    return;
  }

  apMode = true;
  Serial.printf("AP 常开: %s  -> http://%s/\n",
                apSsid, apStaAPIP().toString().c_str());
}

static bool startSTA() {
  if (!haveWifiConfig()) return false;

  WiFi.mode(WIFI_STA);
  WiFi.begin(cfg.ssid, cfg.pass);

  // 最多等 20 秒
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(200);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("STA 连接失败");
    return false;
  }

  Serial.printf("WiFi connected: %s  -> http://%s/\n",
                cfg.ssid, WiFi.localIP().toString().c_str());
  return true;
}

// ═══════════════════════════════════════════════════════════════
//  USB 串口调试通道
// ═══════════════════════════════════════════════════════════════

static void pollSerial() {
  static char   buf[MAX_LINE + 1];
  static size_t len = 0;

  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (len > 0) {
        buf[len] = '\0';
        String reply;
        handleLine(buf, reply);
        if (reply.length()) Serial.println(reply);
        len = 0;
      }
      continue;
    }
    if (len < MAX_LINE) {
      buf[len++] = c;
    } else {
      // 超长整行丢弃
      len = 0;
      while (Serial.available() > 0 &&
             Serial.peek() != '\n' && Serial.peek() != '\r') {
        Serial.read();
      }
      Serial.println("ERR line too long");
    }
  }
}

// ═══════════════════════════════════════════════════════════════
//  Core 1：只负责跑 WiFi 扫描
//
//  为什么放这里：scanNetworks() 是阻塞的（实测 550ms），留在 Core 0
//  会让 WebServer 停摆。放 Core 1 后页面照常响应，前端靠轮询等结果。
// ═══════════════════════════════════════════════════════════════

void setup1() {
  mutex_init(&scanMutex);
  core1Ready = true;
}

void loop1() {
  uint32_t want;
  mutex_enter_blocking(&scanMutex);
  want = scanShared.requestSeq;
  bool needScan = (want != scanShared.doneSeq) && !scanShared.scanning;
  if (needScan) scanShared.scanning = true;
  mutex_exit(&scanMutex);

  if (!needScan) {
    delay(50);
    return;
  }

  // 真正扫描。同步模式，实测约 560ms。
  int n = WiFi.scanNetworks(false);

  // 扫描结果只在这一个核里读，读完立刻拷走再 scanDelete，
  // 避免另一个核拿到被清空的缓存。
  ScanResult tmp[MAX_SCAN_RESULTS];
  int cnt = 0;
  if (n > 0) {
    cnt = (n > MAX_SCAN_RESULTS) ? MAX_SCAN_RESULTS : n;
    for (int i = 0; i < cnt; i++) {
      const char *s = WiFi.SSID(i);
      strncpy(tmp[i].ssid, s ? s : "", sizeof(tmp[i].ssid) - 1);
      tmp[i].ssid[sizeof(tmp[i].ssid) - 1] = '\0';
      tmp[i].rssi    = (int8_t)WiFi.RSSI(i);
      tmp[i].encType = WiFi.encryptionType(i);
    }
  }
  WiFi.scanDelete();

  mutex_enter_blocking(&scanMutex);
  memcpy(scanShared.items, tmp, sizeof(ScanResult) * cnt);
  scanShared.count    = cnt;
  scanShared.scanning = false;
  scanShared.done     = true;

  // doneSeq 对齐到"开始这次扫描时看到的序号"。扫描期间若又来了新请求，
  // requestSeq 已经比它大，下一轮 loop1 自然会再扫一次。
  // 但如果那只是个强制重扫（期间缓存不空），把它消化掉即可。
  if (scanShared.rescanPending) {
    scanShared.rescanPending = false;
    scanShared.requestSeq++;
  }
  scanShared.doneSeq = scanShared.requestSeq;
  mutex_exit(&scanMutex);
}

// ═══════════════════════════════════════════════════════════════
//  setup / loop
// ═══════════════════════════════════════════════════════════════

void setup() {
  Serial.begin(115200);

  // 芯片唯一 ID（字符串形式），取后四位拼到 AP 热点名里方便辨认是哪块板子
  {
    const char *uid = rp2040.getChipID();
    size_t ulen = uid ? strlen(uid) : 0;
    if (ulen >= 4) {
      snprintf(chipIdSuffix, sizeof(chipIdSuffix), "%s", uid + ulen - 4);
    } else {
      snprintf(chipIdSuffix, sizeof(chipIdSuffix), "0000");
    }
  }

  loadConfig();

  // HID 先起来，后面无论走哪条网络路径都要用
  Keyboard.begin();
  Mouse.begin();
  delay(1200);   // 给主机枚举 USB 留时间

  // 板载灯初值：普通 Pico 的灯在 GPIO 25，需要 pinMode 设方向；
  // Pico W / 2 W 的灯挂在无线芯片上（LED_BUILTIN = 64），pinMode 由 core
  // 静默忽略，digitalWrite 转成 cyw43 ioctl。这里写成平台无关的形式。
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  // BOOT 键：内带上拉，不按时读到 HIGH
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  delay(10);
  bool bootHeld = (digitalRead(BOOT_BUTTON_PIN) == LOW);
  bool forceAP  = bootHeld || !haveWifiConfig();

  Serial.printf("[boot] gpio15=%d bootHeld=%d haveCfg=%d\n",
                (int)digitalRead(BOOT_BUTTON_PIN), (int)bootHeld,
                (int)haveWifiConfig());

  // 顺序很关键：必须先连 STA，再起 AP。
  //
  // WiFi.begin() 内部会先 end() 复位整个无线芯片（cyw43_deinit），
  // 已经建好的 AP 网卡会被一起销毁。反过来先连 STA 就没这个问题：
  // AP 是在 STA 稳定之后叠加的，两者共存。
  //
  // 这个顺序踩过坑：先 startAP() 再 startSTA() 时，热点能被搜到、
  // DHCP 也能发地址，但 AP 侧 ping 和 HTTP 全不通——因为网卡已经被
  // WiFi.begin() 拆了，只有驱动层残留的 beacon 还在发。
  if (haveWifiConfig() && !forceAP) {
    startSTA();     // 失败也不影响后面的 AP，只是少一条通路
  } else if (forceAP && haveWifiConfig()) {
    Serial.println("BOOT 键按下：跳过 STA，只保留 AP 配网");
  }

  startAP();        // AP 常开：无论 STA 成没成都要起

  server.on("/",      HTTP_GET,  handleRoot);
  server.on("/cmd",   HTTP_GET,  handleCmd);
  server.on("/cmd",   HTTP_POST, handleCmd);
  server.on("/status",HTTP_GET,  handleStatus);
  server.on("/config",HTTP_GET,  []() { sendConfigPage(); });
  server.on("/ui",    HTTP_GET,  sendCommandPage);
  server.on("/diag",  HTTP_GET,  []() {
    server.send(200, "application/json; charset=utf-8", apStaDiag());
  });
  server.on("/scan",  HTTP_GET,  handleScan);
  server.on("/save",  HTTP_POST, handleSave);
  server.on("/reset", HTTP_GET, []() {
    clearWifiConfig();
    server.send(200, "application/json", "{\"ok\":true,\"msg\":\"wifi cleared\"}");
    delay(400);
    rp2040.restart();
  });
  server.onNotFound(handleNotFound);
  server.begin();

  Serial.print("HID bridge ready. ");
  Serial.println(apMode ? "mode: AP" : "mode: STA");
}

void loop() {
  server.handleClient();
  pollSerial();
  ledUpdate();   // 到点灭灯，非阻塞

  // STA 掉线后自动重连（AP 不受影响，始终在广播）。
  // 用指数退避：失败一次等 10s，再失败 20s、40s… 封顶 5 分钟。
  // 原来固定 10 秒无脑重连，AP 不在范围时会一直空转耗电。
  static unsigned long lastCheck = 0;
  static unsigned long backoff    = 10000;

  bool staUp = (WiFi.status() == WL_CONNECTED);
  if (staUp) {
    backoff = 10000;                     // 连上了就重置退避
  }

  if (millis() - lastCheck > backoff) {
    lastCheck = millis();
    if (!staUp && haveWifiConfig()) {
      Serial.printf("[wifi] reconnect (next backoff %lus)\n", backoff / 1000);

      // 重连用底层 cyw43_wifi_join，不走 WiFi.begin()。
      //
      // WiFi.begin() 和 WiFi.disconnect() 内部都会 _wifi.end() →
      // cyw43_deinit()，把整个无线芯片复位：AP 网卡、DHCP server
      // 一并销毁，热点消失；而且每次重连都会让自建 netif 的编号
      // 往上累积（实测涨到 num=9）。这是「第一次配网成功、之后再也
      // 搜不到热点」的根因。
      //
      // apStaReconnect 只做 join，芯片状态不变，AP 全程不受影响。
      apStaReconnect(cfg.ssid, cfg.pass);

      backoff *= 2;
      if (backoff > 300000) backoff = 300000;   // 封顶 5 分钟
    }
  }
}
