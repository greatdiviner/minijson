# PLAN 2.0.0 — 给 `value` 一个真正的 null 表示，让"没有东西"在四种句柄上只有一个答案

状态：**已按方案 C 落地，版本 2.0.0**。本文件是施工图 + 施工记录，两份合一。
落地结果（2027-01-02）：
- 头文件 7 处改动（含版本宏），测试 16 处断言 + 1 个用例生成器，矩阵新增第 9 种状态块。
- 红点与预测基本一致：首跑 119 条（46 条来自 null 生成器，其余为逐条清单里的站点），
  机械修完后**一次全绿**，没有出现设计稿担心的"第三类冲突"。
- 门禁 19 项全绿；计数 **680** 运行期 / **99** 编译期 / **1 827** 矩阵格；
  一致性运行 **5 022 872** 次检查 0 失败。
- 唯一与设计稿的偏差：`probe_missing` 里对非 const `value` 调 `operator[]` 会插入 null 占位
  （正是本文 §2 记录的 find-or-create 语义），所以读探针一律改走 `const` 句柄，写侧承诺另列。
- 反向验证（§5 第 6 条）已做：把 `value_ref::type()` 的 `invalid` 改回 `null`，第 10 项当场红。

---

## 1. 目标：一条可判定的判据

改完之后，下面四条对**所有**输入、**所有**句柄都成立，而且 `api_gate` 用运行期断言把它们钉住：

1. `type()` 只说一件事：这个位置**是什么**。`kind::null` 只表示"这里是一个 JSON null"；`kind::invalid` 只表示"这里没有东西"（缺键、越界、解析失败、从没物化）。
2. 四种句柄（`doc` / `view` / `value` / `value_ref`）对同一个输入给**同一个** `kind`。
3. 任何读操作在"没有东西"上都返回调用方给的默认值，不崩、不抛（**这条今天已经成立，不许破**）。
4. `dump()` 在"没有东西"上仍然输出 `null`（今天成立，且是刻意保留的：写出永远要交一份合法 JSON）。

判据的反面就是今天的缺陷：`val["zz"].is_null()` 为真、"键存在且是 `null`"也为真 —— 于是 `find(缺键)` 与"键是 null"在 **`value_ref` 上不可区分**，而在 `view` / `doc` 上可以区分。

---

## 2. 今天的事实（逐条给代码位置，行号对 `8bd8b23`）

| 事实 | 位置 | 结果 |
| --- | --- | --- |
| `value` 只有 `yyjson_mut_doc* d_` 一个成员，`sizeof == 8` | `minijson.h:2637` 附近 | 表示"有没有文档"只能靠 `d_` 是否为空 |
| 默认构造惰性，不建 doc | `minijson.h:2537` `value() = default` | `value v;` 实测 **1.4 ns** |
| `value(std::nullptr_t) {}` **空函数体**，同样不建 doc | `minijson.h:2558` | `value(nullptr)` 和 `value v;` **表示完全相同** |
| 首次写才建 doc + null 根 | `minijson.h:2837` `write_()` | `yyjson_mut_doc_new` + `yyjson_mut_null`，约 50 ns |
| `value::type()` 转发 `value_ref::type()` | `minijson.h:2640` | 于是 `d_ == nullptr` 时看 `value_ref` 的口径 |
| `value_ref::type()` 对 `!n_` 返回 `kind::null` | `minijson.h:1936` | **这就是缺陷所在** |
| `view::type()` 对 `!v_` 返回 `kind::invalid` | `minijson.h:838` | 已正确 |
| `doc::type()` = `root().type()`；`doc{}` 的 root 无效 | `minijson.h:1481` 附近 | 已是 `invalid` |
| `view::is_null()` 带 `valid()` 前置（`:859`），`value_ref::is_null()` 不带（`:1951`） | `minijson.h:859` / `:1951` | 两者对"空"的回答因此相反 |
| `clone_into_` 把"没有 doc"的 value 拷成一个 **null 节点** | `minijson.h:2847` | 这是"空即 null"的写入侧强制转换，**要保留** |
| `dump()` 对 `!d_` 直接返回 `"null"` | `minijson.h:2740` 附近 | 要保留 |
| 解析失败时 `d_` 保持空 | `parse_impl` | 与 `value v;` 不可区分 —— 缺陷的第二个面 |

一句话概括今天的根因：**`value` 用"没有文档"同时表示"还没有值"和"一个 null 值"两种状态**，所以 `value_ref` 只能把两种情况都报成 `null`。

---

## 3. 四个候选方案与取舍

