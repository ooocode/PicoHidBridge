// ============================================================================
//  lookupKeyName() —— 独立公开 API 的直接测试
//
//  parseCommand 内部也走这条路径，但这里直接测它，好处是失败时能立刻区分
//  "查表错了"还是"指令分发错了"。
// ============================================================================
#include "test_framework.h"
#include "../HidProtocol.h"

SUITE("lookup");

static bool lookup(const char *name, uint8_t &out) {
  out = 0xEE;   // 哨兵：失败时不应被写入
  return lookupKeyName(name, out);
}

TEST(known_names) {
  uint8_t v = 0;
  CHECK(lookup("ENTER", v));   CHECK_EQ(v, 0xB0);
  CHECK(lookup("ESC", v));     CHECK_EQ(v, 0xB1);
  CHECK(lookup("TAB", v));     CHECK_EQ(v, 0xB3);
  CHECK(lookup("F12", v));     CHECK_EQ(v, 0xCD);
  CHECK(lookup("UP", v));      CHECK_EQ(v, 0xDA);
}

TEST(case_insensitive) {
  uint8_t v = 0;
  CHECK(lookup("enter", v));   CHECK_EQ(v, 0xB0);
  CHECK(lookup("Enter", v));   CHECK_EQ(v, 0xB0);
  CHECK(lookup("eNtEr", v));   CHECK_EQ(v, 0xB0);
}

TEST(surrounding_whitespace_ignored) {
  uint8_t v = 0;
  CHECK(lookup("  ENTER  ", v)); CHECK_EQ(v, 0xB0);
  CHECK(lookup("\tESC\t", v));   CHECK_EQ(v, 0xB1);
}

TEST(single_printable_char_returns_itself) {
  uint8_t v = 0;
  CHECK(lookup("A", v));  CHECK_EQ(v, 'A');
  CHECK(lookup("0", v));  CHECK_EQ(v, '0');
  CHECK(lookup("!", v));  CHECK_EQ(v, '!');
  CHECK(lookup("/", v));  CHECK_EQ(v, '/');
}

TEST(single_char_is_uppercased) {
  uint8_t v = 0;
  CHECK(lookup("a", v));
  CHECK_EQ(v, 'A');   // normalizeInto 转大写，所以等价于 'A'
}

TEST(standalone_modifiers) {
  uint8_t v = 0;
  CHECK(lookup("CTRL", v));    CHECK_EQ(v, 0x80);
  CHECK(lookup("CONTROL", v)); CHECK_EQ(v, 0x80);
  CHECK(lookup("SHIFT", v));   CHECK_EQ(v, 0x81);
  CHECK(lookup("ALT", v));     CHECK_EQ(v, 0x82);
  CHECK(lookup("GUI", v));     CHECK_EQ(v, 0x83);
  CHECK(lookup("WIN", v));     CHECK_EQ(v, 0x83);
  CHECK(lookup("META", v));    CHECK_EQ(v, 0x83);
}

TEST(unknown_name_returns_false) {
  uint8_t v = 0;
  CHECK(!lookup("NOTAKEY", v));
  CHECK(!lookup("ABC", v));
}

TEST(failed_lookup_does_not_write_output) {
  uint8_t v = 0xEE;
  lookupKeyName("NOPE", v);
  CHECK_EQ(v, 0xEE);   // 失败路径不能动调用方的输出
}

TEST(empty_name_returns_false) {
  uint8_t v = 0xEE;
  CHECK(!lookup("", v));
  CHECK_EQ(v, 0xEE);
}

TEST(whitespace_only_returns_false) {
  uint8_t v = 0xEE;
  CHECK(!lookup("   ", v));
  CHECK_EQ(v, 0xEE);
}

TEST(null_like_control_char_rejected) {
  uint8_t v = 0xEE;
  // 0x01 不在可打印范围，也不是键名
  CHECK(!lookup("\x01", v));
}

TEST(two_char_name_not_treated_as_char) {
  uint8_t v = 0xEE;
  // "AB" 两字符，不应走单字符分支
  CHECK(!lookup("AB", v));
  CHECK_EQ(v, 0xEE);
}

TEST(very_long_name_does_not_crash) {
  uint8_t v = 0xEE;
  char big[200];
  std::memset(big, 'Z', sizeof(big) - 1);
  big[sizeof(big) - 1] = '\0';
  // norm 缓冲只有 32 字节，应安全截断
  CHECK(!lookup(big, v));
}
