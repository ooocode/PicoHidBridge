// ============================================================================
//  指令解析层 —— 不依赖任何硬件
//  输入一行文本，输出一个 HidAction。真机、单元测试共用这一份代码。
// ============================================================================
#include "HidProtocol.h"

#include <cstring>
#include <cstdlib>
#include <cctype>

// ---------------------------------------------------------------------------
// 特殊键名表。普通可打印字符（含数字、符号）不在这里，交给 Keyboard 的布局表。
// ---------------------------------------------------------------------------
namespace {

struct KeyEntry {
  const char *name;
  uint8_t     code;
};

// 值取自 HID_Keyboard.h 的 KEY_* 宏
const KeyEntry KEY_TABLE[] = {
  { "ENTER",    0xB0 }, { "RETURN",   0xB0 },
  { "ESC",      0xB1 }, { "ESCAPE",   0xB1 },
  { "TAB",      0xB3 }, { "SPACE",    ' '  },
  { "BACKSPACE",0xB2 },
  { "DELETE",   0xD4 }, { "DEL",      0xD4 },
  { "INSERT",   0xD1 },
  { "HOME",     0xD2 }, { "END",      0xD5 },
  { "PAGEUP",   0xD3 }, { "PAGEDOWN", 0xD6 },
  { "UP",       0xDA }, { "UPARROW",   0xDA },
  { "DOWN",     0xD9 }, { "DOWNARROW", 0xD9 },
  { "LEFT",     0xD8 }, { "LEFTARROW", 0xD8 },
  { "RIGHT",    0xD7 }, { "RIGHTARROW",0xD7 },
  { "CAPSLOCK", 0xC1 },
  { "PRINTSCREEN", 0xCE },
  { "F1", 0xC2 }, { "F2", 0xC3 }, { "F3",  0xC4 }, { "F4",  0xC5 },
  { "F5", 0xC6 }, { "F6", 0xC7 }, { "F7",  0xC8 }, { "F8",  0xC9 },
  { "F9", 0xCA }, { "F10",0xCB }, { "F11", 0xCC }, { "F12", 0xCD },
};

const uint8_t MOD_CTRL  = 0x80;
const uint8_t MOD_SHIFT = 0x81;
const uint8_t MOD_ALT   = 0x82;
const uint8_t MOD_GUI   = 0x83;

// 把名字里的字母转大写、去掉首尾空白，写入调用方缓冲。
void normalizeInto(const char *src, char *dst, size_t cap) {
  if (cap == 0) return;
  size_t n = 0;
  // 先找首尾非空白
  const char *b = src;
  while (*b && isspace((unsigned char)*b)) b++;
  const char *e = b + strlen(b);
  while (e > b && isspace((unsigned char)e[-1])) e--;
  for (const char *p = b; p < e && n + 1 < cap; p++) {
    dst[n++] = (char)toupper((unsigned char)*p);
  }
  dst[n] = '\0';
}

uint8_t modifierByName(const char *name) {
  if (!strcmp(name, "CTRL") || !strcmp(name, "CONTROL")) return MOD_CTRL;
  if (!strcmp(name, "SHIFT"))                             return MOD_SHIFT;
  if (!strcmp(name, "ALT"))                               return MOD_ALT;
  if (!strcmp(name, "GUI") || !strcmp(name, "WIN") || !strcmp(name, "META")) return MOD_GUI;
  return 0;
}

// 解析十进制整数，要求整串都是数字。成功返回 true。
bool parseInt(const char *s, long &out) {
  while (*s && isspace((unsigned char)*s)) s++;
  if (!*s) return false;
  char *end = nullptr;
  long v = strtol(s, &end, 10);
  if (end == s) return false;
  while (*end && isspace((unsigned char)*end)) end++;
  if (*end) return false;
  out = v;
  return true;
}

// 把 "dx,dy" 拆成两个整数
bool parsePair(const char *s, long &a, long &b) {
  const char *comma = strchr(s, ',');
  if (!comma) return false;
  char left[24];
  size_t n = (size_t)(comma - s);
  if (n == 0 || n >= sizeof(left)) return false;
  memcpy(left, s, n);
  left[n] = '\0';
  return parseInt(left, a) && parseInt(comma + 1, b);
}

void setErr(HidAction &out, const char *msg) {
  out.kind = HidAction::NONE;
  out.err  = msg;
}

}  // namespace

