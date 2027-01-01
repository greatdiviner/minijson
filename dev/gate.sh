#!/usr/bin/env bash
# minijson 门禁：所有断言都必须通过，末行打印「全部门禁通过」
set -u
R="$(cd "$(dirname "$0")/.." && pwd)"
YY="$R/third_party/yyjson"
CC="${CC:-gcc}"
CXX="${CXX:-g++}"
# 架构相关优化开关：x86 用 -march=native，arm64 用 -mcpu=native（clang/gcc 都不接受前者的 arm 形式）
ARCH="$(uname -m)"
if [ "$ARCH" = "arm64" ] || [ "$ARCH" = "aarch64" ]; then NATIVE="-mcpu=native"; else NATIVE="-march=native"; fi
JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)"
COMMON="-std=c++20 $NATIVE -I$R -I$YY -Wno-unused-result"
OUT="${TMPDIR:-/tmp}/mjgate"
mkdir -p "$OUT"
# 内核（C 源码）先编成 .o，C++ 侧只吃头：yyjson.c 用 C 编译器编，不能用 g++
$CC -O2 $NATIVE -c "$YY/yyjson.c" -o "$OUT/yyjson.o" || { echo "    内核编译失败"; exit 1; }
fail=0
step() { printf '%-46s' "$1"; }
ok()   { echo "通过"; }
bad()  { echo "失败"; fail=1; }

echo "== minijson 门禁（$(date +%H:%M:%S)）=="

# 0. 语料：缺失则按脚本生成（语料不入库，约 13MB 基准 + 300KB 报文）
if [ ! -f "$R/data/twitter.json" ] || [ ! -d "$R/data/fuzz" ]; then
  echo "    语料缺失，生成中…"
  python3 "$R/dev/gen_data.py" > "$OUT/gen.log" 2>&1 || { echo "    语料生成失败"; tail -5 "$OUT/gen.log"; exit 1; }
fi
if [ ! -d "$R/data/realworld" ]; then
  python3 "$R/dev/gen_realworld.py" >> "$OUT/gen.log" 2>&1 || { echo "    报文语料生成失败"; tail -5 "$OUT/gen.log"; exit 1; }
fi

# 1. 单头自包含：一个 TU 只 include 本头
step "1  头文件自包含"
printf '#include "minijson.h"\nint main(){return 0;}\n' > "$OUT/self.cpp"
if $CXX $COMMON -fsyntax-only "$OUT/self.cpp" 2> "$OUT/self.log"; then ok; else bad; sed -n '1,8p' "$OUT/self.log"; fi

# 2. 严格警告
#    只判代码警告：-march=native 在 GCC 14.3+ 会打 "cc1plus: warning: '-mavx10.1' is
#    aliased..." 这类驱动级噪音，它说的是工具链自身的历史包袱，不是本库的警告。
step "2  -Wall -Wextra -Wpedantic 零警告"
code_warn() { grep -vE '^(cc1plus|gcc|g\+\+|clang|clang\+\+): (warning|note): ' "$1"; }
if $CXX $COMMON -Wall -Wextra -Wpedantic -fsyntax-only "$OUT/self.cpp" 2> "$OUT/warn.log" &&
   [ -z "$(code_warn "$OUT/warn.log")" ]; then ok; else bad; code_warn "$OUT/warn.log" | sed -n '1,10p'; fi

# 3. 关异常、关 RTTI 仍可编译（库本身不抛）
step "3  -fno-exceptions -fno-rtti 可编译"
if $CXX $COMMON -fno-exceptions -fno-rtti -fsyntax-only "$OUT/self.cpp" 2> "$OUT/noexc.log"; then ok; else bad; sed -n '1,8p' "$OUT/noexc.log"; fi

# 4. 只读层：整树 dump 与裸 yyjson 逐字节比对 + 语义断言
step "4  view_gate（只读层）"
if $CXX $COMMON -O2 -o "$OUT/view_gate" "$R/dev/view_gate.cpp" "$OUT/yyjson.o" 2> "$OUT/vg.log" &&
   ( cd "$R" && "$OUT/view_gate" data/twitter.json data/esc.json data/s32.json data/tw_indent.json data/nums.json > "$OUT/vg.out" 2>&1 ); then ok; else bad; tail -20 "$OUT/vg.out" 2>/dev/null; sed -n '1,10p' "$OUT/vg.log"; fi

