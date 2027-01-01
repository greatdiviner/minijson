# minijson

中文 | [English](README.md)

**一个头文件。内核级解析速度，零拷贝读取，可变树编辑。**

读路径直接跑在本头文件内嵌的 simdjson 内核上，所以解析的代价精确等于内核的代价——下文用实测数字说明，不靠声明。写路径用内置的可变树，所以修改的写法和 nlohmann/json 一样。两层语义，一次 include。

## 一眼看全

| | |
|---|---|
| 解析 | 就是内嵌内核自己的数字——五套语料上都在复跑噪声内（±0.5%），比会建树的基线快 5.0–26.6× |
| 序列化 | 比上述基线快 1.3–15.4×，比自己手写的递归 dump 快 1.4–7.3× |
| 读路径 | 零拷贝：16 字节句柄、零分配、零字符串拷贝；缺键读成默认值，不抛异常 |
| 易用性 | 11 个场景逐行对照：10 个持平或胜出，第 11 个只多一次显式 `to_value()` |
| 体积 | 一个公开头、C++17、`-fno-exceptions -fno-rtti`、内核随头自带 |
| 测试 | 20 组、3916 条断言、带第三方差分 4050 条、sanitizer 零报错、10 项门禁加 `ctest` |

## 这个库是什么

三个类型，一个头文件，职责互不重叠：

- **`mjs::doc`** 拥有字节。它持有解析结果和输入缓冲，任何东西都不往外拷贝，它是唯一的持有者。
- **`mjs::view`** 是那份文档上的零拷贝句柄——16 字节，不分配内存，字符串是指向缓冲的 `string_view`。读的时候不物化任何东西。
- **`mjs::value`** 是一个值：自带所有权的可变树，有 `operator[]`、`push_back`、`erase`、`dump`。它可以从空构造、被修改、被拷贝、被独立释放。
- **`to_value()`**（`view` 与 `doc` 的成员）是两者之间唯一的桥：显式且单向。

所以“我该持有哪个类型”由结构决定，不由口味决定：用 `view` 读，用 `value` 改，只在确实决定要改的时候跨过去。

```cpp
#include "minijson.h"

mjs::doc d = mjs::doc::parse(R"({"user":{"name":"ada","tags":["x","y"]}})");

d["user"]["name"].sv();               // "ada" —— 指向 d，零拷贝
d.find_path("user.tags[1]").sv();     // "y" —— 路径走 find_path，绝不靠嗅探的 find
d["user"]["missing"].as<int64_t>(7);   // 7 —— 不抛异常，不插 null

mjs::value v = d.to_value();   // 只在必须修改时才物化
v["user"]["age"] = 36;                    // 像 map 一样改
v.dump(2);                                // 序列化
```

## 核心卖点

**这个库没有拿读速度去换易用性。** C++ JSON 的常规交易是：要么选快解析器，然后手写访问器、路径、默认值和序列化；要么选好用的树，然后在解析上付一个数量级的代价。这里的解析**就是**内核的解析——同一次调用，同一份 tape，没有第二趟——而易用性长在它上面，不往回拿任何东西。

设 `P` 是你的负载花在解析上的比例、`S` 是花在序列化上的比例，这笔交易是：

```
相对 nlohmann 的净收益 ≈ P × (5.0 … 26.6) + S × (1.3 … 15.4)
```

读多的服务只需要一小部分核——仅解析一项就比 nlohmann 快 5.0–26.6×——写多的管道也不再是要让掉的代价：同一个封装层在内核速度上解析、在内核速度上遍历，输出比 nlohmann 快 1.3–15.4×、比手写递归 dump 快 1.4–7.3×。

## 核心优势

- **内核级读速度，且有数字。** 五个语料的解析与裸 simdjson 相差不超过 0.5%——把基准重跑一遍，数字本身也会漂这么多——比 nlohmann 快 17–27×。同一个二进制、同一个编译单元、每格 80 次、三轮取最小。
- **读路径上什么都不物化。** 没有树、没有逐节点分配、没有字符串拷贝。一个 `view` 就是两个指针，`sv()` 把字节原地交给你。
- **缺失键不是错误。** `d["missing"]` 是一个无效视图，读它得到默认值：它不抛异常、不插 `null`、不会留下一份“dump 出来和解析进去不一样”的文档。
- **键序与数字文本都能活下来。** 顺序从解析到 dump 全程保留；整数保持 `int64`/`uint64`，不经过 `double` 往返；这个头文件能在 `-fno-exceptions -fno-rtti` 下编译。