| 方案 | 做法 | 代价 | 判决 |
| --- | --- | --- | --- |
| **A. 默认构造即物化** | `value()` 就建 doc + null 根 | `value v;` **1.4 ns → ~50 ns 且一次分配**，这是最常见的写法 | 否。为了一个 `kind` 让所有 `value` 构造变贵，方向反了 |
| **B. 指针里藏一位** | `d_` 用 tag pointer 标记"已物化/未物化" | `sizeof` 不变，但每次 `d_` 使用都要解 tag；内核函数接收 `d_` 的地方全部要过一层 | 否。税加在每条热路径上，换一个枚举值 |
| **C. 显式 null（推荐）** | `value(nullptr)` **物化**一个 null 节点；默认构造保持惰性并报 `invalid`；`value_ref::type()` 对 `!n_` 改报 `invalid` | 只有显式构造 null 的调用点付 50 ns；`value v;` 保持 1.4 ns | **是**。改动小、语义最直、可回滚 |
| D. 只改 `value_ref` | 不动 `value`，仅把 `!n_` 改成 `invalid` | —— | 已实测：**115 处断言红，修完机械项仍剩 46 处**，因为 `value{}` 与"解析失败"共用表示。这条路必须配 C 才走得通 |

方案 C 的关键点：**"没有值"和"值是 null"的分界由调用方决定，而不是由库猜。**
想要 null 就写 `value(nullptr)`；写 `value v;` 表示"还没有值"，它在被写入之前就是 `invalid`。

---

## 4. 方案 C 的改动清单（按文件、按顺序）

### 4.1 `minijson.h`（6 处，全部局部）

1. `value(std::nullptr_t)` —— 由 `{}` 改为物化：
   ```cpp
   value(std::nullptr_t) { yyjson_mut_doc* d = new_doc_(); yyjson_mut_doc_set_root(d, yyjson_mut_null(d)); }
   ```
   即"和 `write_()` 的第一次调用做同一件事"，可以让构造函数直接调用 `write_()` 一次再丢掉返回的 `value_ref`。
2. `value_ref::type()` —— `if (!n_) return kind::invalid;`（唯一一行）。
3. `value_ref::is_null()` —— 保持 `type() == kind::null`，于是空句柄自动变成 `false`（无需改代码，行为跟着 2 变）。
4. `value::operator==(const value&)` —— 空对空用有效位判定，不用 `is_null()`：
   ```cpp
   if (!a || !b) return !a && !b;      // 都没有节点 = 相等（原为 is_null() && o.is_null()）
   ```
5. `value_ref::operator==(const value_ref&)` —— 同上：`if (!n_ || !o.n_) return !n_ && !o.n_;`
6. 三处标量比较里的 `== nullptr` —— **改成只认 `kind::null`**：
   ```cpp
   if constexpr (std::is_same_v<U, std::nullptr_t>) return type() == kind::null;
   ```
   位置：`minijson.h:925`（view）、`:2380`（value_ref）、`:2721`（value）。
   *理由*：`== nullptr` 从今以后回答"它是不是一个 JSON null"，与 `type()` 同口径；"缺键"要问 `valid()`。这会让 `j["k"] == nullptr` 对缺键为 **false**，与 nlohmann 不同 —— 这是**有意**的，因为本库能区分，而 nlohmann 不能。README 必须写清。

### 4.2 测试与门禁（16 处断言 + 1 个生成器）

| 文件:行 | 今天断言什么 | 2.0.0 改成 |
| --- | --- | --- |
| `conformance.cpp:420` | 解析失败的 `value` `is_null()` | `!v.valid() && v.type() == kind::invalid` |
| `conformance.cpp:770` | `value v;` 是 null | `!v.valid() && v.type() == kind::invalid` |
| `conformance.cpp:1200` | 注释被拒后 `v3.is_null()` | `!v3.valid()` |
| `conformance.cpp:1350` | `1e400` 解析失败 `v.is_null()` | `!v.valid()` |
| `conformance.cpp:1371` | `!parse(t).is_null()` 当作"解析成功" | `parse(t).valid()` |
| `conformance.cpp:1475` | `value arr; arr.is_null()` | `!arr.valid()` |
| `conformance.cpp:1606` | `val["zz"].is_null()`（缺键） | `!valid() && type() == invalid` |
| `conformance.cpp:1612` | `val[99].is_null()`（越界） | 同上 |
| `conformance.cpp:1614` | `val["s"][0].is_null()` | 同上 |
| `conformance.cpp:1911` | `bad.is_null() && nul.is_null()`"区分不了" | `bad.type()==invalid && nul.type()==null`，并把注释改成"2.0.0 起能分开" |
| `conformance.cpp` M 段生成器 | null 节点用 `value{}` 生成 | 用 `value(nullptr)` 生成，否则 `back == v` 语义不成立（46 条失败全部来自这里） |
| `conformance.cpp:1601` | `v["nil"].is_null() && val["nil"].is_null()` | 不变（两边都是真 null 节点） |
| `value_gate.cpp:44` | `j["absent"].is_null()` | `!valid() && invalid` |
| `value_gate.cpp:74` | `value nul = {}` 是 null | `!nul.valid()`；另加 `value(nullptr).is_null()` 为真 |
| `api_gate.cpp:460` | `to_value()` 空视图给 null | `!valid()` |
| `api_gate.cpp:519` | `cval["zz"].is_null()` | `!valid() && invalid` |
| `api_gate.cpp:554` | `bad.is_null() && nul.is_null()` | 分两条断言，同 1911 |
| `matrix.cpp` | 8 种 kind 各一列 | 增加第 9 个 Case：`{"missing", nullptr, kind::invalid, 0, 0}`，只探"读回默认值、`valid()==false`、`dump()=="null"` |

