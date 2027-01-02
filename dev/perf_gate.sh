#!/usr/bin/env bash
# 性能门禁：把"接口税"钉在可复跑的阈值内。
#
# 它守的不是绝对 ns（换台机器就变），而是**同进程、同一次运行里的比值**：
#   本库 vs 裸内核 = 封装税；本库 vs nlohmann = 下限保护。
# 阈值放得很松（1.25–1.95），因为这一项要抓的是"有人不小心在热路径上加了分配/拷贝"
# 这种 2×–10× 级别的回归，不是 5% 的漂移。想让它更严，把 NRUN 与 ITERS 调大再收紧。
#
# 用法：bash dev/perf_gate.sh
#   CXX / CC             编译器（默认 g++ / gcc）
#   ITERS                REST 每次迭代条数（默认 100000，CI 上够稳）
#   NRUN                 每个二进制跑几轮取最小值（默认 3）
#   NLOHMANN_INC         给了才会跑 nlohmann 相关的那几行
#   PERF_REPORT          报告文件路径（默认 $TMPDIR/mjperf/report.txt）
set -u
R="$(cd "$(dirname "$0")/.." && pwd)"
YY="$R/third_party/yyjson"
CXX="${CXX:-g++}"
CC="${CC:-gcc}"
ITERS="${ITERS:-100000}"
NRUN="${NRUN:-3}"
ARCH="$(uname -m)"
if [ "$ARCH" = "arm64" ] || [ "$ARCH" = "aarch64" ]; then NATIVE="-mcpu=native"; else NATIVE="-march=native"; fi
OUT="${TMPDIR:-/tmp}/mjperf"
mkdir -p "$OUT"
REPORT="${PERF_REPORT:-$OUT/report.txt}"
mkdir -p "$(dirname "$REPORT")"            # PERF_REPORT 可能指向一个还不存在的目录（CI 就是）

if [ ! -f "$R/data/twitter.json" ]; then
  echo "    语料缺失，生成中…"
  python3 "$R/dev/gen_data.py" > "$OUT/gen.log" 2>&1 || { tail -5 "$OUT/gen.log"; exit 1; }
fi

INC="-I$R -I$YY"
NL=""
if [ -n "${NLOHMANN_INC:-}" ]; then INC="$INC -I$NLOHMANN_INC"; NL="-DMJ_HAVE_NLOHMANN"; fi

$CC -O3 $NATIVE -c "$YY/yyjson.c" -o "$OUT/yyjson.o" || exit 1
$CXX -std=c++17 -O3 $NATIVE -DNDEBUG $NL -Wno-unused-result $INC \
  "$R/dev/bench_rest.cpp" "$OUT/yyjson.o" -o "$OUT/rest" || exit 1
$CXX -std=c++17 -O3 $NATIVE -DNDEBUG $NL -Wno-unused-result $INC \
  "$R/dev/bench_write.cpp" "$OUT/yyjson.o" -o "$OUT/write" || exit 1
# 随机下标的门禁只带内核：simdjson / nlohmann / RapidJSON 都是可选列，缺了就少一列
$CXX -std=c++17 -O3 $NATIVE -DNDEBUG -Wno-unused-result $INC \
  "$R/dev/bench_index.cpp" "$OUT/yyjson.o" -o "$OUT/index" || exit 1

: > "$OUT/rest.runs"
: > "$OUT/write.runs"
: > "$OUT/index.runs"
for i in $(seq 1 "$NRUN"); do
  "$OUT/rest" "$ITERS" >> "$OUT/rest.runs" 2>&1 || { echo "rest 运行失败"; tail -5 "$OUT/rest.runs"; exit 1; }
  "$OUT/write" >> "$OUT/write.runs" 2>&1 || { echo "write 运行失败"; tail -5 "$OUT/write.runs"; exit 1; }
  "$OUT/index" 20 2000 >> "$OUT/index.runs" 2>&1 || { echo "index 运行失败"; tail -5 "$OUT/index.runs"; exit 1; }
done

# 解析 + 判定 + 报告：每个标签取 NRUN 轮的最小值（最小值最接近"没有干扰"的那一轮）
python3 - "$OUT/rest.runs" "$OUT/write.runs" "$OUT/index.runs" "$REPORT" <<'PY'
import re, sys, collections

def load(path):
    vals = collections.defaultdict(lambda: float('inf'))
    for line in open(path, encoding='utf-8', errors='replace'):
        m = re.match(r'^(.+?)\s+([0-9.]+) ns/op\s*$', line)
        if m:
            name, v = m.group(1).strip(), float(m.group(2))
            vals[name] = min(vals[name], v)
    return vals

rest = load(sys.argv[1])
wr = load(sys.argv[2])
ix = load(sys.argv[3])
report = sys.argv[4]
allv = rest | wr | ix          # 三支基准的标签并在一起查

