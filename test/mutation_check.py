# ============================================================================
#  突变验证：往 HidProtocol.cpp 里注入已知 bug，确认测试套件会变红。
#
#  为什么需要它：测试全绿只证明"当前代码通过了测试"，不证明"测试能抓 bug"。
#  一个断言写错的测试可能永远绿着。这里逐条注入真实 bug，每条都必须被捕获。
#
#  用法：python test/mutation_check.py
# ============================================================================
import io
import os
import subprocess
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "HidProtocol.cpp")
TEST_DIR = os.path.join(ROOT, "test")

# (描述, 原文, 替换为)
MUTATIONS = [
    ("PING 不再识别",
     'if (!strcmp(head, "PING"))        { out.kind = HidAction::PING;        return; }',
     '/* removed */'),

    ("命令不再转大写",
     "dst[n++] = (char)toupper((unsigned char)*p);",
     "dst[n++] = (char)*p;"),

    ("组合键修饰键不再累加",
     "out.mods[out.modCount++] = m;",
     "out.mods[0] = m;"),

    ("滚轮不裁剪到 ±100",
     "if (n > 100)  n = 100;\n      if (n < -100) n = -100;",
     ""),

    ("TEXT 不检查容量",
     'if (n >= textCap) { setErr(out, "text too long"); return; }',
     ""),

    ("MOVE 允许缺 dy",
     "return parseInt(left, a) && parseInt(comma + 1, b);",
     "return parseInt(left, a);"),

    ("空行被当成错误",
     "if (!*p) return;",
     'if (!*p) { setErr(out, "empty"); return; }'),

    ("MOD_ALT 值错误",
     "const uint8_t MOD_ALT   = 0x82;",
     "const uint8_t MOD_ALT   = 0x84;"),

    ("WIFI:SCAN:FORCE 不置标志",
     'out.forceRescan = !strcmp(sub, "SCAN:FORCE");',
     "out.forceRescan = false;"),

    ("按键名查表不比对",
     "if (!strcmp(norm, KEY_TABLE[i].name)) {",
     "if (true) {"),

    # ---- 以下两条保护曾经的真实缺陷 ----
    ("非修饰键后的 '+' 被吞掉（回归 KEY:ENTER+X）",
     "        *plus = '+';",
     "        /* swallowed */"),

    ("复用 HidAction 时 dx/dy 不归零",
     "  out.dx          = 0;\n  out.dy          = 0;",
     ""),

    ("复用 HidAction 时 wheel 不归零",
     "  out.wheel       = 0;",
     ""),
]


def build_and_run() -> bool:
    """编译并运行；返回是否全部通过。

    直接复用 run_tests.bat —— 它是编译参数与测试文件清单的唯一来源，
    这样新增测试文件时不需要在两处同步。
    """
    r = subprocess.run(
        ["cmd", "/c", os.path.join(TEST_DIR, "run_tests.bat")],
        cwd=TEST_DIR, capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        # 区分"编译失败"和"测试失败"，前者通常意味着突变点已失效
        if "compile error" in r.stdout:
            print("  编译失败（突变可能引入了语法错误）：")
            print(r.stdout[-2000:])
    return r.returncode == 0


def main() -> int:
    original = io.open(SRC, encoding="utf-8").read()

    print("=" * 62)
    print("基线：未突变的代码必须全绿")
    print("=" * 62)
    if not build_and_run():
        print("基线就是红的 —— 先修测试/代码，突变验证无从谈起")
        return 1
    print("基线通过 ✓\n")

    survived = []
    try:
        for i, (desc, old, new) in enumerate(MUTATIONS, 1):
            if old not in original:
                print(f"[{i}/{len(MUTATIONS)}] {desc}")
                print("  !! 突变点未找到，测试脚本已过期")
                survived.append(desc + "（突变点失效）")
                continue

            io.open(SRC, "w", encoding="utf-8").write(
                original.replace(old, new, 1))
            passed = build_and_run()
            status = "未被捕获 ← 测试有漏洞" if passed else "已捕获 ✓"
            print(f"[{i}/{len(MUTATIONS)}] {desc}: {status}")
            if passed:
                survived.append(desc)
    finally:
        io.open(SRC, "w", encoding="utf-8").write(original)
        print("\n已恢复 HidProtocol.cpp 原始内容")

    print("\n" + "=" * 62)
    if survived:
        print(f"{len(survived)}/{len(MUTATIONS)} 个突变未被捕获：")
        for s in survived:
            print("  - " + s)
        return 1
    print(f"全部 {len(MUTATIONS)} 个突变均被捕获 ✓")
    return 0


if __name__ == "__main__":
    sys.exit(main())
