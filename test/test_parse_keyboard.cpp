// ============================================================================
//  键盘指令解析
// ============================================================================
#include "test_framework.h"
#include "../HidProtocol.h"

SUITE("parse/keyboard");

static HidAction parse(const char *line) {
  static char scratch[1024];
  HidAction a;
  parseCommand(line, a, scratch, sizeof(scratch));
  return a;
}

// ---- 单个可打印字符 ----
TEST(printable_ascii_char) {
  HidAction a = parse("KEY:A");
  CHECK_EQ(a.kind, HidAction::KEY_TAP);
  CHECK_EQ(a.key, 'A');
  CHECK_EQ(a.modCount, 0);
  CHECK_NULL(a.err);
}

TEST(lowercase_char_is_uppercased) {
  // 键名统一转大写后再查表，所以 KEY:a 等价于 KEY:A。
  // 想输出小写字母得用 TEXT:（见 test_parse_text.cpp）。
  HidAction a = parse("KEY:a");
  CHECK_EQ(a.kind, HidAction::KEY_TAP);
  CHECK_EQ(a.key, 'A');
}

TEST(digit_char) {
  HidAction a = parse("KEY:7");
  CHECK_EQ(a.kind, HidAction::KEY_TAP);
  CHECK_EQ(a.key, '7');
}

TEST(symbol_char) {
  HidAction a = parse("KEY:/");
  CHECK_EQ(a.kind, HidAction::KEY_TAP);
  CHECK_EQ(a.key, '/');
}

// ---- 特殊键名（值取自 HID_Keyboard.h）----
TEST(enter) { CHECK_EQ(parse("KEY:ENTER").key, 0xB0); }
TEST(return_alias) { CHECK_EQ(parse("KEY:RETURN").key, 0xB0); }
TEST(esc) { CHECK_EQ(parse("KEY:ESC").key, 0xB1); }
TEST(escape_alias) { CHECK_EQ(parse("KEY:ESCAPE").key, 0xB1); }
TEST(tab) { CHECK_EQ(parse("KEY:TAB").key, 0xB3); }
TEST(space) { CHECK_EQ(parse("KEY:SPACE").key, ' '); }
TEST(backspace) { CHECK_EQ(parse("KEY:BACKSPACE").key, 0xB2); }
TEST(delete) { CHECK_EQ(parse("KEY:DELETE").key, 0xD4); }
TEST(del_alias) { CHECK_EQ(parse("KEY:DEL").key, 0xD4); }
TEST(insert) { CHECK_EQ(parse("KEY:INSERT").key, 0xD1); }
TEST(home) { CHECK_EQ(parse("KEY:HOME").key, 0xD2); }
TEST(end) { CHECK_EQ(parse("KEY:END").key, 0xD5); }
TEST(pageup) { CHECK_EQ(parse("KEY:PAGEUP").key, 0xD3); }
TEST(pagedown) { CHECK_EQ(parse("KEY:PAGEDOWN").key, 0xD6); }
TEST(capslock) { CHECK_EQ(parse("KEY:CAPSLOCK").key, 0xC1); }
TEST(printscreen) { CHECK_EQ(parse("KEY:PRINTSCREEN").key, 0xCE); }

TEST(arrow_keys) {
  CHECK_EQ(parse("KEY:UP").key, 0xDA);
  CHECK_EQ(parse("KEY:DOWN").key, 0xD9);
  CHECK_EQ(parse("KEY:LEFT").key, 0xD8);
  CHECK_EQ(parse("KEY:RIGHT").key, 0xD7);
}

TEST(arrow_aliases) {
  CHECK_EQ(parse("KEY:UPARROW").key, 0xDA);
  CHECK_EQ(parse("KEY:DOWNARROW").key, 0xD9);
  CHECK_EQ(parse("KEY:LEFTARROW").key, 0xD8);
  CHECK_EQ(parse("KEY:RIGHTARROW").key, 0xD7);
}

TEST(all_f_keys) {
  CHECK_EQ(parse("KEY:F1").key,  0xC2);
  CHECK_EQ(parse("KEY:F2").key,  0xC3);
  CHECK_EQ(parse("KEY:F3").key,  0xC4);
  CHECK_EQ(parse("KEY:F4").key,  0xC5);
  CHECK_EQ(parse("KEY:F5").key,  0xC6);
  CHECK_EQ(parse("KEY:F6").key,  0xC7);
  CHECK_EQ(parse("KEY:F7").key,  0xC8);
  CHECK_EQ(parse("KEY:F8").key,  0xC9);
  CHECK_EQ(parse("KEY:F9").key,  0xCA);
  CHECK_EQ(parse("KEY:F10").key, 0xCB);
  CHECK_EQ(parse("KEY:F11").key, 0xCC);
  CHECK_EQ(parse("KEY:F12").key, 0xCD);
}