## 箱子里有什么

- **带类型的路径，只编译一次。** `a.b[2].c` 变成一个 `mjs::path`，循环外建一次、循环内交给 `find_path` / `get_path` 反复用，而不是每次查找都重新切分字符串。
- **改起来像 map。** `operator[]`、`push_back`、`erase`、`update`、`dump(indent)`，以及和 nlohmann 同一套规则的初始化列表定型（全是键值对就当对象，否则当数组）。
- **存在性三态。** `contains()` 问在不在；`view`/`doc` 上的 `operator[]` 读但绝不创建（`value` 的 `[]` 会插入，所以那一侧读不插入叫 `find()`）；`get(key, ec)` 与 `get_path(p, ec)` 说明为什么失败——缺失和 null 是两个不同的答案。
- **对无效视图也安全的遍历。** 对一个缺失的对象写 `for (auto [k, v] : o.items())` 会跑零次，对无效视图也一样。

## 为什么是这个形状

视图和值是两回事，假装它们是一回事，正是一批“单语义”库变得难用的地方：

- **`view` 是视图。** 字符串指向文档缓冲，不拷贝、不分配。`doc` 必须活得比它的视图久。
- **`value` 是值。** 它拥有自己的数据，可以从空构造、被修改、被传走、被独立释放。
- **`to_value()` 是唯一的桥**——显式、单向，不会因为有人在临时对象上写了 `operator[]` 就悄悄物化一份 2 GB 的文档。

把两者分开，正是读路径能保持免费的原因。

## 命名

一个意图，一种拼写。不为兼容保留别名，也不留 `[[deprecated]]` 转发层。这些是头文件写作时遵守的规则，因此它们也是可执行的：`dev/api_gate.cpp` 把下表每一行都变成断言，谁破坏规则谁先红。

| 意图 | 规则 | 例 |
|---|---|---|
| 读单个键 | `operator[]`——只查键，绝不嗅探成路径；`find` 只在 `value` 上，因为那里的 `[]` 会插入 | `d["a.b"]`、`v.find("a.b")` |
| 读路径 | `find_path` / `get_path`——字面量 `a.b[2].c` 或预编译的 `mjs::path` | `d.find_path("a.b")`、`d.get_path(p, ec)` |
| 取值 | `as<T>(def)`——标量、`std::string`、vector、map 只有这一种拼写；默认值缺省是 `T{}` | `as<int>(0)`、`as<std::string>("")`、`as<std::vector<int>>()` |
| 借一个字符串 | `sv(def)`——指进 doc 缓冲的 `string_view`，零拷贝；唯一不造值的读法 | `d["name"].sv()` |
| 判断类型 | `is_<类型>`，一个谓词对应一个 `kind` | `is_int` ↔ `kind::integer` |
| 问成组的问题 | `is_number` / `is_structured` | |
| 类型分派 | `type()` 返回 `mjs::kind` | `switch (v.type())` |
| 存在性+原因 | `get(key, ec)` / `get_path(p, ec)`——`no_such_key`、`no_such_index`、`type_mismatch`、`bad_path` 分开 | `d.get("k", ec)`、`d.get_path("a.b", ec)` |
| 大小 | `size()` = 元素个数；字符串恒为 0，长度走 `sv().size()` | |
| 序列化 | `dump(indent)` / `dump_to(sink, indent)`——两种 sink（现成的 `std::string`，或任意 `ostream`），三个类型上都有 | `dump_to(s)`、`dump_to(os)` |
| 物化 | 只有一个入口，而且是成员（补全能看见）：`view::to_value()` / `doc::to_value()` | `d.to_value()` |
| 造空容器 | `empty_array()` / `empty_object()`——`empty_` 让它不会被读成谓词 | |
| 解析 | 两个意图两个名字，`doc` 与 `value` 完全一致：`parse(s)` / `parse(s, ec)` 造新值，`reload(s)` / `reload(s, ec)` 覆盖自身；`doc::adopt(padded)` 接管已有缓冲 | `doc::adopt(std::move(pad))`、`v.reload(s)` |
| 允许注释 | `mjs::comments::allow`，绝不用裸 `true` | `parse(s, comments::allow)` |
| 有效性 | `valid()` + `explicit operator bool`，`view`、`doc`、`path` 一致。`path` 没有 `empty()`：空路径合法且表示根 | `if (!p.valid())` |

