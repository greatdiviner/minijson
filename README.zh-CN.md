# minijson

[English](README.md) | 中文

一个 C++23 的单头 JSON 库，解析器**就是** simdjson。

读路径跑在这个头文件内置的 simdjson 内核上，所以读的成本就是 simdjson 的成本——是实测出来的，不是宣称的。写路径用内置的可变树做构造与修改。一个头文件、两层能力、一次 include。

```cpp
#include "minijson.h"

mjs::doc d = mjs::doc::parse(R"({"user":{"name":"ada","tags":["x","y"]}})");
d.find("user.tags[1]").sv();          // "y"  —— 零拷贝，直接指向 d 的缓冲
d["user"]["name"].str();              // "ada"

mjs::jv v = mjs::to_value(d.root());  // 确需修改时再物化
v["user"]["age"] = 36;
v.dump(2);
```

## 为什么是这个形状

视图和值本来就是两回事，把它们硬压成同一套语义，正是单语义库开始别扭的地方：

- **`mjs::view` 是视图。** 字符串是 `string_view`，指进文档缓冲。不拷贝、不分配。`doc` 必须活得比视图长。
- **`mjs::jv` 是值。** 自己持有数据，可以从空构造、可以改、可以独立传递和释放。
- **`mjs::to_value()` 是唯一的桥**，显式且单向。没有隐藏拷贝，也不会因为对临时对象写了 `operator[]` 就把 3 GB 文档整个物化。

把两者分开，正是读路径能保持零成本的原因。

## 安装

把 `minijson.h` 放进项目，连同内置依赖：

```
minijson.h
third_party/simdjson/simdjson.h
third_party/simdjson/simdjson.cpp
```

```bash
g++ -std=c++23 -O3 -march=native -I. -Ithird_party/simdjson your.cpp third_party/simdjson/simdjson.cpp
```

CMake：

```cmake
add_library(simdjson STATIC third_party/simdjson/simdjson.cpp)
target_include_directories(simdjson PUBLIC third_party/simdjson)
target_link_libraries(app PRIVATE simdjson)
```

本头不抛异常，可在 `-fno-exceptions -fno-rtti` 下编译。

## 读层：相对 simdjson 零成本

同进程、同编译单元，`-O3 -march=native`，N 次取最小值。`view` 指本库的对外接口（解析、取成员、迭代数组、抽标量）；`simdjson` 是干同样活的裸内核。

### 解析（ms，越小越好）

| 语料 | 大小 | view | simdjson | 偏差 | view GB/s |
|---|---:|---:|---:|---:|---:|
| twitter | 0.43 MB | 0.196 | 0.197 | −0.6% | 2.19 |
| tw_indent | 1.40 MB | 0.355 | 0.355 | −0.03% | 3.94 |
| nums | 2.31 MB | 1.84 | 1.86 | −1.0% | 1.24 |
| s32 | 0.96 MB | 0.227 | 0.231 | −1.7% | 4.23 |
| esc | 3.19 MB | 3.24 | 3.23 | +0.3% | 0.99 |

解析 + 迭代 + 抽字段（数值与字符串）落在同一条带内：每个测点都在裸内核的 ±1.5% 以内，多数在 ±0.5% 以内。1% 以下的差值属于本机的测量噪声（2 vCPU、无隔离核）。

封装层不增加分配、不做虚函数分派、不构造临时 `std::string`、也不二次拷贝输入：`doc` 持有 `padded_string` 并直接交给 `parser::parse`，与裸内核走同一条路。

## 相对 nlohmann/json 的性能

同进程、同编译参数、同语料（`dev/bench.cpp` 可复跑）。

### 解析

| 语料 | view | nlohmann | 倍数 |
|---|---:|---:|---:|
| twitter | 0.196 | 2.07 | 10.6× |
| tw_indent | 0.355 | 2.20 | 6.2× |
| nums | 1.84 | 21.4 | 11.6× |
| s32 | 0.227 | 1.64 | 7.2× |
| esc | 3.24 | 8.34 | 2.6× |

解析 + 迭代 + 抽字段的倍数一致，因为成本由解析主导。

### 序列化

| 语料 | view | jv | nlohmann | view 相对 nlohmann |
|---|---:|---:|---:|---:|
| twitter | 0.425 | 0.520 | 0.271 | 慢 1.57× |
| tw_indent | 0.566 | 0.524 | 0.263 | 慢 2.15× |
| nums | 3.39 | 4.48 | 2.29 | 慢 1.48× |
| s32 | 0.495 | 0.619 | 0.207 | 慢 2.39× |
| esc | 5.32 | 7.34 | 5.45 | 快 1.02× |