TEST(key_names_case_insensitive) {
  CHECK_EQ(parse("KEY:enter").key, 0xB0);
  CHECK_EQ(parse("KEY:Enter").key, 0xB0);
  CHECK_EQ(parse("KEY:f12").key, 0xCD);
}

TEST(key_names_trimmed) {
  CHECK_EQ(parse("KEY:  ENTER  ").key, 0xB0);
}

// ---- 组合键 ----
TEST(ctrl_combo) {
  HidAction a = parse("KEY:CTRL+S");
  CHECK_EQ(a.kind, HidAction::KEY_COMBO);
  CHECK_EQ(a.modCount, 1);
  CHECK_EQ(a.mods[0], 0x80);   // MOD_CTRL
  CHECK_EQ(a.key, 'S');
}

TEST(two_modifier_combo) {
  HidAction a = parse("KEY:CTRL+SHIFT+ESC");
  CHECK_EQ(a.kind, HidAction::KEY_COMBO);
  CHECK_EQ(a.modCount, 2);
  CHECK_EQ(a.mods[0], 0x80);   // CTRL
  CHECK_EQ(a.mods[1], 0x81);   // SHIFT
  CHECK_EQ(a.key, 0xB1);       // ESC
}

TEST(three_modifier_combo) {
  HidAction a = parse("KEY:CTRL+SHIFT+ALT+A");
  CHECK_EQ(a.kind, HidAction::KEY_COMBO);
  CHECK_EQ(a.modCount, 3);
  CHECK_EQ(a.mods[0], 0x80);
  CHECK_EQ(a.mods[1], 0x81);
  CHECK_EQ(a.mods[2], 0x82);
  CHECK_EQ(a.key, 'A');
}

TEST(four_modifier_combo) {
  HidAction a = parse("KEY:CTRL+SHIFT+ALT+GUI+A");
  CHECK_EQ(a.modCount, 4);
  CHECK_EQ(a.mods[3], 0x83);   // GUI
  CHECK_EQ(a.key, 'A');
}

TEST(modifier_aliases) {
  CHECK_EQ(parse("KEY:CONTROL+A").mods[0], 0x80);
  CHECK_EQ(parse("KEY:WIN+A").mods[0], 0x83);
  CHECK_EQ(parse("KEY:META+A").mods[0], 0x83);
  CHECK_EQ(parse("KEY:GUI+A").mods[0], 0x83);
}

TEST(single_modifier_as_key) {
  // KEY:SHIFT 表示"按一下 Shift"，不是组合键
  HidAction a = parse("KEY:SHIFT");
  CHECK_EQ(a.kind, HidAction::KEY_TAP);
  CHECK_EQ(a.modCount, 0);
  CHECK_EQ(a.key, 0x81);
}

// ---- KEYDOWN / KEYUP ----
TEST(keydown) {
  HidAction a = parse("KEYDOWN:W");
  CHECK_EQ(a.kind, HidAction::KEY_DOWN);
  CHECK_EQ(a.key, 'W');
}

TEST(keyup) {
  HidAction a = parse("KEYUP:W");
  CHECK_EQ(a.kind, HidAction::KEY_UP);
  CHECK_EQ(a.key, 'W');
}

TEST(keydown_with_modifier) {
  HidAction a = parse("KEYDOWN:CTRL+A");
  CHECK_EQ(a.kind, HidAction::KEY_DOWN);
  CHECK_EQ(a.modCount, 1);
}

// ---- 错误 ----
TEST(unknown_key_name) {
  HidAction a = parse("KEY:NOTAKEY");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
  CHECK_STR(a.err, "unknown key");
}

TEST(empty_key_name) {
  HidAction a = parse("KEY:");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}

TEST(trailing_plus_treated_as_name) {
  // "CTRL+" 剥掉 CTRL 后剩空串，lookupKeyName 应拒绝
  HidAction a = parse("KEY:CTRL+");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}

TEST(non_ascii_char_rejected) {
  // 单个字节 >0x7E 不是可打印 ASCII
  HidAction a = parse("KEY:\x01");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}
