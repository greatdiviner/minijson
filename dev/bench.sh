#!/usr/bin/env bash
# 六方对比基准：编译并运行 dev/bench.cpp（minijson / simdjson / nlohmann / yyjson / RapidJSON）
# 用法：bash dev/bench.sh
#   ITERS=60            每格迭代次数（取最小值）
#   NLOHMANN_INC=<dir>   含 nlohmann/json.hpp 的目录；不给则跳过 nlohmann 列
#   YYJSON_INC=<dir>     含 yyjson.h 与 yyjson.c 的目录；不给则跳过 yyjson 列
#   RAPIDJSON_INC=<dir>  含 rapidjson/document.h 的目录（通常是 .../include）；不给则跳过 RapidJSON 列
set -u
R="$(cd "$(dirname "$0")/.." && pwd)"
SIMD="$R/third_party/simdjson"
CXX="${CXX:-g++}"
ITERS="${ITERS:-60}"
CC="${CC:-gcc}"
ARCH="$(uname -m)"
if [ "$ARCH" = "arm64" ] || [ "$ARCH" = "aarch64" ]; then NATIVE="-mcpu=native"; else NATIVE="-march=native"; fi
OUT="${TMPDIR:-/tmp}/mjbench"
mkdir -p "$OUT"

if [ ! -f "$R/data/twitter.json" ]; then
  echo "    语料缺失，生成中…"
  python3 "$R/dev/gen_data.py" > "$OUT/gen.log" 2>&1 || { tail -5 "$OUT/gen.log"; exit 1; }
fi

INC="-I$R -I$SIMD -I$R/third_party/yyjson"
EXTRA=""
if [ -n "${NLOHMANN_INC:-}" ]; then
  INC="$INC -I$NLOHMANN_INC"
else
  echo "    提示：未设置 NLOHMANN_INC，nlohmann 列将为空"
fi
YYJSON_INC="${YYJSON_INC:-$R/third_party/yyjson}"   # 内核随仓库自带
if [ -n "${YYJSON_INC:-}" ]; then
  INC="$INC -I$YYJSON_INC"
  $CC -O3 $NATIVE -c "$YYJSON_INC/yyjson.c" -o "$OUT/yyjson.o" || exit 1
  EXTRA="$OUT/yyjson.o"
else
  echo "    提示：third_party/yyjson 缺失，yyjson 列将为空"
fi
if [ -n "${RAPIDJSON_INC:-}" ]; then
  INC="$INC -I$RAPIDJSON_INC"
else
  echo "    提示：未设置 RAPIDJSON_INC，RapidJSON 列将为空"
fi

$CXX -std=c++23 -O3 $NATIVE -DNDEBUG -Wno-unused-result $INC \
  "$R/dev/bench.cpp" "$SIMD/simdjson.cpp" $EXTRA -o "$OUT/bench" || exit 1

"$OUT/bench" "$ITERS" \
  "$R/data/twitter.json" "$R/data/tw_indent.json" "$R/data/nums.json" \
  "$R/data/s32.json" "$R/data/esc.json"

# ---- REST 形态：单文档 KB 级、逐条 parse + serialize，报 ns/op ----
$CXX -std=c++23 -O3 $NATIVE -DNDEBUG -Wno-unused-result $INC \
  "$R/dev/bench_rest.cpp" $EXTRA -o "$OUT/bench_rest" || exit 1
"$OUT/bench_rest" 200000