bool lookupKeyName(const char *name, uint8_t &out) {
  char norm[32];
  normalizeInto(name, norm, sizeof(norm));
  if (!norm[0]) return false;

  for (size_t i = 0; i < sizeof(KEY_TABLE) / sizeof(KEY_TABLE[0]); i++) {
    if (!strcmp(norm, KEY_TABLE[i].name)) {
      out = KEY_TABLE[i].code;
      return true;
    }
  }

  // 单个可打印 ASCII 字符
  if (norm[1] == '\0') {
    unsigned char c = (unsigned char)norm[0];
    if (c >= 0x20 && c <= 0x7E) {
      out = c;
      return true;
    }
  }

  // 单独一个修饰键：KEY:SHIFT 就是按一下 Shift
  uint8_t m = modifierByName(norm);
  if (m) {
    out = m;
    return true;
  }
  return false;
}

void parseCommand(const char *line, HidAction &out, char *textOut, size_t textCap) {
  // 全部字段归零：调用方复用同一个 HidAction 时，上一条的 dx/dy/wheel/button
  // 不能残留到下一条上（见 test_parse_contract.cpp 的 state 测试）。
  out.kind        = HidAction::NONE;
  out.key         = 0;
  out.modCount    = 0;
  out.mods[0]     = out.mods[1] = out.mods[2] = out.mods[3] = 0;
  out.dx          = 0;
  out.dy          = 0;
  out.wheel       = 0;
  out.button      = 0;
  out.forceRescan = false;
  out.text        = nullptr;
  out.err         = nullptr;

  // 跳过行首空白和空行
  const char *p = line;
  while (*p && isspace((unsigned char)*p)) p++;
  if (!*p) return;

  // 切出 "命令" 和 "参数"。命令与参数之间可以是 ':' 也可以是空格。
  char headRaw[24];
  size_t hn = 0;
  const char *q = p;
  while (*q && *q != ':' && *q != ' ' && *q != '\t' && hn + 1 < sizeof(headRaw)) {
    headRaw[hn++] = *q++;
  }
  headRaw[hn] = '\0';
  while (*q == ' ' || *q == '\t') q++;   // 跳过命令后的空白
  if (*q == ':') q++;
  // 参数前面可能还有空白
  while (*q == ' ' || *q == '\t') q++;
  const char *arg = q;

  char head[24];
  normalizeInto(headRaw, head, sizeof(head));

  // ---- RELEASE_ALL / PING / HELP ----
  if (!strcmp(head, "RELEASE_ALL")) { out.kind = HidAction::RELEASE_ALL; return; }
  if (!strcmp(head, "PING"))        { out.kind = HidAction::PING;        return; }
  if (!strcmp(head, "HELP"))        { out.kind = HidAction::HELP;        return; }
  if (!strcmp(head, "STATUS"))      { out.kind = HidAction::STATUS;      return; }

  if (!strcmp(head, "WIFI")) {
    char sub[24];
    normalizeInto(arg, sub, sizeof(sub));
    if (!strcmp(sub, "SCAN") || !strcmp(sub, "SCAN:FORCE")) {
      out.kind        = HidAction::WIFI_SCAN;
      out.forceRescan = !strcmp(sub, "SCAN:FORCE");
      return;
    }
    setErr(out, "WIFI 只支持 SCAN / SCAN:FORCE");
    return;
  }

  if (!strcmp(head, "TEXT")) {
    if (textCap == 0) { setErr(out, "text buffer too small"); return; }
    // 复制正文时把首尾空白去掉，中间原样保留
    const char *b = arg;
    const char *e = arg + strlen(arg);
    while (e > b && isspace((unsigned char)e[-1])) e--;
    size_t n = (size_t)(e - b);
    if (n >= textCap) { setErr(out, "text too long"); return; }
    memcpy(textOut, b, n);
    textOut[n] = '\0';
    out.text = textOut;
    out.kind = HidAction::TEXT;
    return;
  }

  if (!strcmp(head, "KEY") || !strcmp(head, "KEYDOWN") || !strcmp(head, "KEYUP")) {
    // 组合键：剥掉前面的修饰键
    char rest[64];
    if (strlen(arg) >= sizeof(rest)) { setErr(out, "key name too long"); return; }
    strcpy(rest, arg);

    while (out.modCount < 4) {
      char *plus = strchr(rest, '+');
      if (!plus || plus == rest) break;
      *plus = '\0';
      uint8_t m = modifierByName(rest);
      if (!m) {
        // 不是修饰键，整体当键名：把切掉的 '+' 放回去再退出。
        // 否则 "KEY:ENTER+X" 会被静默截成 "KEY:ENTER"，后半段凭空消失。
        *plus = '+';
        break;
      }
      out.mods[out.modCount++] = m;
      // 把剩余部分往前挪
      memmove(rest, plus + 1, strlen(plus + 1) + 1);
    }

    uint8_t code = 0;
    if (!lookupKeyName(rest, code)) { setErr(out, "unknown key"); return; }
    out.key = code;

    if (!strcmp(head, "KEY")) {
      out.kind = out.modCount ? HidAction::KEY_COMBO : HidAction::KEY_TAP;
    } else if (!strcmp(head, "KEYDOWN")) {
      out.kind = HidAction::KEY_DOWN;
    } else {
      out.kind = HidAction::KEY_UP;
    }
    return;
  }

  if (!strcmp(head, "MOUSE")) {
    char argN[48];
    normalizeInto(arg, argN, sizeof(argN));

    if (!strcmp(argN, "LEFT_CLICK"))   { out.kind = HidAction::MOUSE_CLICK;  out.button = 1; return; }
    if (!strcmp(argN, "RIGHT_CLICK"))  { out.kind = HidAction::MOUSE_CLICK;  out.button = 2; return; }
    if (!strcmp(argN, "MIDDLE_CLICK")) { out.kind = HidAction::MOUSE_CLICK;  out.button = 4; return; }
    if (!strcmp(argN, "DOUBLE_CLICK")) { out.kind = HidAction::MOUSE_DOUBLE; out.button = 1; return; }

    if (!strcmp(argN, "LEFT_DOWN"))    { out.kind = HidAction::MOUSE_DOWN; out.button = 1; return; }
    if (!strcmp(argN, "LEFT_UP"))      { out.kind = HidAction::MOUSE_UP;   out.button = 1; return; }
    if (!strcmp(argN, "RIGHT_DOWN"))   { out.kind = HidAction::MOUSE_DOWN; out.button = 2; return; }
    if (!strcmp(argN, "RIGHT_UP"))     { out.kind = HidAction::MOUSE_UP;   out.button = 2; return; }
    if (!strcmp(argN, "MIDDLE_DOWN"))  { out.kind = HidAction::MOUSE_DOWN; out.button = 4; return; }
    if (!strcmp(argN, "MIDDLE_UP"))    { out.kind = HidAction::MOUSE_UP;   out.button = 4; return; }

    if (!strncmp(argN, "MOVE:", 5)) {
      long dx = 0, dy = 0;
      if (!parsePair(arg + 5, dx, dy)) { setErr(out, "MOVE needs '<dx>,<dy>'"); return; }
      out.kind = HidAction::MOUSE_MOVE;
      out.dx   = (int16_t)dx;
      out.dy   = (int16_t)dy;
      return;
    }

    if (!strncmp(argN, "WHEEL:", 6)) {
      long n = 0;
      if (!parseInt(arg + 6, n)) { setErr(out, "WHEEL needs a number"); return; }
      if (n > 100)  n = 100;
      if (n < -100) n = -100;
      out.kind  = HidAction::MOUSE_WHEEL;
      out.wheel = (int8_t)n;
      return;
    }

    setErr(out, "unknown mouse command");
    return;
  }

  setErr(out, "unknown command");
}
