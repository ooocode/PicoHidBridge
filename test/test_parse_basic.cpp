// ============================================================================
//  HidProtocol 解析层单元测试
//
//  这层是纯函数（不碰硬件、不碰时间），所以测试是确定性的。
//  断言值来自 HID_Keyboard.h 的真实 KEY_* 宏，不是凭空写的数字。
// ============================================================================
#include "test_framework.h"
#include "../HidProtocol.h"

SUITE("parse/basic");

// ---- 辅助：解析一行，返回 HidAction ----
static HidAction parse(const char *line, char *buf = nullptr, size_t cap = 0) {
  static char scratch[1024];
  HidAction a;
  parseCommand(line, a, buf ? buf : scratch, buf ? cap : sizeof(scratch));
  return a;
}

// ---- 基础：空输入与空白 ----
TEST(empty_line_is_NONE_with_no_error) {
  HidAction a = parse("");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NULL(a.err);
}

TEST(whitespace_only_is_NONE_with_no_error) {
  HidAction a = parse("   \t  ");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NULL(a.err);
}

TEST(null_is_not_passed_but_blank_is_silent) {
  // 空行语义：不是错误，是"什么都不做"
  HidAction a = parse("\n");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NULL(a.err);
}

// ---- 无参数命令 ----
TEST(ping) {
  HidAction a = parse("PING");
  CHECK_EQ(a.kind, HidAction::PING);
  CHECK_NULL(a.err);
}

TEST(help) {
  HidAction a = parse("HELP");
  CHECK_EQ(a.kind, HidAction::HELP);
}

TEST(status) {
  HidAction a = parse("STATUS");
  CHECK_EQ(a.kind, HidAction::STATUS);
}

TEST(release_all) {
  HidAction a = parse("RELEASE_ALL");
  CHECK_EQ(a.kind, HidAction::RELEASE_ALL);
}

TEST(release_all_with_underscore_variants_rejected) {
  HidAction a = parse("RELEASE-ALL");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
  CHECK_STR(a.err, "unknown command");
}

// ---- 大小写与空白 ----
TEST(case_insensitive_command) {
  CHECK_EQ(parse("ping").kind, HidAction::PING);
  CHECK_EQ(parse("Ping").kind, HidAction::PING);
  CHECK_EQ(parse("pInG").kind, HidAction::PING);
}

TEST(leading_and_trailing_whitespace_ignored) {
  CHECK_EQ(parse("   PING   ").kind, HidAction::PING);
  CHECK_EQ(parse("\t PING \t").kind, HidAction::PING);
}

TEST(colon_and_space_both_separate_command) {
  HidAction a = parse("KEY:A");
  CHECK_EQ(a.kind, HidAction::KEY_TAP);
  CHECK_EQ(a.key, 'A');

  HidAction b = parse("KEY A");
  CHECK_EQ(b.kind, HidAction::KEY_TAP);
  CHECK_EQ(b.key, 'A');
}

// ---- 未知命令 ----
TEST(unknown_command_sets_err) {
  HidAction a = parse("FOO:BAR");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
  CHECK_STR(a.err, "unknown command");
}

TEST(err_sets_kind_to_NONE) {
  HidAction a = parse("MOUSE:");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}