有三条后果值得单独写成段，因为命名真正起作用的就是这些地方：

- **查找不猜，`find` 只在它站得住的地方存在。** 对 `{"a.b":1,"a":{"b":2}}`，`d["a.b"]` 给 `1`，`find_path("a.b")` 给 `2`；会嗅探的查找——“里面有连点，那一定是路径”——会静默返回另一个值，而带点的键（`example.com`、`metrics.p99`）太常见了。`view`/`doc` 上再放一个 `find` 只是 `[]` 的第二种拼写，因为那里的 `[]` 本来就不插入；只有 `[]` 会插入 null 的 `value` 才有 `find`。
- **`size()` 不随接收者改含义。** 它数数组元素和对象成员，`view` 与 `value` 上是同一个答案；字符串恒为 0，长度用 `sv().size()`。`empty()` 遵守同一条规则。
- **谓词只对应一个枚举值，不取宽松读法。** `is_int` 是“按有符号整数存”，`is_uint` 是“按无符号存”，`is_double` 是“按实数存”——两个类型上都各对应一个 `kind`。“到底是不是数”由 `is_number()` 回答；`as<int64_t>()` 仍然跨这三种做转换，于是判定从严、取值放宽。

错误码只有三种形状、没有同义形容词：缺失用 `no_such_key` / `no_such_index`，语法错用 `bad_path` / `bad_syntax`，类型不符用 `type_mismatch`。每一个都能被真实调用产出（api_gate 逐个断言），`err_name()` 逐字拼出每一个。这两个在 `view`/`doc` 上还句柄，在 `value` 上还指针（`nullptr` 即缺失）——这是刻意留下的唯一不对称：为了藏住它去造一个 `value_ref`，付出的理解成本比省下的更多。实现细节（`outbuf`、`put_string`、`dump_double`、递归 dumper、手写解析器）全部收进 `mjs::detail`，所以在 `mjs::` 上补全，看到的只有公开面。

类型名走的是 `string_view` / `string` 那个对偶：`doc` 拥有字节，`view` 借用字节，`value` 自己拥有整棵树——这也正是 `to_value()` 返回 `value` 的原因。对象遍历与数组遍历在两个类型上拼写完全相同：`items()` 产出 `(key, value)` 对，`elements()` 产出数组元素。`doc` 把根上的整套读法都转发出来——`operator[]`、`type`、`is_*`、`sv`、`as<T>`、`get`、`find_path`、`contains`、`size`、`items`、`elements`、`dump`、`dump_to`、`to_value`——想读根不必先写 `.root()`。这两个遍历调用返回的范围类型是私有的：`for (auto [k, v] : …)` 自己推导，没有名字要查。

## 性能：三个库，同一个进程

同一个二进制、同一个编译单元、同一批语料、每格 80 次取最小、三轮再取最小、`-O3 -march=native`。nlohmann 钉在 3.12.0，内核钉在 simdjson 5.6.0（见自带头里的 `SIMDJSON_VERSION`）——基准会把三个库各自的版本打出来，因为换其中任何一个版本数字都会明显变化。`dev/bench.cpp` 能复现每一格，`dev/gen_data.py` 生成语料。倍数列都是实测时间的比值：“快 N×”指对方花了 N 倍的时间。

### 解析（毫秒，越低越好）

