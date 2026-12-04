#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""host 端单元测试运行器：编译 tests/test_*.c 并与 src/*.c 链接后运行。

用法：
    python scripts/run_tests.py            # 运行全部测试
    python scripts/run_tests.py moving_avg # 只运行名称包含该关键字的测试

返回码：0 全部通过；1 有失败/编译错误；2 找不到C编译器（check_all 会标记为跳过）。
环境变量 CC 可指定编译器。Windows 推荐安装 MSYS2 或 WinLibs 的 gcc。
"""
import os
import pathlib
import shutil
import subprocess
import sys

from _common import ROOT, setup_stdout


def find_cc():
    cands = [os.environ.get("CC"), "gcc", "cc", "clang"]
    for c in cands:
        if c and shutil.which(c):
            return c
    return None


def main(argv):
    setup_stdout()
    cc = find_cc()
    if not cc:
        print("未找到C编译器(gcc/clang)。安装方法：\n"
              "  Windows: 安装 MSYS2 后执行 pacman -S mingw-w64-ucrt-x86_64-gcc，或使用 WinLibs\n"
              "  macOS:   xcode-select --install\n"
              "  Linux:   sudo apt install build-essential")
        return 2
    tests = sorted((ROOT / "tests").glob("test_*.c"))
    if argv:
        tests = [t for t in tests if any(k in t.name for k in argv)]
    if not tests:
        print("没有找到 tests/test_*.c")
        return 1
    srcs = sorted(str(p.relative_to(ROOT)) for p in (ROOT / "src").glob("*.c"))
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    ext = ".exe" if os.name == "nt" else ""
    failed, passed = [], []
    for t in tests:
        exe = build / (t.stem + ext)
        rel = str(t.relative_to(ROOT))  # 用相对路径，报错信息里的 __FILE__ 更短更易读
        exe_rel = str(exe.relative_to(ROOT))
        cmd = [cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-Isrc", "-Itests", rel, *srcs, "-o", exe_rel]
        print(f"=== {t.name} ===")
        cp = subprocess.run(cmd, cwd=ROOT, capture_output=True, encoding="utf-8", errors="replace")
        if cp.returncode != 0:
            print("  编译失败：\n" + "\n".join("    " + ln for ln in cp.stderr.splitlines()[:25]))
            failed.append(t.name)
            continue
        rp = subprocess.run([str(exe)], cwd=ROOT, capture_output=True, encoding="utf-8", errors="replace")
        print("\n".join("  " + ln for ln in rp.stdout.splitlines()))
        (passed if rp.returncode == 0 else failed).append(t.name)
    print(f"\n单元测试：{len(passed)} 个文件通过，{len(failed)} 个失败"
          + (f"（失败：{', '.join(failed)}）" if failed else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
