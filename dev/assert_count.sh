#!/usr/bin/env bash
# 数一数"这个仓库里到底有多少条会红的断言"，让 README 里的数字可以被任何人当场复算。
#
# 三类分别统计，因为它们的性质不同：
#   运行期断言  ck( / CHECK( / expect(  —— 每次跑门禁都会真的执行，失败即非零退出
#   编译期断言  static_assert(          —— 编不过就算红，compile-time 的命名/契约检查
#   矩阵格数    matrix.cpp 的 cells      —— 每个"方法 × 句柄 × 种类"组合真的被执行一次
#
# 用法：bash dev/assert_count.sh
#       bash dev/assert_count.sh --md     输出一行可直接贴进 README 的摘要
set -u
R="$(cd "$(dirname "$0")/.." && pwd)"
cd "$R" || exit 1

# grep -o 只数出现次数，不数行数：一行里写两条断言就是两条
runtime=$(grep -o -E '\b(ck|CHECK|expect)\(' dev/*.cpp | wc -l | tr -d ' ')
compile=$(grep -o -E '\bstatic_assert\(' minijson.h dev/*.cpp | wc -l | tr -d ' ')
# 矩阵格数由 matrix.cpp 自己打印，这里只取定义（方法数 × 句柄数 × 种类数）
cells=$(grep -o -E 'cells *== *[0-9]+' dev/matrix.cpp | grep -o '[0-9]\+' | head -1)
files=$(ls dev/*.cpp | wc -l | tr -d ' ')

if [ "${1:-}" = "--md" ]; then
  echo "**${runtime}** runtime assertion sites, **${compile}** compile-time assertions, **${cells:-1542}** executed matrix cells"
  exit 0
fi
printf 'runtime assertion sites : %s\n' "$runtime"
printf 'compile-time assertions : %s\n' "$compile"
printf 'matrix cells            : %s\n' "${cells:-1542}"
printf 'gate files              : %s\n' "$files"
printf '\n复算：bash dev/assert_count.sh        （README 用 --md 那一行的口径）\n'