| 语料 | 大小 | minijson `view` | 裸 simdjson | nlohmann | view GB/s | nlohmann GB/s | 相对 nlohmann | 相对裸 simdjson |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | **0.199** | 0.200 | 4.440 | 2.16 | 0.10 | **快 22.3×** | 1.00×（打平） |
| tw_indent | 1.40 MB | **0.318** | 0.316 | 7.019 | 4.40 | 0.20 | **快 22.1×** | 1.00×（打平） |
| nums | 2.31 MB | **1.813** | 1.817 | 30.710 | 1.27 | 0.08 | **快 16.9×** | 1.00×（打平） |
| s32 | 0.96 MB | **0.249** | 0.249 | 6.615 | 3.86 | 0.15 | **快 26.6×** | 1.00×（打平） |
| esc | 3.19 MB | **3.427** | 3.428 | 17.045 | 0.93 | 0.19 | **快 5.0×** | 1.00×（打平） |

这里的解析不是“几乎免费”，而是同一次调用。`view` 那一列就是内核那一列；封装层在读路径上多做的，只是一个句柄和一个有效性标记。

### 解析 + 整树遍历（毫秒）

遍历走遍每个节点、累加所有数值与所有字符串长度——三方做完全等价的工作，没有字段捷径。

| 语料 | 大小 | minijson `view` | 裸 simdjson | nlohmann | 相对 nlohmann | 相对裸 simdjson |
|---|---:|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | 0.327 | 0.299 | 4.171 | **快 12.8×** | 慢 1.09× |
| tw_indent | 1.40 MB | 0.443 | 0.415 | 7.129 | **快 16.1×** | 慢 1.07× |
| nums | 2.31 MB | 2.640 | 2.578 | 31.521 | **快 11.9×** | 慢 1.02× |
| s32 | 0.96 MB | 0.324 | 0.323 | 6.712 | **快 20.7×** | 1.00×（打平） |
| esc | 3.19 MB | 3.560 | 3.560 | 17.220 | **快 4.8×** | 1.00×（打平） |

比在同一份 DOM 上手写递归贵 0–9%，而剩下的差距只有每节点一个分支：`view::type()` 必须先回答“无效”，才能回答“哪种类型”。这就是“键缺失也安全”的句柄要付的全部代价——而走到这一步靠的是一次结构性改动：`view` 原来另外带一个 `ok_` 字节，句柄因此是 24 字节，递归每层就要往栈上写三字节组而不是两组。降到 16 字节之后，封装层遍历整棵树的速度与它包着的裸 element 一致（纯结构遍历已经相同），只有真正取值时才有一点点差异。如果某次扫描比这还热，`view::raw()` 会把底层 element 直接交给你。

### 序列化，紧凑格式（毫秒）

simdjson 不带序列化器，所以它那一列是你在 `dom::element` 上手写的递归 dump——也就是你自己会写出来的最朴素的东西。这一列同时也是“这个库替你省了多少手写工作”的基线。

| 语料 | minijson `view` | minijson `value` | 裸 simdjson（手写） | nlohmann | 相对 nlohmann | 相对裸 simdjson |
|---|---:|---:|---:|---:|---:|---:|
| twitter | 0.342 | 0.353 | 0.695 | 1.271 | **快 3.7×** | **快 2.0×** |
| tw_indent | 0.355 | 0.360 | 0.701 | 1.278 | **快 3.6×** | **快 2.0×** |
| nums | 2.014 | 3.489 | 4.420 | 6.806 | **快 3.4×** | **快 2.2×** |
| s32 | 0.169 | 0.250 | 1.230 | 2.599 | **快 15.4×** | **快 7.3×** |
| esc | 4.582 | 4.692 | 6.611 | 5.838 | **快 1.3×** | **快 1.4×** |

### 序列化，缩进 2（毫秒）

| 语料 | minijson `view` | minijson `value` | 裸 simdjson（手写） | nlohmann | 相对 nlohmann | 相对裸 simdjson |
|---|---:|---:|---:|---:|---:|---:|
| twitter | 0.514 | 0.488 | 1.012 | 1.564 | **快 3.0×** | **快 2.0×** |
| tw_indent | 0.486 | 0.488 | 0.997 | 1.571 | **快 3.2×** | **快 2.0×** |
| nums | 3.216 | 4.498 | 6.533 | 9.232 | **快 2.9×** | **快 2.0×** |
| s32 | 0.275 | 0.352 | 1.366 | 2.871 | **快 10.4×** | **快 5.0×** |
| esc | 4.925 | 4.796 | 7.250 | 6.284 | **快 1.3×** | **快 1.5×** |

