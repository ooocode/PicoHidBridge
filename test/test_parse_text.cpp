// ============================================================================
//  TEXT 与 WIFI 指令解析
//
//  TEXT 是唯一把原始内容拷进调用方缓冲的指令，边界最多，重点测这里。
// ============================================================================
#include "test_framework.h"
#include "../HidProtocol.h"

SUITE("parse/text");

static HidAction parse(const char *line, char *buf, size_t cap) {
  HidAction a;
  parseCommand(line, a, buf, cap);
  return a;
}

// ---- 基本 ----
TEST(simple_text) {
  char buf[64];
  HidAction a = parse("TEXT:hello world", buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::TEXT);
  CHECK_NOT_NULL(a.text);
  CHECK_STR(buf, "hello world");
  CHECK(a.text == buf);
  CHECK_NULL(a.err);
}

TEST(text_preserves_inner_spaces) {
  char buf[64];
  parse("TEXT:a  b   c", buf, sizeof(buf));
  CHECK_STR(buf, "a  b   c");
}

TEST(text_trims_trailing_spaces) {
  char buf[64];
  parse("TEXT:hi   ", buf, sizeof(buf));
  CHECK_STR(buf, "hi");
}

TEST(text_preserves_special_chars) {
  char buf[64];
  parse("TEXT:a+b=c:d,e;f", buf, sizeof(buf));
  CHECK_STR(buf, "a+b=c:d,e;f");
}

TEST(text_preserves_case) {
  char buf[64];
  parse("TEXT:HelloWorld", buf, sizeof(buf));
  CHECK_STR(buf, "HelloWorld");
}

TEST(empty_text_is_accepted) {
  char buf[64];
  HidAction a = parse("TEXT:", buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::TEXT);
  CHECK_STR(buf, "");
  CHECK_NULL(a.err);
}

TEST(text_after_space_separator) {
  char buf[64];
  HidAction a = parse("TEXT hello", buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::TEXT);
  CHECK_STR(buf, "hello");
}

// ---- 容量边界 ----
TEST(text_exactly_fits_capacity) {
  // cap=8 可容纳 7 字符 + '\0'
  char buf[8];
  HidAction a = parse("TEXT:1234567", buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::TEXT);
  CHECK_STR(buf, "1234567");
}

TEST(text_one_over_capacity_rejected) {
  char buf[8];
  HidAction a = parse("TEXT:12345678", buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
  CHECK_STR(a.err, "text too long");
}

TEST(text_zero_capacity_is_error_not_crash) {
  char dummy = 'x';
  HidAction a = parse("TEXT:hi", &dummy, 0);
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
  CHECK_STR(a.err, "text buffer too small");
}

TEST(text_long_payload_no_overflow) {
  // 1KB 正文配 32 字节缓冲，必须报错且不越界
  char big[1200];
  std::memset(big, 'A', sizeof(big) - 1);
  big[sizeof(big) - 1] = '\0';

  char line[1300];
  std::snprintf(line, sizeof(line), "TEXT:%s", big);

  char buf[32];
  std::memset(buf, 0x7F, sizeof(buf));   // 哨兵
  HidAction a = parse(line, buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_STR(a.err, "text too long");
  // 报错时不应写入缓冲
  CHECK_EQ((unsigned char)buf[0], 0x7F);
}

// ---- 大量键名组合不应被 TEXT 抢走 ----
TEST(text_prefix_not_confused_with_others) {
  char buf[64];
  CHECK_EQ(parse("TEXT:PING", buf, sizeof(buf)).kind, HidAction::TEXT);
  CHECK_STR(buf, "PING");
  char buf2[64];
  CHECK_EQ(parse("TEXT:KEY:A", buf2, sizeof(buf2)).kind, HidAction::TEXT);
  CHECK_STR(buf2, "KEY:A");
}

// ════════════════════════════════════════════════════════════════════
//  WIFI
// ════════════════════════════════════════════════════════════════════
SUITE("parse/wifi");

TEST(wifi_scan) {
  char buf[16];
  HidAction a = parse("WIFI:SCAN", buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::WIFI_SCAN);
  CHECK(!a.forceRescan);
  CHECK_NULL(a.err);
}

TEST(wifi_scan_force) {
  char buf[16];
  HidAction a = parse("WIFI:SCAN:FORCE", buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::WIFI_SCAN);
  CHECK(a.forceRescan);
}

TEST(wifi_subcommand_case_insensitive) {
  char buf[16];
  CHECK(parse("wifi:scan:force", buf, sizeof(buf)).forceRescan);
}

TEST(wifi_unknown_subcommand) {
  char buf[16];
  HidAction a = parse("WIFI:CONNECT", buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
  CHECK_STR(a.err, "WIFI 只支持 SCAN / SCAN:FORCE");
}

TEST(wifi_no_subcommand) {
  char buf[16];
  HidAction a = parse("WIFI", buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::NONE);
  CHECK_NOT_NULL(a.err);
}

TEST(wifi_scan_not_confused_with_scan_prefix) {
  // "SCANX" 不该被当成 SCAN
  char buf[16];
  HidAction a = parse("WIFI:SCANX", buf, sizeof(buf));
  CHECK_EQ(a.kind, HidAction::NONE);
}