### 4.3 计数与文档

- `dev/assert_count.sh`：矩阵格数会变（+1 种 kind × 4 句柄 × 每句柄新增断言），跑一遍取值写回 `matrix.cpp` 的 `// cells == N` 与 README 双语 **Evidence** 行。
- `README.md` / `README.zh-CN.md`：
  - 「Stability and support」：把 2.0.0 那条语义变更写成一句可核验的话（"an invalid `value_ref` reports `kind::invalid`；`value(nullptr)` is now a real null node"）。
  - 「One verb, three receivers」表：加一行 `type()` 的"没有东西"口径；把 `== nullptr` 那段的措辞从"缺键或 null 都为真"改成"只有真 null 为真，缺键问 `valid()`"。
  - 迁移提示：`is_null()` 判"空"改 `valid()`；`value{}` 想要 null 改 `value(nullptr)`。
- `CHANGELOG.md`：新 `## [2.0.0] — <日期>` 段，三条 bullet：语义、迁移、以及"为什么不是 1.x"（引用本文 §2 的根因）。
- 版本：`MINIJSON_VERSION_MAJOR 1 → 2`；`CMakeLists.txt` 从头部解析，无需改。

---

## 5. 必须变绿/变红的验收清单

按顺序跑，任何一步红都停：

1. `CXX=g++ NLOHMANN_INC=$HOME/.cache/nlohmann bash dev/gate.sh` → 19 项全通过（第 15 项本机跳过）。
2. `bash dev/assert_count.sh --md` → 三项数字与 README 双语一致。
3. `NLOHMANN_INC=... ITERS=100000 NRUN=3 bash dev/perf_gate.sh` → 全项通过；重点看两行**不许变慢**：
   - `value` 默认构造（惰性）仍 ≈1.4 ns；
   - `v["k"] = 1` 与结构体路径的比值不动（本次改动不碰写路径）。
4. 双语 README 结构校验：613+/613+ 行、五类行（blank/fence/table/head/text）0 处不一致。
5. CI 9 个 job 全绿（含 macOS clang++、Windows cl、-m32、ARM、ASan+UBSan、libFuzzer、perf gate）。
6. **反向验证**：故意把 `value_ref::type()` 的 `invalid` 改回 `null`，确认 `gate.sh` 第 10 项立刻红 —— 证明这条语义被门禁钉住，不是靠注释活着。

---

## 6. 施工顺序（每步一个可回滚的提交）

1. **行为先行**：`value(std::nullptr_t)` 物化 + `value_ref::type()` 改 `invalid` + 两个 `operator==` 改有效位判定。此时门禁应当大面积变红 —— 这是预期的，红的就是 §4.2 那张表。
2. **测试跟随**：按 §4.2 逐条改，每改一个文件跑一次对应门禁（`conformance` 单跑 3 秒，`value_gate`/`api_gate` 各 1 秒）。
3. **矩阵补第 9 种 kind**，重新计数，写回 `matrix.cpp` 自校验常量。
4. **文档**：README 双语 + CHANGELOG + 版本号。
5. **全量门禁 + 性能门禁 + 推送 + CI**，把 §5 六条的结果贴进提交说明。

**回滚点**：第 1 步单独成提交，若第 2 步发现新的第三类冲突（例如某个 API 依赖 `value{}` 是 null），`git revert` 那一个提交即可回到 1.0.0 语义，不留半成品。

---

## 7. 风险与已排除项

| 风险 | 评估 | 处置 |
| --- | --- | --- |
| 用户代码里 `value v; if (v.is_null())` 变了 | 真实但可控：`is_null()` 只对真 null 为真，`valid()` 覆盖"还没有值" | README 写迁移两句；`CHANGELOG` 顶格标注 |
| `value(nullptr)` 从 1.4 ns 变 50 ns | 只影响**显式**构造 null 的调用点；`value v;` 不受影响 | 可接受；性能门禁加一行盯它 |
| `== nullptr` 语义收紧 | 与 nlohmann 行为分叉，但本库能区分缺键与 null，分叉是特性 | README 明确写"缺键问 `valid()`" |
| 矩阵/断言计数漂移 | 必然发生 | §5 第 2 条要求复算并同步双语证据行 |
| `sizeof(value)` 变化 | **不变**（仍是 8 字节） | 无需处理 |
| 再次出现第三类冲突 | 概率中等（今天已排掉 115→46 的那批） | 第 1 步独立提交，可整体 revert |

**明确不做**：不改 `clone_into_` / `dump()` 的"空→null"强制转换（它们是写入与叙事的正确行为）；不引入额外的 `kind` 值；不动 `doc` / `view`（它们今天已经正确）。