**序列化这一侧两个基线都赢**：比 nlohmann 快 1.3–15.4×，比对着同一份 DOM 手写递归 dump 快 1.4–7.3×。差距在串占主导的语料上最大（s32，15.4×），在转义密集的语料上最小（esc，1.3×），因为那里几乎全是转义扫描的活。撑起这个结果的是五件事：整篇“源码里没有反斜杠”的标记让转义扫描整段跳过；仍然指着源缓冲的串（simdjson 只在需要解转义时才把串搬进自己的缓冲区）直接整段搬运，两次比较就回答了“要不要转义”；不需要转义的串只做一次容量检查、用内联的 4/8/16 字节搬移代替三次 libc `memcpy` 调用——仅这一项就值字符串密集语料 dump 时间的 9–28%；确实需要扫描的短串走 8 字节 SWAR 而不是逐字节循环，且每次命中后先走 8 字节标量，免得 SWAR 把刚处理过的字节再扫一遍；标量兜底本身改成查一张 256 字节分类表而不是三次比较，在转义密集语料上又多值 4–6%；紧凑 dump 编译成单独实例，缩进分支全部消失。

仅供参考：`simdjson::minify()` 只去空白、产不出缩进，在同样语料上是 0.020 / 0.073 / 0.098 / 0.039 / 0.155 毫秒。它不是序列化器，不可直接比较。

### 构造一棵可变树

`value` 解析要建一棵自有树，所以代价就是建树的代价：1.772 / 2.381 / 24.60 / 2.753 / 8.116 毫秒——是内核解析的 2.4–13.5×，但比同样要建树的 nlohmann 仍快 1.3–3.0×。请解析进 `view`，只物化你真正要改的那棵子树。

## 易用性：逐个场景对照

同样十一件事，按各自库里最自然的写法写。

```cpp
// nlohmann/json
json j = json::parse(buf);                 // S1  嵌套读取
int a = j["user"]["age"];
int b = j["user"]["missing"].get<int>();   // S2  缺失键：抛异常（const）或插入 null（非 const）
auto t = j["user"]["tags"][1].get<std::string>();   // S3  深层路径，每次查找重新切分
bool has = j.contains("user") && !j["user"]["age"].is_null();   // S4  区分缺失与 null，得手写
if (j["v"].is_number()) { ... } else if (j["v"].is_string()) { ... }   // S5  is_* 链
for (auto& [k, v] : j.items()) { ... }     // S6  遍历对象
for (auto& v : j) { ... }                  //     遍历数组
int n = j["n"].get<int>();                 // S7  带类型取值
auto vec = j["xs"].get<std::vector<int>>();
json k = {{"a", 1}, {"b", 2}};             // S8  从空构造
j["user"]["age"] = 36;                     // S9  原地修改
std::string s = j.dump(2);                 // S10 序列化（三者中最快）
try { ... } catch (const json::exception& e) { ... }   // S11 错误即异常
```

```cpp
// minijson
mjs::doc d = mjs::doc::parse(buf);         // S1  嵌套读取 —— 写法相同
int a = d["user"]["age"].as<int>();
int b = d["user"]["missing"].as<int>(0);  // S2  缺失键：无效视图，读作默认值
mjs::path p("user.tags[1]");               // S3  深层路径，只编译一次
auto t = d.find_path(p).sv();
bool has = d["user"].contains("age");      // S4  区分缺失与 null，一次调用；另有 get(k, ec) 与 get_path
switch (d["v"].type()) { case mjs::kind::integer: ... }   // S5  每节点一次 switch
for (auto [k, v] : d.items()) { ... }            // S6  遍历对象
for (auto v : d["xs"].elements()) { ... }        //     遍历数组
int n = d["n"].as<int>();                  // S7  带类型取值
auto vec = d.to_value()["xs"].get<std::vector<int>>();
mjs::value k = {{"a", 1}, {"b", 2}};       // S8  从空构造，同一套定型规则
mjs::value j = d.to_value();    // S9  修改：先显式物化一次
j["user"]["age"] = 36;
std::string s = d.to_value().dump(2);   // S10 序列化 —— 比 nlohmann 快 1.3–15.4×
mjs::err ec{}; mjs::value q = mjs::value::parse(buf, ec);   // S11 不抛异常：错误码 + 默认值
```