**序列化是本库唯一比对方慢的地方**，在普通文档上慢 1.5–2.4×。这一点如实写出来：dump 走的是 simdjson DOM，每次取值都过一遍 `error_code` 检查，且严格保持成员的书写顺序；而 nlohmann 是从一棵本来就为输出塑好形的树上写。序列化多于解析时这个差距要紧，反过来就不要紧。

## 相对 nlohmann/json 的易用性

| 需求 | nlohmann | minijson |
|---|---|---|
| 读嵌套 | `j["a"]["b"]` | `d["a"]["b"]` —— 同样的写法 |
| 读缺失键 | 抛异常 / const 下未定义 | 返回无效视图，读它得到默认值 |
| 区分「缺失」与「null」 | `contains` 再手工判 | `contains()`、`opt()`、`get(key, ec)` |
| 深层路径 | 逐层链式写 | `d.find("a.b[2].c")`，或编译一次成 `mjs::path` 复用 |
| 键顺序 | 默认按字母序重排（要保序得用 `ordered_json`） | 始终按书写顺序保留 |
| 迭代对象 | `for (auto& [k, v] : j.items())` | `for (auto [k, v] : o.entries())` |
| 迭代数组 | `for (auto& v : j)` | `for (auto v : d.items())` |
| 取类型化值 | `j["n"].get<int>()` | `v.as<int>()`、`v.get<int>("n", def)` |
| 转 STL 容器 | `get<std::vector<T>>()` | `jv::get<std::vector<T>>()` |
| 初始化列表构造 | `json j = {{"a", 1}, {"b", 2}}` | `mjs::jv j = {{"a", 1}, {"b", 2}}` —— 同一套推导规则（全是二元组→对象，否则数组） |
| 就地修改 | `j["k"] = 1` | `to_value()` 之后 `jv["k"] = 1` |
| 序列化 | `j.dump(2)` | `v.dump(2)` |
| 流式 IO | `operator<<` / `>>` | 同，作用于 `jv` |
| 出错抛异常 | 默认抛 | 从不抛；用 `err` 码与默认值 |
| 零拷贝读 | 不支持（自己持有一棵树） | 支持——`view::sv()` 直接指向源缓冲 |
| 边解析边遍历 2 GB 文件 | 不能 | 能，完全不用物化 |
| 头文件体量 | 单个约 1 MB，编译慢 | 约 52 KB 头 + simdjson 合并版 |

### 它刻意不做的事

- **视图不能修改。** 这是零成本的代价。要先调 `to_value()`。
- **没有 `flatten` / `unflatten` / `merge_patch` / JSON Pointer 字符串接口。** 路径用 `a.b[2].c`，可一次编译成 `mjs::path`。
- **没有 CBOR / UBJSON / MessagePack / SAX 适配器。**
- **重复键：** 查找时后者生效；迭代时两个都还在（nlohmann 会静默丢掉前一个）。

## 需要知道的语义

- **`doc` 持有缓冲。** 由它取得的 `view`，只在那个 `doc` 存活且未被 reload 期间有效。这与任何零拷贝解析器的契约一致，也正是 `to_value()` 存在的理由。
- **数字精度。** 整数保持 `int64`/`uint64`（不经 `double` 往返）；浮点输出时一定带小数点或指数，使 `1.0` 往返后仍是浮点、`-0.0` 往返后仍保留符号。
- **键顺序处处保留**：解析、序列化、迭代。
- **缺失键不是错误。** `d["missing"]` 是无效视图；`as_int(7)` 返回 7。写 `for (auto v : d["missing"].items())` 是走零次循环，而不是崩溃。

## 验证

```bash
bash dev/gate.sh          # 7 项门禁：头文件自包含、-Wall -Wextra -Wpedantic 零警告、
                          # -fno-exceptions 可编、读层对 5 个语料与裸内核做黄金比对、
                          # 写层往返、单头体检
./dev/bench.cpp           # 上表的数字；加 -I<nlohmann 路径> 才有第三列
```

语料由 `dev/gen_data.py` 生成（13 MB，不入库）。

## 许可

本头为 MIT。`third_party/simdjson` 为 Apache-2.0，版权归 simdjson 作者，未作修改地内置。