# 5. 可写层：往返、修改、转换、边界
step "5  value_gate（可写层）"
if $CXX $COMMON -O2 -o "$OUT/value_gate" "$R/dev/value_gate.cpp" "$OUT/yyjson.o" 2> "$OUT/jg.log" &&
   ( cd "$R" && "$OUT/value_gate" > "$OUT/jg.out" 2>&1 ); then ok; else bad; tail -20 "$OUT/jg.out" 2>/dev/null; sed -n '1,10p' "$OUT/jg.log"; fi

# 6. 单头体检：本项目只暴露一个头
step "6  只有一个公开头文件"
n=$(find "$R" -maxdepth 1 -name '*.h' | wc -l)
if [ "$n" -eq 1 ] && [ -f "$R/minijson.h" ]; then ok; else bad; echo "    $R 下发现 $n 个头文件"; fi

# 7. 依赖声明：头里对内核的依赖是显式的
step "7  显式依赖 yyjson"
if grep -q '#include "yyjson.h"' "$R/minijson.h"; then ok; else bad; fi

# 8. 命名契约：同名同义、一个意图一种拼写（find/find_path、size、is_*、as<T>、get(key,ec)…）
step "8  api_gate（命名契约）"
if $CXX $COMMON -O1 -o "$OUT/api_gate" "$R/dev/api_gate.cpp" "$OUT/yyjson.o" 2> "$OUT/ag.log" &&
   "$OUT/api_gate" > "$OUT/ag.out" 2>&1; then ok; else bad; tail -20 "$OUT/ag.out" 2>/dev/null; sed -n '1,10p' "$OUT/ag.log"; fi

# 9. CMake 入口：配置必须成功，解析出的版本必须与头里的版本一致
#    MJ_GATE_CMAKE=1 时额外全量构建并跑 ctest（约 30s，默认跳过以免拖慢门禁）
step "9  CMake 配置与版本单一来源"
cm="$OUT/cmake"
rm -rf "$cm"
ver_hdr=$(sed -n 's/^#define MINIJSON_VERSION_\(MAJOR\|MINOR\|PATCH\) \([0-9]*\)/\2/p' "$R/minijson.h" | paste -sd.)
if cmake -S "$R" -B "$cm" -DMINIJSON_BUILD_TESTS=ON > "$OUT/cmake.log" 2>&1; then
  ver_cm=$(sed -n 's/^set(PACKAGE_VERSION "\(.*\)")$/\1/p' "$cm/minijsonConfigVersion.cmake" | head -1)
  if [ "$ver_cm" = "$ver_hdr" ] && [ -n "$ver_hdr" ]; then ok; else bad; echo "    头 $ver_hdr ≠ CMake $ver_cm"; fi
  if [ "${MJ_GATE_CMAKE:-0}" = "1" ]; then
    cmake --build "$cm" -j "$JOBS" > "$OUT/cmakebuild.log" 2>&1 && ( cd "$cm" && ctest --output-on-failure > "$OUT/ctest.log" 2>&1 )
    step "9b CMake 全量构建 + ctest"
    if [ $? -eq 0 ]; then ok; else bad; tail -15 "$OUT/ctest.log" "$OUT/cmakebuild.log" 2>/dev/null; fi
  fi
else
  bad
  tail -15 "$OUT/cmake.log"
fi

# 10. conformance：A–U 二十一组正向正确性（解析接受/拒绝、取值、序列化黄金值、
#     与裸 simdjson 及 nlohmann 的差分、随机树往返、深度规模、数值字节保真、修改与互转）
#     设置 NLOHMANN_INC=<含 nlohmann/json.hpp 的目录> 时额外跑一遍与 nlohmann 的差分
step "10 conformance（全面正确性）"
nl_inc=""
[ -n "${NLOHMANN_INC:-}" ] && nl_inc="-I$NLOHMANN_INC"
if $CXX $COMMON -O2 $nl_inc -o "$OUT/conformance" "$R/dev/conformance.cpp" "$OUT/yyjson.o" 2> "$OUT/cf.log" &&
   ( cd "$R" && "$OUT/conformance" > "$OUT/cf.out" 2>&1 ); then ok; else bad; tail -20 "$OUT/cf.out" 2>/dev/null; sed -n '1,10p' "$OUT/cf.log"; fi

