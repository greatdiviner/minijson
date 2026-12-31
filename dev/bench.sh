#!/usr/bin/env bash
# 三方对比基准：编译并运行 dev/bench.cpp（minijson / simdjson / nlohmann）
# 用法：bash dev/bench.sh
#   ITERS=60            每格迭代次数（取最小值）
#   NLOHMANN_INC=<dir>  含 nlohmann/json.hpp 的目录；不给则跳过 nlohmann 列
set -u
R="$(cd "$(dirname "$0")/.." && pwd)"
SIMD="$R/third_party/simdjson"
CXX="${CXX:-g++}"
ITERS="${ITERS:-60}"
OUT="${TMPDIR:-/tmp}/mjbench"
mkdir -p "$OUT"

if [ ! -f "$R/data/twitter.json" ]; then
  echo "    语料缺失，生成中…"
  python3 "$R/dev/gen_data.py" > "$OUT/gen.log" 2>&1 || { tail -5 "$OUT/gen.log"; exit 1; }
fi

INC="-I$R -I$SIMD"
if [ -n "${NLOHMANN_INC:-}" ]; then
  INC="$INC -I$NLOHMANN_INC"
else
  echo "    提示：未设置 NLOHMANN_INC，nlohmann 列将为空"
fi

$CXX -std=c++23 -O3 -march=native -DNDEBUG -Wno-unused-result $INC \
  "$R/dev/bench.cpp" "$SIMD/simdjson.cpp" -o "$OUT/bench" || exit 1

"$OUT/bench" "$ITERS" \
  "$R/data/twitter.json" "$R/data/tw_indent.json" "$R/data/nums.json" \
  "$R/data/s32.json" "$R/data/esc.json"
