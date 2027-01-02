# PLAN 3.0.0 — 第二个位置参数在 `doc` 与 `value` 上是两个不同的枚举

状态：**待办，只有这一条**。2.0.0 起公开 API 冻结（2.x 只增不改），删重载属于源码级破坏，
因此这条不进 2.x，进 3.0.0。本文是施工图，尚未动代码。

---

## 1. 问题：同一个位置，两个类型

解析入口在两侧各有一对"只给一个开关"的便捷重载：

| 位置 | 签名 | 第二个位置参数 |
| --- | --- | --- |
| `minijson.h:1350` | `doc::parse(std::string_view, source_policy)` | `source_policy` |
| `minijson.h:1435` | `doc::reload(std::string_view, source_policy)` | `source_policy` |
| `minijson.h:2762` | `value::parse(std::string_view, comments = reject)` | `comments` |
| `minijson.h:2803` | `value::reload(std::string_view, comments = reject)` | `comments` |

后果是三条，都是理解成本而不是能力缺口：

1. `doc::parse(s, mjs::comments::allow)` **编不过**（`doc` 没有 `comments` 重载），而
   `value::parse(s, mjs::comments::allow)` 成立。
2. `value::parse(s, mjs::source_policy::keep)` 也编不过——这是对的，`value` 不保留源文本，
   但它让"从 `doc` 换到 `value`"这一步必须改第二个实参，而不是只换个类型名。
3. 头文件自己在 `1310–1311` 写着"要指定其中一项就写全（另一项用默认值）"，与上面这四个
   重载正面矛盾：注释描述的是一个只吃 `parse_opts` 的世界。

`parse_opts`（`minijson.h:1312`）本来就是为这件事造的：`{source_policy policy, comments cs}`
两个开关、一个聚合体、无隐式转换，`parse(s, source_policy::keep)` 不会因此变二义。缺陷只在于
两对便捷重载让"第二位置"同时接受三种类型（`parse_opts` / `source_policy` / `comments`）。

---

## 2. 影响面（实测）

- `doc::parse` / `doc::reload` 传 `source_policy` 的调用点：**24 处**，全在 `dev/`
  （`api_gate` 2、`bench` 4、`bench_rest` 3、`conformance` 8、`doc_api_probe` 2、
  `fuzz_diff` 2、`fuzz_target` 2、`realworld_gate` 1）。
- `value::parse` / `value::reload` 传 `comments` 的调用点：**5 处**
  （`conformance` 3、`doc_api_probe` 1、`value_gate` 1）。
- 双语 README 提及 `source_policy::drop` 的正文 3 处（是散文，不是调用，改文案即可）。

合计 29 处机械改写，没有一处需要重新设计。

---

## 3. 方案取舍

**A. 删掉这 4 个便捷重载，第二位置只接受 `parse_opts`**（推荐）
- 改法：删 4 个重载；保留 `parse(sv, err&, ...)` 与 `parse(sv, err&, size_t&, ...)` 家族不变
  （错误通道本来就该单独占位）；给两个最常用的单向写法配 `constexpr` 工厂返回 `parse_opts`，
  C++17 可用：`mjs::keep_source()`、`mjs::comments_on()`。
- 收益：一个位置一个类型，注释与代码一致，`doc` ↔ `value` 迁移不再改实参。
- 代价：29 处调用点改写 + 4 个重载消失（源码级破坏，进 3.0.0）。

**B. 反向补齐**：给 `doc` 加 `comments` 重载、给 `value` 加 `source_policy` 重载。
- 否。`value` 不保留源文本，`source_policy` 在它上面没有语义；而补齐会走向注释里明确否掉的
  2×2 组合爆炸（再加 `bad_pos` 就是 8 个位置参数）。

**C. 只统一一半**：删 `value` 侧 `comments` 重载，保留 `doc` 侧 `source_policy`。
- 否。留下的是"第二个位置有时是 `parse_opts`、有时是 `source_policy`"，正是要消灭的那种。

**D. 什么都不做，只把差异写进 README。**
- 已做（`## Naming` → `### Why the two sides are not mirror images` 一节），但那只降低了发现成本，
  没有消除"同一位置两种类型"。

---

## 4. 改动清单（方案 A）

1. `minijson.h`：删 `doc::parse(sv, source_policy)`、`doc::reload(sv, source_policy)`、
   `value::parse(sv, comments = reject)`、`value::reload(sv, comments = reject)`；
   `parse_opts` 旁新增 `inline constexpr parse_opts keep_source()` 与 `comments_on()`。
2. `1310–1311` 的注释改为陈述事实：第二位置只有 `parse_opts`；要单个开关用两个工厂。
3. `dev/` 29 处调用点改写为 `parse(sv, mjs::parse_opts{...})` 或工厂形式。
4. `dev/api_gate.cpp` 增加编译期锁：`static_assert(!is_invocable_v<...parse 家族..., std::string_view, mjs::source_policy>)`
   与对应的 `comments` 版本，确保第二位置不再接受枚举。
5. 双语 README：`## Naming` 的表格补 `keep_source()` / `comments_on()` 两行；`### Why the two
   sides are not mirror images` 第一条不对称里删掉"第二个位置参数"以外的表述冲突；`## Start here`
   的"该用哪个 parse 重载"表按删后的重载集合重排；版本宏 3/0/0；CHANGELOG 开 `[3.0.0]` 段。

---

## 5. 验收

1. 门禁 19 项全绿，第 8 项 `api_gate` 里的两条 `static_assert` 必须存在且能反向验证：
   把任一被删重载加回去，必须立刻编译期红。
2. 一致性运行仍为 `5 022 872` 次检查 0 失败（本改动不碰语义，数字不许变）。
3. 矩阵仍为 `1 827` 格；`parse` 家族格子按删后的重载集合重算，不许出现"跳过"格。
4. 性能门禁 13 项全过，不允许出现回归（本改动只在编译期，理论上 0；实测必须 0）。
5. 双语 README 行结构 0 不一致，第 13 项文档契约通过（README 里印的调用都得编过）。

---

## 6. 施工顺序（每步可单独回滚）

1. 先加 `keep_source()` / `comments_on()` 两个工厂 + 单独的头文件测试（此时 4 个重载仍在，
   可对照两套写法等价）。
2. 改 `dev/` 29 处调用点 → 跑门禁，此时仍未删重载，红点只能是改写错误。
3. 删 4 个重载 + 加 `api_gate` 两条 `static_assert` → 跑门禁。
4. 改英文 README → 改中文 README → 行结构检查。
5. 版本宏 3/0/0 + CHANGELOG → 全量门禁 → 推送 → CI 9 job。

---

## 7. 明确不做

- 不给 `doc` 补 `comments` 重载，不给 `value` 补 `source_policy` 重载（方案 B）。
- 不把 `parse_opts` 改成带隐式转换构造的类型——那会让 `parse(s, source_policy::keep)` 重新变二义，
  正是注释里避开的坑。
- 不合并 `update` 与 `merge_patch`、不给 `view` / `doc` 加 `find`、不合并 `is_int` / `is_uint` /
  `is_double` / `is_number`、不减 `dump` / `dump_view` / `dump_to`：这些是语义差别，不是命名失误，
  理由写在 README 的 `## Naming` 一节。
- 不在 2.x 里做任何一部分：半套发布比不做更糟。