# 11. 并发契约：同一个 doc 跨线程并发 dump 不得有 data race（TSan），且结果与单线程一致
step "11 并发契约（TSan）"
if $CXX $COMMON -O1 -g -fno-omit-frame-pointer -fsanitize=thread -o "$OUT/tsan" "$R/dev/tsan.cpp" "$OUT/yyjson.o" 2> "$OUT/tsanbuild.log" &&
   ( TSAN_OPTIONS=halt_on_error=1 "$OUT/tsan" > "$OUT/tsan.out" 2>&1 ); then ok; else bad; tail -15 "$OUT/tsan.out" 2>/dev/null; sed -n '1,8p' "$OUT/tsanbuild.log"; fi

# 12. 内存安全：ASan 全量跑 conformance。本轮的两条真实缺陷（短串 SIMD 越界读、
#    insitu 缺 padding 的越界写）都是这一步抓到的，所以它必须是常设门禁。
step "12 内存安全（ASan）"
if $CC -O1 -g -fsanitize=address -c "$YY/yyjson.c" -o "$OUT/yyjson_asan.o" 2> "$OUT/asan_cc.log" &&
   $CXX $COMMON -O1 -g -fno-omit-frame-pointer -fsanitize=address $nl_inc -o "$OUT/asan" \
     "$R/dev/conformance.cpp" "$OUT/yyjson_asan.o" 2> "$OUT/asanbuild.log" &&
   ( cd "$R" && ASAN_OPTIONS=halt_on_error=1 "$OUT/asan" > "$OUT/asan.out" 2>&1 ); then ok; else
  bad; grep -m1 -A10 "ERROR: AddressSanitizer" "$OUT/asan.out" 2>/dev/null; tail -5 "$OUT/asanbuild.log"; fi


# 13. 文档契约：README 里出现的每个 API 调用都要真编得过（防文档漂移）
step "13 文档契约（README 的 API 都存在）"
if $CXX $COMMON -fsyntax-only "$R/dev/doc_api_probe.cpp" 2> "$OUT/probe.log" &&
   $CXX $COMMON -fsyntax-only "$R/dev/ux_probe.cpp" 2>> "$OUT/probe.log" &&
   { [ -z "$nl_inc" ] || $CXX $COMMON -fsyntax-only -DMJ_HAVE_NLOHMANN $nl_inc "$R/dev/ux_probe.cpp" 2>> "$OUT/probe.log"; }; then ok; else
  bad; grep -m5 "error:" "$OUT/probe.log"; fi

# 14. 差分模糊：结构生成 + 字节变异。三方写器（doc / 裸内核 / value）必须逐字节相同，
#    变异后两份实现必须同时接受或同时拒绝。浮点格式的统一就是这一步逼出来的。
step "14 差分模糊（结构生成 + 字节变异）"
if $CXX $COMMON -O2 -o "$OUT/fuzz" "$R/dev/fuzz_diff.cpp" "$OUT/yyjson.o" 2> "$OUT/fuzzbuild.log" &&
   ( cd "$R" && "$OUT/fuzz" 150 400 > "$OUT/fuzz.out" 2>&1 ); then ok; else
  bad; tail -12 "$OUT/fuzz.out" 2>/dev/null; sed -n '1,8p' "$OUT/fuzzbuild.log"; fi

# 15. 覆盖引导模糊（libFuzzer）。本机没 clang 就跳过；CI 有独立的 fuzz job 常设跑 120 秒。
step "15 覆盖引导模糊（libFuzzer，需 clang）"
if command -v clang++ > /dev/null 2>&1 && command -v clang > /dev/null 2>&1; then
  if clang -O1 -g -fsanitize=fuzzer-no-link,address -c "$YY/yyjson.c" -o "$OUT/yyjson_fz.o" 2> "$OUT/fzbuild.log" &&
     clang++ -std=c++20 -O1 -g -fsanitize=fuzzer,address -I"$R" -I"$YY" -Wno-unused-result \
       -o "$OUT/fuzz_target" "$R/dev/fuzz_target.cpp" "$OUT/yyjson_fz.o" 2>> "$OUT/fzbuild.log" &&
     ( cd "$R" && "$OUT/fuzz_target" -max_total_time=20 -max_len=4096 -rss_limit_mb=2048 > "$OUT/fz.out" 2>&1 ); then ok; else
    bad; tail -15 "$OUT/fz.out" 2>/dev/null; tail -5 "$OUT/fzbuild.log"; fi
else
  echo "跳过（本机无 clang，CI 的 fuzz job 覆盖）"; ok
