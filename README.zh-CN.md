# minijson

中文 | [English](README.md)

**一个头文件。SIMD 级解析，可变树编辑，零拷贝读取。**

读路径跑在这份头里内置的 simdjson 内核上，解析开销与内核本身完全一致——下面是实测，不是宣称。写路径用内置的可变树，改起来像 nlohmann/json。两层能力，一次 include。

```cpp
#include "minijson.h"

mjs::doc d = mjs::doc::parse(R"({"user":{"name":"ada","tags":["x","y"]}})");
d.find("user.tags[1]").sv();          // "y"，零拷贝，指进 d
d["user"]["name"].str();              // "ada"
d["user"]["missing"].as_int(7);       // 7，不抛异常，不插入 null

mjs::jv v = mjs::to_value(d.root());  // 只在确实要改时才实体化
v["user"]["age"] = 36;
v.dump(2);
```

## 你得到什么

- **内核级读取。** 解析就是内核的解析：输入不二次拷贝、不分配内存、无虚函数调用，字符串是指向你缓冲的 `string_view`。
- **缺失的键不是错误。** `d["missing"]` 是一个无效视图，读它得到默认值；不抛异常、不插入 `null`、不把文档改坏。需要区分缺失与 null 时用 `contains()` / `opt()` / `get(key, ec)`。
- **带类型的路径，编译一次复用。** `a.b[2].c` 编译成 `mjs::path`，循环里重复查询不必每次切字符串。
- **改起来像 std::map。** `jv` 支持 `operator[]`、`push_back`、`erase`、`update`、`dump(indent)`、`operator<<`/`>>`，以及初始化列表推导（规则与 nlohmann 相同：全是二元组就成对象，否则成数组）。
- **键序、精确整数、不抛异常。** 从输入到 dump 全程保序；整数保持 `int64`/`uint64`，不经 `double` 往返；`-fno-exceptions -fno-rtti` 下可编译。

## 为什么是这个形状

视图和值是两种东西；把它们混成一个类型，正是单一语义库开始别扭的地方：

- **`mjs::view` 是视图。** 字符串指向文档缓冲，不拷贝、不分配。`doc` 必须活得比它的视图长。
- **`mjs::jv` 是值。** 自持数据，可以从零构造、修改、传递、独立释放。
- **`mjs::to_value()` 是唯一的桥**，显式且单向——不会因为有人在临时量上写了 `operator[]`，就把 2 GB 文档悄悄实体化。

把两者分开，读路径才可能保持免费。

## 性能：三个库，同一个进程

同一个二进制、同一个编译单元、同一批语料，绑单核、60 次取最小值，`-O3 -march=native`。每一格都由 `dev/bench.cpp` 复现；语料由 `dev/gen_data.py` 生成。

### 解析（ms，越低越好）

| 语料 | 大小 | minijson `view` | simdjson | nlohmann | view GB/s | nlohmann GB/s | 相对 nlohmann |
|---|---:|---:|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | **0.195** | 0.196 | 1.74 | 2.19 | 0.25 | 8.9× |
| tw_indent | 1.40 MB | **0.346** | 0.346 | 1.91 | 4.04 | 0.73 | 5.5× |
| nums | 2.31 MB | **1.81** | 1.81 | 20.2 | 1.27 | 0.11 | 11.1× |
| s32 | 0.96 MB | **0.230** | 0.234 | 1.70 | 4.17 | 0.57 | 7.4× |
| esc | 3.19 MB | **3.21** | 3.21 | 8.23 | 1.00 | 0.39 | 2.6× |

每一格与裸内核的差都在 ±2% 以内，也就是这台机器的噪声底（2 vCPU、未做核隔离）。这里的解析不是"几乎免费"，而是同一次调用。

### 解析 + 全树遍历（ms）

遍历走遍文档每个节点，累加所有数值与所有字符串长度——两边做完全相同的活，不给字段捷径。

| 语料 | 大小 | minijson `view` | simdjson | nlohmann | 相对 simdjson | 相对 nlohmann |
|---|---:|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | 0.336 | 0.286 | 1.94 | +17% | 快 5.8× |
| tw_indent | 1.40 MB | 0.492 | 0.442 | 2.07 | +11% | 快 4.2× |
| nums | 2.31 MB | 2.90 | 2.60 | 21.6 | +11% | 快 7.5× |
| s32 | 0.96 MB | 0.327 | 0.309 | 1.80 | +6% | 快 5.5× |
| esc | 3.19 MB | 3.36 | 3.33 | 8.51 | +1% | 快 2.5× |

这是便利层唯一要付钱的地方：相对手写 DOM 递归约 +10%，买到的是有效性与范围守卫——正是它让 `for (auto [k, v] : o.entries())` 在缺键时不崩。每个节点用一次 `switch (v.kind_of())` 判型就能贴近地板；如果扫描比这更热，用 `view::raw()` 拿到下层的 element。

### 序列化，紧凑（ms）

simdjson 不提供序列化器。它那一列是对 `dom::element` 手写的递归 dump——也就是你能写出来的最朴素版本——所以这张表同时说明本库的 dump 相对"自己写一份"省了多少。

| 语料 | minijson `view` | minijson `jv` | simdjson（手写） | nlohmann | view 相对 nlohmann |
|---|---:|---:|---:|---:|---:|
| twitter | 0.407 | 0.538 | 0.645 | **0.249** | 慢 1.6× |
| tw_indent | 0.435 | 0.545 | 0.643 | **0.258** | 慢 1.7× |
| nums | 3.54 | 4.29 | 4.43 | **1.87** | 慢 1.9× |
| s32 | 0.492 | 0.641 | 1.05 | **0.189** | 慢 2.6× |
| esc | 5.35 | 6.06 | 6.53 | **5.17** | 慢 1.03× |

