// ============================================================================
//  鼠标指令解析
//
//  按钮码：1=左 2=右 4=中（与 Mouse.press 的位掩码一致）
// ============================================================================
#include "test_framework.h"
#include "../HidProtocol.h"

SUITE("parse/mouse");

static HidAction parse(const char *line) {
  static char scratch[1024];
  HidAction a;
  parseCommand(line, a, scratch, sizeof(scratch));
  return a;
}

// ---- 单击 ----
TEST(left_click) {
  HidAction a = parse("MOUSE:LEFT_CLICK");
  CHECK_EQ(a.kind, HidAction::MOUSE_CLICK);
  CHECK_EQ(a.button, 1);
  CHECK_NULL(a.err);
}

TEST(right_click) {
  HidAction a = parse("MOUSE:RIGHT_CLICK");
  CHECK_EQ(a.kind, HidAction::MOUSE_CLICK);
  CHECK_EQ(a.button, 2);
}

TEST(middle_click) {
  HidAction a = parse("MOUSE:MIDDLE_CLICK");
  CHECK_EQ(a.kind, HidAction::MOUSE_CLICK);
  CHECK_EQ(a.button, 4);
}

TEST(double_click) {
  HidAction a = parse("MOUSE:DOUBLE_CLICK");
  CHECK_EQ(a.kind, HidAction::MOUSE_DOUBLE);
  CHECK_EQ(a.button, 1);
}

// ---- 按下 / 抬起 ----
TEST(down_up_pairs) {
  CHECK_EQ(parse("MOUSE:LEFT_DOWN").kind,  HidAction::MOUSE_DOWN);
  CHECK_EQ(parse("MOUSE:LEFT_DOWN").button, 1);
  CHECK_EQ(parse("MOUSE:LEFT_UP").kind,    HidAction::MOUSE_UP);
  CHECK_EQ(parse("MOUSE:LEFT_UP").button,  1);

  CHECK_EQ(parse("MOUSE:RIGHT_DOWN").kind,  HidAction::MOUSE_DOWN);
  CHECK_EQ(parse("MOUSE:RIGHT_DOWN").button, 2);
  CHECK_EQ(parse("MOUSE:RIGHT_UP").kind,    HidAction::MOUSE_UP);
  CHECK_EQ(parse("MOUSE:RIGHT_UP").button,  2);

  CHECK_EQ(parse("MOUSE:MIDDLE_DOWN").kind,  HidAction::MOUSE_DOWN);
  CHECK_EQ(parse("MOUSE:MIDDLE_DOWN").button, 4);
  CHECK_EQ(parse("MOUSE:MIDDLE_UP").kind,    HidAction::MOUSE_UP);
  CHECK_EQ(parse("MOUSE:MIDDLE_UP").button,  4);
}

// ---- 移动 ----
TEST(move_positive) {
  HidAction a = parse("MOUSE:MOVE:50,30");
  CHECK_EQ(a.kind, HidAction::MOUSE_MOVE);
  CHECK_EQ(a.dx, 50);
  CHECK_EQ(a.dy, 30);
}

TEST(move_negative) {
  HidAction a = parse("MOUSE:MOVE:-50,-30");
  CHECK_EQ(a.kind, HidAction::MOUSE_MOVE);
  CHECK_EQ(a.dx, -50);
  CHECK_EQ(a.dy, -30);
}

TEST(move_mixed_sign) {
  HidAction a = parse("MOUSE:MOVE:100,-100");
  CHECK_EQ(a.dx, 100);
  CHECK_EQ(a.dy, -100);
}

TEST(move_zero) {
  HidAction a = parse("MOUSE:MOVE:0,0");
  CHECK_EQ(a.kind, HidAction::MOUSE_MOVE);
  CHECK_EQ(a.dx, 0);
  CHECK_EQ(a.dy, 0);
}

TEST(move_large_value_not_clamped_at_parse_layer) {
  // 分段是执行层 moveMouse() 的事，解析层原样保留
  HidAction a = parse("MOUSE:MOVE:5000,5000");
  CHECK_EQ(a.kind, HidAction::MOUSE_MOVE);
  CHECK_EQ(a.dx, 5000);
}

TEST(move_semicolon_separator_rejected) {
  HidAction a = parse("MOUSE:MOVE:50;30");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}

TEST(move_missing_dy) {
  HidAction a = parse("MOUSE:MOVE:50");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
  CHECK_STR(a.err, "MOVE needs '<dx>,<dy>'");
}

TEST(move_missing_dx) {
  HidAction a = parse("MOUSE:MOVE:,30");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}

TEST(move_non_numeric) {
  HidAction a = parse("MOUSE:MOVE:abc,def");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}

TEST(move_trailing_garbage) {
  HidAction a = parse("MOUSE:MOVE:50,30x");
  CHECK_EQ(a.kind, HidAction::NONE);
}

TEST(move_with_spaces_around_numbers) {
  HidAction a = parse("MOUSE:MOVE: 50 , 30 ");
  CHECK_EQ(a.kind, HidAction::MOUSE_MOVE);
  CHECK_EQ(a.dx, 50);
  CHECK_EQ(a.dy, 30);
}

// ---- 滚轮 ----
TEST(wheel_positive) {
  HidAction a = parse("MOUSE:WHEEL:3");
  CHECK_EQ(a.kind, HidAction::MOUSE_WHEEL);
  CHECK_EQ(a.wheel, 3);
}

TEST(wheel_negative) {
  HidAction a = parse("MOUSE:WHEEL:-3");
  CHECK_EQ(a.kind, HidAction::MOUSE_WHEEL);
  CHECK_EQ(a.wheel, -3);
}

TEST(wheel_zero) {
  HidAction a = parse("MOUSE:WHEEL:0");
  CHECK_EQ(a.kind, HidAction::MOUSE_WHEEL);
  CHECK_EQ(a.wheel, 0);
}

TEST(wheel_clamped_high) {
  HidAction a = parse("MOUSE:WHEEL:999");
  CHECK_EQ(a.kind, HidAction::MOUSE_WHEEL);
  CHECK_EQ(a.wheel, 100);
}

TEST(wheel_clamped_low) {
  HidAction a = parse("MOUSE:WHEEL:-999");
  CHECK_EQ(a.kind, HidAction::MOUSE_WHEEL);
  CHECK_EQ(a.wheel, -100);
}

TEST(wheel_overflow_does_not_wrap) {
  // 关键回归：未经裁剪的 int8_t 强转会让 999 变成 -25 之类的错值
  int8_t w = parse("MOUSE:WHEEL:999").wheel;
  CHECK(w > 0);
  CHECK_EQ(w, 100);
}

TEST(wheel_non_numeric) {
  HidAction a = parse("MOUSE:WHEEL:abc");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
  CHECK_STR(a.err, "WHEEL needs a number");
}

TEST(wheel_missing_arg) {
  HidAction a = parse("MOUSE:WHEEL:");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}

// ---- 错误 ----
TEST(unknown_mouse_command) {
  HidAction a = parse("MOUSE:FLY");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
  CHECK_STR(a.err, "unknown mouse command");
}

TEST(empty_mouse_arg) {
  HidAction a = parse("MOUSE:");
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}

TEST(mouse_case_insensitive) {
  CHECK_EQ(parse("mouse:left_click").kind, HidAction::MOUSE_CLICK);
  CHECK_EQ(parse("MOUSE:left_click").button, 1);
}
