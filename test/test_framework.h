// ============================================================================
//  极简断言框架 —— 不引第三方依赖，单文件、零配置。
//  故意保持笨拙：失败立即记录并继续跑完，最后统一汇总，方便一次看全。
// ============================================================================
#pragma once

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <exception>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace tf {

struct Failure {
  std::string suite;
  std::string name;
  std::string what;
  std::string file;
  int         line = 0;
};

struct Case {
  std::string suite;
  std::string name;
  std::function<void()> fn;
};

inline std::vector<Case> &cases() {
  static std::vector<Case> c;
  return c;
}

namespace detail {
// 当前源文件最近一次 SUITE() 设定的名字。TEST 注册时读它。
inline std::string fileSuite = "";
}  // namespace detail

inline std::vector<Failure> &failures() {
  static std::vector<Failure> f;
  return f;
}

inline int &assertions() {
  static int n = 0;
  return n;
}

inline std::string &currentSuite() {
  static std::string s;
  return s;
}

inline std::string &currentName() {
  static std::string s;
  return s;
}

// 每检查一条记一次；失败时连同当前用例名一起存下来。
inline void tally() { assertions()++; }

inline void record(const char *file, int line, const std::string &what) {
  failures().push_back(
      {currentSuite(), currentName(), what, file, line});
}

// 注册器：TEST 宏展开时构造，把"当前文件的 SUITE + 本用例名"塞进 cases()。
struct Registrar {
  Registrar(const char *name, std::function<void()> fn) {
    cases().push_back({detail::fileSuite, name, std::move(fn)});
  }
};

}  // namespace tf

// 每个测试文件开头写 SUITE("名字");，之后所有 TEST 都归到这个 suite。
// 同一文件可多次使用 SUITE()（按行号生成唯一变量），常用于一个文件测两个主题。
#define TF_JOIN2(a, b) a##b
#define TF_JOIN(a, b) TF_JOIN2(a, b)

#define SUITE(s)                                                          \
  [[maybe_unused]] static const bool TF_JOIN(tf_suite_set_, __LINE__) =   \
      (tf::detail::fileSuite = (s), true)

#define TEST(name)                                                        \
  static void TF_JOIN(tf_test_, name)();                                  \
  static tf::Registrar TF_JOIN(tf_reg_, name){#name,                      \
                                             TF_JOIN(tf_test_, name)};    \
  static void TF_JOIN(tf_test_, name)()

#define CHECK(cond)                                                       \
  do {                                                                    \
    tf::tally();                                                          \
    if (!(cond)) tf::record(__FILE__, __LINE__, "CHECK(" #cond ")");       \
  } while (0)

#define CHECK_EQ(a, b)                                                    \
  do {                                                                    \
    tf::tally();                                                          \
    const long long tf_a_ = (long long)(a);                               \
    const long long tf_b_ = (long long)(b);                               \
    if (tf_a_ != tf_b_) {                                                 \
      char tf_buf_[512];                                                  \
      std::snprintf(tf_buf_, sizeof(tf_buf_),                             \
                    "CHECK_EQ(%s, %s): got %lld, want %lld",              \
                    #a, #b, tf_a_, tf_b_);                                \
      tf::record(__FILE__, __LINE__, tf_buf_);                            \
    }                                                                     \
  } while (0)

#define CHECK_STR(a, b)                                                   \
  do {                                                                    \
    tf::tally();                                                          \
    const char *tf_a_ = (a);                                              \
    const char *tf_b_ = (b);                                              \
    const bool tf_same_ =                                                 \
        (tf_a_ == nullptr && tf_b_ == nullptr) ||                         \
        (tf_a_ != nullptr && tf_b_ != nullptr &&                          \
         std::strcmp(tf_a_, tf_b_) == 0);                                 \
    if (!tf_same_) {                                                      \
      char tf_buf_[512];                                                  \
      std::snprintf(tf_buf_, sizeof(tf_buf_),                             \
                    "CHECK_STR(%s, %s): \"%s\" vs \"%s\"", #a, #b,        \
                    tf_a_ ? tf_a_ : "(null)", tf_b_ ? tf_b_ : "(null)");  \
      tf::record(__FILE__, __LINE__, tf_buf_);                            \
    }                                                                     \
  } while (0)

#define CHECK_NULL(p) CHECK((p) == nullptr)
#define CHECK_NOT_NULL(p) CHECK((p) != nullptr)

// 测试可执行文件的主函数。
#define TF_MAIN()                                                         \
  int main() {                                                            \
    for (const auto &c : tf::cases()) {                                   \
      tf::currentSuite() = c.suite;                                       \
      tf::currentName()  = c.name;                                        \
      try {                                                               \
        c.fn();                                                           \
      } catch (const std::exception &e) {                                 \
        tf::record(__FILE__, __LINE__,                                    \
                   std::string("threw: ") + e.what());                    \
      } catch (...) {                                                     \
        tf::record(__FILE__, __LINE__, "threw unknown exception");        \
      }                                                                   \
    }                                                                     \
    for (const auto &f : tf::failures()) {                                \
      std::printf("FAIL [%s] %s\n  at %s:%d\n", f.suite.c_str(),          \
                  f.name.c_str(), f.file.c_str(), f.line);                \
    }                                                                     \
    std::printf("\n%d assertions across %zu tests, %zu failure(s)\n",     \
                tf::assertions(), tf::cases().size(),                     \
                tf::failures().size());                                   \
    return tf::failures().empty() ? 0 : 1;                                \
  }