### 序列化，缩进 2（ms）

| 语料 | minijson `view` | minijson `jv` | simdjson（手写） | nlohmann | view 相对 nlohmann |
|---|---:|---:|---:|---:|---:|
| twitter | 0.600 | 0.806 | 0.960 | **0.312** | 慢 1.9× |
| tw_indent | 0.516 | 0.811 | 0.934 | **0.314** | 慢 1.6× |
| nums | 4.49 | 6.79 | 6.93 | **2.64** | 慢 1.7× |
| s32 | 0.640 | 0.791 | 1.49 | **0.279** | 慢 2.3× |
| esc | 5.82 | 6.18 | 7.09 | **5.22** | 慢 1.1× |

**序列化是本库输给 nlohmann 的地方**，慢 1.0–2.6×。如实说：dump 走的是经 `error_code` 检查的 DOM 访问器，而 nlohmann 写的是已经为输出塑好形的树。但相对同一 DOM 上的手写遍历，本库快 1.2–2.1×——差距在 DOM，不在接口。

仅作参考：`simdjson::minify()` 只去空白、产不出缩进输出，在同样语料上是 0.016 / 0.072 / 0.151 / 0.039 / 0.225 ms。它不是序列化器，不可直接比较。

### 建可变树

`jv` 解析会建一棵自持树，所以要付建树的钱：同样语料上 2.37 / 3.20 / 25.9 / 3.04 / 9.03 ms——是内核解析的 9–14×，比 nlohmann 慢 1.1–1.8×。先解析成 `view`，只把真正要改的子树实体化。

## 易用性对照 nlohmann/json

| 需求 | nlohmann | minijson |
|---|---|---|
| 嵌套读取 | `j["a"]["b"]` | `d["a"]["b"]` —— 形状一致 |
| 读缺失的键 | 抛异常 / const 上未定义 | 无效视图；读它得到默认值 |
| 区分缺失与 null | `contains` 加手工判断 | `contains()`、`opt()`、`get(key, ec)` |
| 深层路径 | 每层逐个串 | `d.find("a.b[2].c")`，或编译成 `mjs::path` 复用 |
| 热循环里判类型 | `is_*` 链 | 每个节点一次 `switch (v.kind_of())` |
| 键序 | 默认按字母重排 | 始终按写入顺序，从解析到 dump |
| 遍历对象 | `for (auto& [k, v] : j.items())` | `for (auto [k, v] : o.entries())` |
| 遍历数组 | `for (auto& v : j)` | `for (auto v : d.items())` |
| 类型化取值 | `j["n"].get<int>()` | `v.as<int>()`、`v.get<int>("n", def)` |
| 转成 STL 容器 | `get<std::vector<T>>()` | `jv::get<std::vector<T>>()` |
| 初始化列表构造 | `json j = {{"a", 1}, {"b", 2}}` | `mjs::jv j = {{"a", 1}, {"b", 2}}` —— 推导规则相同 |
| 就地修改 | `j["k"] = 1` | 先 `to_value()`，再 `jv["k"] = 1` |
| 序列化 | `j.dump(2)` | `v.dump(2)` |
| 流式 IO | `operator<<` / `>>` | 一样，作用在 `jv` 上 |
| 出错抛异常 | 默认抛 | 从不抛；错误是 `err` 码与默认值 |
| 零拷贝读取 | 不行，它自持一棵树 | 可以，`view::sv()` 指向源缓冲 |
| 头文件成本 | 约 1 MB，编译慢 | 约 52 KB，外加 simdjson amalgamation |

## 它刻意不做的事

- **视图不能就地改。** 这是零开销的价格：先调 `to_value()`。
- **没有 `flatten` / `unflatten` / `merge_patch` / JSON Pointer 字符串接口。** 路径用 `a.b[2].c`，编译成 `mjs::path`。
- **没有 CBOR / UBJSON / MessagePack / SAX 适配器。**
- **重复键：** 查找到最后一个生效；迭代时两个都在（nlohmann 会静默丢掉前一个）。

## 需要知道的语义

- **`doc` 持有缓冲。** 视图只在对应 `doc` 存活且未 reload 期间有效——这是所有零拷贝解析器的契约，也是 `to_value()` 存在的原因。
- **数字保真。** 整数保持 `int64`/`uint64`；浮点总会带小数点或指数，所以 `1.0` 往返后仍是浮点，`-0.0` 保号。
- **键序全程保留**：解析、dump、迭代。
- **缺键不是错误。** 无效视图上 `as_int(7)` 返回 7；`for (auto v : d["missing"].items())` 执行零次而不是崩溃。

## 安装

```bash
g++ -std=c++23 -O3 -march=native -I. -Ithird_party/simdjson app.cpp third_party/simdjson/simdjson.cpp
```

拷贝 `minijson.h` 与 `third_party/simdjson/{simdjson.h,simdjson.cpp}`。CMake 用户把 amalgamation 编成静态库再链接。

## 验证

```bash
bash dev/gate.sh     # 7 项门禁：头文件自包含、-Wall -Wextra -Wpedantic 零警告、
                     # -fno-exceptions 可编译、读层对 5 语料与内核黄金比对、
                     # 写层往返、单头体检、依赖显式声明
bash dev/bench.sh    # 可选：上面那些表；设置 NLOHMANN_INC 才有第三列
```

## 许可

头文件 MIT；`third_party/simdjson` 为 Apache-2.0，原样内置。