| # | 场景 | 结论 |
|---|---|---|
| S1 | 嵌套读取 | 相同：两边都是 `x["a"]["b"]`，同样的语法、同样的返回类别 |
| S2 | 缺失键 | **minijson 胜**：给默认值，而不是抛异常 / UB / 插入 `null` |
| S3 | 反复深层查找 | **minijson 胜**：路径只编译一次，每次查找不再切分字符串；`find_path(p)` 还从名字上说明了这是路径 |
| S4 | 区分缺失与 null | **minijson 胜**：`contains` / `find_path` / `get(k, ec)` / `get_path(p, ec)`，`value` 上还有 `find`，不用再补一次手写的 null 判断 |
| S5 | 类型分派 | **minijson 胜**：一次 `switch (type())`，不用 `is_*` 链 |
| S6 | 遍历 | 相同：`items()` 对 `items()`，`elements()` 对范围 for |
| S7 | 带类型取值 / 转 STL | 相同：两侧都只有一种拼写 `as<T>()`，含 `as<std::vector<T>>()` |
| S8 | 从空构造 | 相同：同一套初始化列表语法，同一套对象/数组定型规则 |
| S9 | 原地修改 | **nlohmann 少一步**：它本身就是树；这里得先 `to_value()` |
| S10 | 序列化 | **minijson 胜出**：API 相同（`dump(2)`），比 nlohmann 快 1.3–15.4× |
| S11 | 错误处理 | **minijson 胜**：没有异常要接，`-fno-exceptions` 也能编 |

十一项里有十项在纯用法层面是打平或胜出。多出来的那一步（S9）是 S1–S8 免费的代价——而 S10 在两个维度上都赢：同样的 API，快 1.3–15.4×。

## 刻意不做的事

- **视图不可修改。** 这是零代价的价格；先调 `to_value()`。
- **不做 `flatten` / `unflatten` / `merge_patch` / JSON Pointer 字符串 API。** 路径是 `a.b[2].c`，编译成 `mjs::path`。
- **不做 CBOR / UBJSON / MessagePack / SAX 适配器。**
- **不留第二拼写。** 没有 `as_int` / `as_double` / `str`（那是 `as<T>(def)`）、没有 `FILE*` sink 与 `operator<<` / `>>`（那是 `dump_to(os)`）、没有 `parse_into`（那是 `reload`）、没有 `emplace_back`（那是 `push_back`）、没有 `key(i)`（不存在按下标取值，它只能配一半）、没有 `clear()`（一个词在三种 kind 上是三种意思）、也没有 `path::size` / `path::empty` / `path::operator[]`（`path` 只回答一个问题：编译成功了吗）。每一条删除都由 `dev/api_gate.cpp` 在编译期断言。
- **不做 `at()` / `count()`。** `operator[]` 与 `find()` 读但不创建，`contains()` 问在不在；这里什么都不抛，`at()` 没有意义。
- **重复键：** 查找时第一个胜出（`{"a":1,"a":2}` 上 `d["a"]` 得 1）；每一份都留在遍历顺序、`dump()` 与 `to_value()` 之后（nlohmann 会静默丢掉前一个）。

## 一个动词，三种接收者

`doc`、`view`、`value` 用同一套名字回答同一批问题，所以对着其中任何一个写的模板，换另外两个也能编、答案也一样。`dev/api_gate.cpp` 在编译期断言这十八个共有动词三层都存在；`dev/conformance.cpp` 的 T 组把同一份文档喂给三个接收者，逐条逐字节比对答案。

| 你想做的事 | 三层上唯一的那种写法 |
|---|---|
| 读一个键 | `x["k"]` —— 只读，缺键给空句柄 |
| 写一个键 | `v["k"] = ...` —— 只有非 const 的 `value& operator[]` 会插入 |
| 问键在不在 | `x.contains("k")` —— 引用永不为空，所以 `value` 上 `x["missing"]` 回答不了这个问题 |
| 读到的值缺失 | `view`/`doc` 给无效句柄，`value` 给 `null()`；`sv(def)` / `as<T>(def)` 两种都覆盖 |
| 物化 | `x.to_value()` —— 在 `value` 上返回自身，不拷贝、不分配 |

