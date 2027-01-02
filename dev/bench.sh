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
NLFLAG=""
if [ -n "${NLOHMANN_INC:-}" ]; then
  INC="$INC -I$NLOHMANN_INC"
  NLFLAG="-DMJ_HAVE_NLOHMANN"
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

# ---- 写侧：改文档与序列化出口（就地写 / push_back / add / 结构体映射 / dump 四条路）----
# 这一组不进 bench.cpp：那边量的是"解析与整树序列化的吞吐"，这里量的是"改一个节点、
# 追加一个元素、写出一份文档各要多少 ns"，两者口径不同，混在一张表里会误读。
$CXX -std=c++17 -O3 $NATIVE -DNDEBUG -Wno-unused-result $INC $NLFLAG \
  "$R/dev/bench_write.cpp" $EXTRA -o "$OUT/bench_write" || exit 1
"$OUT/bench_write"

# ---- 随机下标：一份 1 000 元素的文档上反复按随机下标取一个元素（ns/次）----
# 这一支不进 bench.cpp：那边量"整棵语料过一遍"的吞吐，这边量"同一份文档上随机取一格"，
# 两种口径混在一张表里会互相误读。两个形状（元素是对象 / 全是标量）覆盖内核的两条路径。
$CXX -std=c++23 -O3 $NATIVE -DNDEBUG -Wno-unused-result $INC \
  "$R/dev/bench_index.cpp" "$SIMD/simdjson.cpp" $EXTRA -o "$OUT/bench_index" || exit 1
"$OUT/bench_index" 20 2000

# ---- 性能门禁：同进程比值超阈值就非零退出（阈值与理由见 dev/perf_gate.sh 头部）----
echo
echo "提示：想要「同进程比值不许退化」的门槛，跑 bash dev/perf_gate.sh"