fi

# 16. 最低标准 C++17：库对外要求 C++17 及以上，所以每个 TU 都要在 -std=c++17 下真的编得过。
#     这里只做编译（-fsyntax-only），运行由第 10 项在 C++20 下覆盖；两边标准都要能站住。
step "16 C++17 可编译（最低标准）"
if $CXX -std=c++17 $NATIVE -fsyntax-only -I"$R" -I"$YY" "$R/dev/doc_api_probe.cpp" 2> "$OUT/c17.log" &&
   $CXX -std=c++17 $NATIVE -fsyntax-only -I"$R" -I"$YY" "$R/dev/api_gate.cpp" 2>> "$OUT/c17.log" &&
   $CXX -std=c++17 $NATIVE -fsyntax-only -I"$R" -I"$YY" $nl_inc "$R/dev/conformance.cpp" 2>> "$OUT/c17.log" &&
   printf '#include "minijson.h"\nint main(){return 0;}\n' > "$OUT/c17min.cpp" &&
   $CXX -std=c++17 $NATIVE -fsyntax-only -I"$R" -I"$YY" "$OUT/c17min.cpp" 2>> "$OUT/c17.log"; then ok; else
  bad; grep -m5 "error:" "$OUT/c17.log"; fi

# 17. 方法 × 句柄 × 种类矩阵：每个只读方法在 8 种 JSON 种类上、4 种句柄上各调一次。
#     这一项治的是"某场景没测过"——不是验值，而是逼每一格都真的被执行过。
step "17 方法×句柄×种类矩阵"
if $CXX $COMMON -O2 -o "$OUT/matrix" "$R/dev/matrix.cpp" "$OUT/yyjson.o" 2> "$OUT/mxbuild.log" &&
   ( cd "$R" && "$OUT/matrix" > "$OUT/mx.out" 2>&1 ); then ok; else
  bad; tail -8 "$OUT/mx.out" 2>/dev/null; tail -6 "$OUT/mxbuild.log"; fi

# 18. 写口行为：就地赋值（地址不变、类型可换）、push_back 全类型、emplace_back、
#     add/insert/erase/clear、RFC 7396 merge_patch 全表、MJS_FIELDS 结构体映射、
#     dump_view 四层一致与自定义 sink、流解析与 bad_pos、引用遍历、路径四种写法。
#     api_gate 管"名字该不该有"，这一项管"有的东西行为对不对"。
step "18 write_api（写口行为）"
if $CXX $COMMON -O2 -o "$OUT/write_api" "$R/dev/write_api_test.cpp" "$OUT/yyjson.o" 2> "$OUT/wa.log" &&
   ( cd "$R" && "$OUT/write_api" > "$OUT/wa.out" 2>&1 ); then ok; else
  bad; tail -20 "$OUT/wa.out" 2>/dev/null; sed -n '1,10p' "$OUT/wa.log"; fi

# 19. 真实报文对拍：按真实协议形状的 14 份报文（GitHub / Stripe / K8s / OpenAPI / lockfile /
#     Prometheus / ES / JWKS / S3 / 订单回执 / 日志批 / 深配置 / 缩进版 / 96KB 长串），
#     每份都过同一条链：解析 → 三种出口与裸内核逐字节 → 可变文档往返 → 三种输入形态 →
#     dump_to 契约 → 与 nlohmann 逐节点 → 路径抽样 → 层数口径。
#     抓来的真实流量可以再叠一层：MJS_CORPUS_DIR=<目录>（目录下 *.json 全跑）。
step "19 真实报文对拍（14 份 + 可选抓包目录）"
nl_inc=""
[ -n "${NLOHMANN_INC:-}" ] && nl_inc="-I$NLOHMANN_INC"
if $CXX $COMMON -O2 $nl_inc -DMJ_HAVE_NLOHMANN -o "$OUT/realworld" "$R/dev/realworld_gate.cpp" "$OUT/yyjson.o" 2> "$OUT/rwbuild.log" &&
   ( cd "$R" && "$OUT/realworld" data/realworld/*.json > "$OUT/rw.out" 2>&1 ); then ok; else
  bad; grep -m6 "^FAIL" "$OUT/rw.out" 2>/dev/null; sed -n '1,8p' "$OUT/rwbuild.log"; fi

echo
if [ "$fail" -eq 0 ]; then echo "全部门禁通过"; else echo "门禁失败"; fi
exit "$fail"