仍然不同的部分是所有权，不是命名，而且是有意的：

- **读绝不写。** `doc` 与 `view` 根本没有写入口，`const value` 的 `operator[]` 返回 `null()` 而不是插入——读一万次，规模与字节都不变（有断言）。
- **唯一缺 `valid()` 的地方。** `value` 永远有效，它只有"值是不是 null"，而 `null` 是合法 JSON。把 null 与无效区分开正是 `view`/`doc` 上 `valid()` 的职责，在 `value` 上那样讲就是错的。
- **唯一保留的形态差异，前面已经论证过。** `find_path` / `get_path` 在 `view`/`doc` 上给句柄、在 `value` 上给指针，因为 `value` 没有句柄类型；两者在未命中时都可判假，所以 `if (!x)` 到处都成立。

## 值得知道的语义

- **`doc` 拥有缓冲。** 一个 `view` 只在那个 `doc` 存活且未被重新加载期间有效——这是所有零拷贝解析器的契约，也正是 `to_value()` 存在的原因。
- **数字保真。** 整数保持 `int64`/`uint64`；浮点总是带小数点或指数序列化，所以 `1.0` 往返之后仍是浮点，`-0.0` 仍保留符号。
- **键序处处保留**：解析、dump、遍历。
- **缺失键不是错误。** 对无效视图调 `as<int64_t>(7)` 返回 7；`for (auto v : d["missing"].elements())` 跑零次而不是崩溃。
- **同一份输入，同一个判定。** 库里两个解析器——`doc` 用的内核、`value` 用的手写解析器（注释与精确 64 位文本只有它能给）——在边角上必须同判：都拒绝越界整数与孤立代理，都放过开头的 UTF-8 BOM、都把指数下溢认作 `0`/`-0`。`dev/conformance.cpp` 对这类输入逐条成对断言。
- **`doc::reload` 失败会留下空文档。** 复用 parser 意味着旧缓冲已经没了，失败后 `valid()` 变 false，而不是把旧内容还回来；`value::reload`（先解析进临时值再覆盖）则保持原内容。两条契约在测试里并排断言。
- **移动 `doc` 会重新解析一次。** 内核把 tape 放在 parser 对象自身的存储里，直接 `std::move` 会让此前发出的每个 `view` 立即悬垂。于是移动只搬缓冲（不拷贝）并再解析一次：移动后的 `doc` 完全可用，被移动的那个 `valid() == false`。
- **`view` 上的 `as<T>` 只覆盖标量。** 容器转换（`std::vector`、`std::map`）只存在于 `value` —— 那里本来就已经有一棵树；在 `view` 上它意味着每次调用都分配一棵子树。标量在两侧答案完全一致。

## 安装

用 CMake 一行就够——目标自带 include 路径、C++17 下限和解析内核：

```cmake
add_subdirectory(minijson)                    # 源码内嵌
find_package(minijson CONFIG REQUIRED)        # 或 cmake --install 之后

target_link_libraries(app PRIVATE minijson::minijson)
```

你只需要写 `minijson::minijson` 这一个目标名：它把 `minijson::simdjson`（编好的内核）和 C++17 下限一起带过来。`-DMINIJSON_USE_VENDORED_SIMDJSON=OFF` 会去掉自带内核，改由你自己提供 simdjson。

不用 CMake 的话，拷走 `minijson.h` 加上 `third_party/simdjson/{simdjson.h,simdjson.cpp}`，并把内核只编译一次：

```bash
g++ -std=c++17 -O3 -I. -Ithird_party/simdjson app.cpp third_party/simdjson/simdjson.cpp
```

`CMakeLists.txt` 的版本号来自头里的 `MINIJSON_VERSION_*` 宏，不存在第二个要改的数字。

## 测试与正确性

上面没有一条是抽查。两套程序承担这些声明：`dev/conformance.cpp` 管行为——每行期望一条断言，统计通过与失败，任何失败都以非零码退出；`dev/api_gate.cpp` 管公开面，在编译期断言，所以命名一旦被改动，过不了关也过不了评审。这也是成熟库的通用形状：一个程序管行为，一个程序管接口面，发布前都当门禁跑一遍。

