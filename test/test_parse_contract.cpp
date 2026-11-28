// ============================================================================
//  跨指令的契约与鲁棒性测试
//
//  这几条不是"某条命令对不对"，而是解析层作为整体必须成立的保证：
//  - 每条命令的 kind 判定互斥、无串台
//  - 超长/畸形输入不崩溃、不越界
//  - HidAction 的默认值与注释里的契约一致
// ============================================================================
#include "test_framework.h"
#include "../HidProtocol.h"

SUITE("parse/contract");

static HidAction parse(const char *line, char *buf = nullptr, size_t cap = 0) {
  static char scratch[1024];
  HidAction a;
  parseCommand(line, a, buf ? buf : scratch, buf ? cap : sizeof(scratch));
  return a;
}

// ---- 成功解析的通用不变量 ----
TEST(success_implies_no_err_and_kind_not_none) {
  const char *good[] = {
    "PING", "HELP", "STATUS", "RELEASE_ALL",
    "KEY:A", "KEYDOWN:A", "KEYUP:A", "KEY:CTRL+A",
    "MOUSE:LEFT_CLICK", "MOUSE:DOUBLE_CLICK", "MOUSE:LEFT_DOWN",
    "MOUSE:MOVE:1,2", "MOUSE:WHEEL:1",
    "TEXT:x", "WIFI:SCAN", "WIFI:SCAN:FORCE",
  };
  for (const char *cmd : good) {
    char buf[64];
    HidAction a = parse(cmd, buf, sizeof(buf));
    if (a.kind == HidAction::NONE || a.err != nullptr) {
      tf::tally();
      tf::record(__FILE__, __LINE__,
                 std::string("expected success for: ") + cmd);
    } else {
      tf::tally();
    }
  }
}

TEST(error_implies_kind_none_and_err_set) {
  const char *bad[] = {
    "NOPE", "KEY:", "KEY:NOTAKEY", "MOUSE:FLY", "MOUSE:WHEEL:abc",
    "MOUSE:MOVE:x,y", "WIFI:NOPE", "KEY:CTRL+",
  };
  for (const char *cmd : bad) {
    HidAction a = parse(cmd);
    tf::tally();
    if (a.kind != HidAction::NONE || a.err == nullptr) {
      tf::record(__FILE__, __LINE__,
                 std::string("expected error for: ") + cmd);
    }
  }
}

// ---- 每次解析都应重置字段，不残留上一条的状态 ----
TEST(state_does_not_leak_between_parses) {
  char buf[64];
  HidAction a;

  // 先解析一条带修饰键和位移的命令
  parseCommand("KEY:CTRL+SHIFT+M", a, buf, sizeof(buf));
  CHECK_EQ(a.modCount, 2);
  CHECK_EQ(a.key, 'M');

  // 再解析一条无关命令，修饰键计数必须归零
  parseCommand("PING", a, buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::PING);
  CHECK_EQ(a.modCount, 0);

  // 位移字段也应回到 0
  parseCommand("MOUSE:MOVE:99,88", a, buf, sizeof(buf));
  CHECK_EQ(a.dx, 99);
  parseCommand("PING", a, buf, sizeof(buf));
  CHECK_EQ(a.dx, 0);
  CHECK_EQ(a.dy, 0);

  // forceRescan 同理
  parseCommand("WIFI:SCAN:FORCE", a, buf, sizeof(buf));
  CHECK(a.forceRescan);
  parseCommand("WIFI:SCAN", a, buf, sizeof(buf));
  CHECK(!a.forceRescan);
}

// ---- 超长输入 ----
TEST(overlong_command_word_does_not_crash) {
  // 命令词缓冲只有 24 字节，超长时应安全截断后报未知命令
  char line[200];
  std::memset(line, 'A', sizeof(line) - 1);
  line[sizeof(line) - 1] = '\0';

  HidAction a = parse(line);
  CHECK_EQ(a.kind, HidAction::NONE);
  // 截断后是未知命令，但绝不能越界
  CHECK_NOT_NULL(a.err);
}

TEST(overlong_mouse_argument_does_not_crash) {
  char line[300];
  std::memset(line, 'M', sizeof(line) - 1);
  line[sizeof(line) - 1] = '\0';
  std::memcpy(line, "MOUSE:", 6);

  HidAction a = parse(line);
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}

TEST(very_long_key_name_rejected) {
  char line[300];
  std::memset(line, 'K', sizeof(line) - 1);
  line[sizeof(line) - 1] = '\0';
  std::memcpy(line, "KEY:", 4);

  HidAction a = parse(line);
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_STR(a.err, "key name too long");
}

// ---- 畸形输入 ----
TEST(many_colons_do_not_crash) {
  HidAction a = parse("KEY:A:B:C:D");
  // "A:B:C:D" 不是合法键名
  CHECK_EQ(a.kind, HidAction::NONE);
}

TEST(many_pluses_not_all_modifiers) {
  HidAction a = parse("KEY:A+B+C+D+E");
  // 第一个 '+' 前是 "A"，不是修饰键 → 整体当键名 → 找不到
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_STR(a.err, "unknown key");
}