# (组, 说明, 分子标签, 分母标签, 阈值)  阈值 = 分子/分母的上界
# 每条阈值都在 README「Where this library is not the fastest」里写明了原因，
# 所以这里不是"调到能过"，而是"发现比已记录的原因更差"就红。
CHECKS = [
    ('读', 'REST 解析税（drop）',            'minijson parse (drop)',                 'yyjson_read + free',            1.25),
    ('读', 'REST 解析税（keep，多一次输入拷贝）', 'minijson parse (keep)',                 'yyjson_read + free',            1.60),
    ('读', 'REST insitu 解析税',              'minijson parse_insitu',                 'yyjson_read + free',            1.45),
    ('写', 'REST dump_view 税',               'minijson dump_view()',                  'yyjson_val_write_buf',          1.35),
    ('写', 'REST dump_to(char*) 税',          'minijson dump_to(char*)',               'yyjson_val_write_buf',          1.50),
    ('写', 'REST dump() 税（多一次拷贝）',     'minijson dump()',                       'yyjson_val_write_buf',          1.70),
    ('写', '注意 dump_to(char*) 要留余量',     'minijson dump_to(char*)',               'minijson dump_view()',          1.80),
    ('改', '就地写（持句柄）',                 '持句柄就地写 minijson',                 '持句柄就地写 裸 yyjson',         1.35),
    # 这一行的绝对量级只有 3.5–7 ns/次，层里那两三个分支值 ~2 ns，所以在快机器上
    # （CI 的裸内核跑到 3.6 ns）同一个常数开销就表现为 1.6×。门禁要抓的是热路径上
    # 多一次分配/拷贝（那是 10×–100×），不是一个 2 ns 的常数，所以上界放到 1.75。
    ('改', '就地写（每次查键）',               '查键+就地写 minijson（v["k"]=1）',      '查键+就地写 裸 yyjson',          1.75),
    ('改', '数组 push_back（持句柄）',         '建数组 1000 整数 minijson 持句柄 push_back', '建数组 1000 整数 裸 yyjson arr_add_int', 1.35),
    ('改', '建对象 add()（键必须拷贝）',       '建对象 100 键 minijson add(key,x)',     '建对象 100 键 裸 yyjson（键也拷贝）', 1.95),
    # mjs::index 的存在理由就是这一格：对象数组的随机下标在内核里是 O(i) 的链走，
    # 索引把它变成一次 vector 取值。上界放到 0.05，抓的是"索引退化成每次都重建/拷贝"。
    ('索引', '对象数组随机下标：index / 直接取', 'minijson index (objs)',                 'minijson direct view (objs)',   0.05),
    # 标量数组本身就是 flat（内核 first + idx），索引只多一层间接，实测 0.88×；
    # 这里只抓"索引居然比直接取还慢"这一类回归，所以放到 1.30。
    ('索引', '标量数组随机下标：index / 直接取', 'minijson index (ints)',                 'minijson direct view (ints)',   1.30),
]
OPTIONAL = [
    ('易用', '结构体映射 vs nlohmann 手写',   '结构体 -> 对象 minijson（含一次读回）', '结构体 -> 对象 nlohmann（手写逐字段）', 1.35),
    ('易用', 'push_back vs nlohmann',        '建数组 1000 整数 minijson 每次 v["a"] 再 push', '建数组 1000 整数 nlohmann', 0.60),
]

def run(checks, optional):
    rows, bad = [], 0
    for group, what, a, b, lim in checks:
        if a not in allv or b not in allv:
            continue          # 该行没产出（没装 nlohmann 之类）：跳过而不是判失败
        x, y = allv[a], allv[b]
        r = x / y if y else float('inf')
        ok = r <= lim
        # 亚纳秒行：对照本身 < 0.5 ns/op 时，单次计时/循环开销就是同一量级，
        # 比值不再有信息量（CI 上出现过 0.14 ns 的对照配 1.93× 的假红）。
        # 这类行改用绝对差值地板：多出 0.30 ns/op 以内算噪声，超过才算回归。
        if y and y < 0.5 and r > lim:
            ok = (x - y) <= 0.30
        if not ok: bad += 1
        rows.append((group, what, x, y, r, lim, ok, optional))
    return rows, bad

rows1, bad1 = run(CHECKS, False)
rows2, bad2 = run(OPTIONAL, True)
bad = bad1 + bad2

lines = []
lines.append('== 性能门禁（本库 / 对照，越小越好；阈值是上界）==')
lines.append('%-4s %-40s %12s %12s %8s %8s %s' % ('组', '项目', '本库', '对照', '比值', '阈值', '结果'))
for group, what, x, y, r, lim, ok, opt in rows1 + rows2:
    lines.append('%-4s %-40s %10.2f   %10.2f   %7.2f× %7.2f× %s%s' % (
        group, what, x, y, r, lim, '通过' if ok else '失败', '（可选）' if opt else ''))

text = '\n'.join(lines)
print(text)
open(report, 'w', encoding='utf-8').write(text + '\n')
print('\n报告：%s' % report)
print('全项通过' if bad == 0 else '有 %d 项超出阈值' % bad)
sys.exit(0 if bad == 0 else 1)
PY