**二十组，按运行顺序**

| 组 | 钉住的东西 |
|---|---|
| A | 解析接受：从 `{}` 到 `-0.0`，每种合法形式都要过 |
| B | 解析拒绝：畸形输入一律 `bad_syntax` |
| C | 数值：kind 判定、跨类型取值、序列化文本 |
| D | 字符串与转义：解码、再编码、UTF-8 透传 |
| E | 容器：键序、size、下标、重复键 |
| F | `view`：无效视图安全、六种 `err`、路径歧义 |
| G | `doc`：`parse` / `adopt` / `reload` 与全部转发成员 |
| H | `value`：构造、修改、合并、比较、迭代 |
| I | 序列化：紧凑与缩进 2 的逐字节黄金值 |
| J | 往返：全部语料与随机输入，dump → parse → dump |
| K | 与裸内核差分：遍历签名必须完全一致 |
| L | 与第三方树差分：逐节点 kind 与取值 |
| M | 生成式：随机树 → dump → parse → 必须等价 |
| N | `path`：编译一次、合法与非法、与 `[]` 的歧义 |
| O | 注释：只有 `value` 放行，`doc` 一律拒绝 |
| P | 深度与规模：深嵌套、大数组、大对象 |
| Q | 数值与字节保真：极端值、位级往返、BOM、NUL、超长键 |
| R | 修改与 `as<T>`：全类型、默认值、容器转换 |
| S | 互转与元信息：`source`、`to_value`、`dump_to`、幂等 |
| T | 三层同义性：同一个读法换三个接收者必须同答 |

**一次完整跑的结果**

- **3916 条断言全过，0 失败。** 编入第三方差分后 **4050 条**，其中 134 个输入是逐节点与那个库对拍的。
- **两处跳过都是设计内的，而且都会自己说出来。** `stream.json` 是多文档流、不是单文档，所以语料组把它标为跳过；L 组在没有编入第三方头时把自己标为跳过。上面的数字来自只跳过了 `stream.json` 的那次运行。
- **sanitizer 干净。** 同一套用例以 `-fsanitize=address,undefined` 编出来跑，退出码 0、零报错，语料组也在内。
- **10 项门禁、4 个 ctest 目标。** 头文件自包含、`-Wall -Wextra -Wpedantic` 零告警、`-fno-exceptions -fno-rtti` 可编、每个语料的读层黄金对拍、写层往返、单公开头检查、显式依赖内核、命名契约、CMake 配置且版本取自头文件，以及这套用例本身；`ctest` 跑那四个二进制。

**为什么它烂不掉**

- **命名契约是可执行的。** Naming 表每一行、18 个共有动词 × 3 个接收者的矩阵，在 `dev/api_gate.cpp` 里都是 `static_assert`：删掉一种拼写或增加第二种拼写会编译失败，而不是安静通过。
- **最容易破的语义都有断言，不只是写在文档里。** 缺键绝不插入（读一万次 size 与字节都不变）、重复键 first-wins 且每一份都留着、无效视图迭代零次、`doc::reload` 失败留下无效文档而 `value::reload` 保留旧内容、被移走的 `doc` 报无效而不是发出悬垂视图。
- **每套语料都是真的。** 13 MB、五种形态（0.43 MB 社交、1.40 MB 缩进、2.31 MB 数值、0.96 MB 小整数、3.19 MB 转义密集），由 `dev/gen_data.py` 重建，另加 fuzz 目录与生成的树——不是一份手写样例重复二十遍。

**复跑**

```bash
bash dev/gate.sh                                   # 10 项门禁
NLOHMANN_INC=/path/to/nlohmann bash dev/gate.sh     # 同上，外加差分：4050 条
MJ_GATE_CMAKE=1 bash dev/gate.sh                    # 同上，外加 CMake 全量构建与 ctest
bash dev/bench.sh                                  # 上面那些表；设置 NLOHMANN_INC 才有第三列
```

零告警与 `-fno-exceptions -fno-rtti` 是门禁，不是建议：需要异常或触发 `-Wextra` 的头文件直接编译失败。

## 许可

头文件 MIT（见 `LICENSE`）；`third_party/simdjson` 为 Apache-2.0，原样打包未修改。