// ---- 回归：非修饰键后面的 "+xxx" 不能静默丢弃 ----
TEST(non_modifier_with_suffix_is_rejected_not_truncated) {
  // 曾经的 bug：*plus 被提前置 '\0'，'X' 凭空消失，KEY:ENTER+X 变成按 ENTER。
  // 指令做动作是可以静默改语义的领域，宁可报错也不能猜。
  HidAction a = parse("KEY:ENTER+X");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
  CHECK_STR(a.err, "unknown key");
}

TEST(non_modifier_suffix_never_silently_becomes_base_key) {
  const char *tricky[] = {
    "KEY:ENTER+X", "KEY:A+B", "KEY:ESC+CTRL", "KEY:F1+SHIFT",
    "KEYDOWN:W+W", "KEYUP:TAB+ALT",
  };
  for (const char *cmd : tricky) {
    HidAction a = parse(cmd);
    tf::tally();
    if (a.kind != HidAction::NONE) {
      tf::record(__FILE__, __LINE__,
                 std::string("silently accepted: ") + cmd);
    }
  }
}

// ---- 回归：复用 HidAction 时不能残留上一条的字段 ----
TEST(all_payload_fields_reset_on_reuse) {
  char buf[64];
  HidAction a;

  parseCommand("MOUSE:MOVE:99,88", a, buf, sizeof(buf));
  CHECK_EQ(a.dx, 99);
  CHECK_EQ(a.dy, 88);

  parseCommand("PING", a, buf, sizeof(buf));
  CHECK_EQ(a.dx, 0);
  CHECK_EQ(a.dy, 0);

  parseCommand("MOUSE:WHEEL:55", a, buf, sizeof(buf));
  CHECK_EQ(a.wheel, 55);
  parseCommand("PING", a, buf, sizeof(buf));
  CHECK_EQ(a.wheel, 0);

  parseCommand("MOUSE:RIGHT_CLICK", a, buf, sizeof(buf));
  CHECK_EQ(a.button, 2);
  parseCommand("PING", a, buf, sizeof(buf));
  CHECK_EQ(a.button, 0);

  parseCommand("KEY:CTRL+SHIFT+M", a, buf, sizeof(buf));
  CHECK_EQ(a.modCount, 2);
  parseCommand("KEY:A", a, buf, sizeof(buf));
  CHECK_EQ(a.modCount, 0);
  CHECK_EQ(a.mods[0], 0);
  CHECK_EQ(a.mods[1], 0);
}

TEST(leading_plus_is_not_treated_as_modifier) {
  HidAction a = parse("KEY:+A");
  // plus == rest 时跳出循环，整体 "+A" 当键名 → 未知
  CHECK_EQ(a.kind, HidAction::NONE);
}

TEST(modifier_overflow_beyond_four) {
  // 5 个修饰键：最多收 4 个，剩下的 "SHIFT+A" 当键名 → 未知
  HidAction a = parse("KEY:CTRL+SHIFT+ALT+GUI+SHIFT+A");
  CHECK_EQ(a.kind, HidAction::NONE);
}

// ---- 键名别名一致性 ----
TEST(aliases_map_to_same_code) {
  const struct { const char *a; const char *b; } pairs[] = {
    {"ENTER", "RETURN"}, {"ESC", "ESCAPE"}, {"DELETE", "DEL"},
    {"UP", "UPARROW"}, {"DOWN", "DOWNARROW"},
    {"LEFT", "LEFTARROW"}, {"RIGHT", "RIGHTARROW"},
  };
  for (auto &p : pairs) {
    char l1[64] = "KEY:", l2[64] = "KEY:";
    std::strcat(l1, p.a);
    std::strcat(l2, p.b);
    uint8_t k1 = parse(l1).key;
    uint8_t k2 = parse(l2).key;
    tf::tally();
    if (k1 != k2) {
      tf::record(__FILE__, __LINE__,
                 std::string("alias mismatch: ") + p.a + " vs " + p.b);
    }
  }
}

// ---- 修饰键可作独立按键 ----
TEST(all_four_modifiers_usable_as_standalone_keys) {
  CHECK_EQ(parse("KEY:CTRL").kind,    HidAction::KEY_TAP);
  CHECK_EQ(parse("KEY:CTRL").key,     0x80);
  CHECK_EQ(parse("KEY:SHIFT").key,    0x81);
  CHECK_EQ(parse("KEY:ALT").key,      0x82);
  CHECK_EQ(parse("KEY:GUI").key,      0x83);
}

// ---- text 指针契约 ----
TEST(text_is_null_for_non_text_commands) {
  char buf[64];
  CHECK_NULL(parse("PING", buf, sizeof(buf)).text);
  CHECK_NULL(parse("KEY:A", buf, sizeof(buf)).text);
  CHECK_NULL(parse("MOUSE:MOVE:1,1", buf, sizeof(buf)).text);
}

TEST(text_points_into_caller_buffer) {
  char buf[64];
  HidAction a = parse("TEXT:abc", buf, sizeof(buf));
  CHECK(a.text == buf);
}
