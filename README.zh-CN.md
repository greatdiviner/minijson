# minijson

[English](README.md) | **简体中文**

**一个头文件。零接口税。解析比易用型 C++ 基线快 6.2×–27.1×，写出快 2.0×–24.0×；而相对它封装的那个 C 内核是 0.99×–1.00×（直接 A/B 实测）。**

`minijson` 是一个 C++17 单头文件，封装的是一份随仓库一起交付、手工调优的 C JSON 内核。它保留 C++ 程序员本来就在敲的那套词——`is_*`、`as<T>`、`contains`、`find_path`、`operator[]`、`dump`——但每一次读都用游标回答，而不是造一个对象，所以导航不分配。

两个方向出自同一套 API：用 `doc`/`view` 读，用 `value` 建，通过它交回的 16 字节 `value_ref` 写。这里没有第二套实现——解析、序列化和可变文档全都是内核自己的代码，接口层在每一轮基准里都拿那个内核来计量。

这份文档里没有一句话需要你凭信心接受。基准、18 个场景对照、1 542 格的方法矩阵、差分模糊器全部在仓库里，每次提交都跑，每一个都能用一条命令复跑。

## 一眼看全

| | |
|---|---|
| 解析 | 相对随仓库的 C 内核为 **0.99×–1.00×**（直接 A/B，没有接口税；六方同轮循环里是 0.89×–1.01×，那一列只能分辨 ±20%）；比易用型 C++ 基线快 **6.2×–27.1×**；相对 SIMD 解析器为 **0.78×–1.19×**——在它扫描器最擅长的那个形状上（`tw_indent`）落后，两个持平，两个领先 |
| 序列化 | 比易用型 C++ 基线快 **2.0×–24.0×**，比手写序列化器快 **1.7×–10.3×**；`dump_view`/`dump_to` 落在内核的 **0.93×–0.98×**，而 `dump()` 只付一次清零（REST +9%） |
| 读路径 | 按构造就是零拷贝：16 字节句柄，不分配、不复制字符串；索引、迭代、路径查找都不物化节点 |
| 默认模式 | `parse(s)` 本来就不复制源文本（`drop`），就是最快那条路；`keep` 用一次拷贝把 `source()` 换回来（REST +7%）；`has_source()` 告诉你现在是哪一种 |
| 写路径 | `创建 → 修改 → dump`，跑在内核自有的可变文档上；标量写是就地写（每次赋值都不落新节点），`push_back`/`emplace_back`/`add` 各一次内核调用，`insert`、`erase`、`clear`、`merge_patch`、`update` 补齐整套动词，结构体一行 `MJS_FIELDS` 双向映射 |
| 易用性 | 18 个场景对着易用型基线逐行比对：**没有一个需要更多代码**，7 个一样长，11 个更短或更严格 |
| 依赖 | 一个头文件加一个随仓库的 C 文件；不用包管理器，不用对内核版本 |
| 体积 | `view` 16 字节、`value_ref` 16 字节、`value` 8 字节（它持有一个文档，不是一棵节点树）、`doc` 56 字节、`path` 32 字节；C++17 及以上；可用 `-fno-exceptions -fno-rtti` 构建 |
| 证据 | **675** 个运行期断言点 + **96** 条编译期断言（`bash dev/assert_count.sh` 可当场复算）；仅一致性运行每次就执行 **5 022 870** 次检查；**1 542** 个方法 × 句柄 × 种类格；10 份基准语料（12.6 MB）+ 14 份真实报文（300 KB、7 519 个节点）+ 125 个模糊输入；三方差分；ASan + TSan + UBSan；32 位；三个编译器；**19** 道门禁 + 一道性能门禁；9 个 CI job |

## 为什么选它

1. **读没有接口税。** `doc::parse` 就是内核调用、跳过 BOM、一个析构——没别的。五份语料、每份 40 轮交替：相对内核 **0.99×–1.00×**。层里没有任何地方把文档走两遍，也没有任何地方按节点分配。
2. **写也没有接口税。** 字节从内核写器直接进入你持有的缓冲：`dump_view`/`dump_to` 是内核的 **0.93×–1.02×**，比易用型基线快 **2.2×–26.9×**。文档侧同样对得上：持句柄的标量写是内核 `set_*` 的 **1.04×**（0.28 ns，同一循环内 A/B 交替测），`push_back(int)` 就是一次内核调用，赋值不分配——早前的实现每次写都造一个新节点，每次长 23 字节。
3. **快的默认就是默认。** `parse(s)` 丢掉源拷贝，所以一个服务写最显然的那行代码就拿到了快路径——而 `has_source()` 报告文本还能不能回放，不用调用方记住自己用的是哪个重载。
4. **零拷贝读是结构决定的，不是一个模式。** `doc` 和 `view` 是 16 字节游标。`d["a"]["b"]`、`find_path("a.b[2]")`、`items()`、`elements()` 以及子树 `dump()` 都不分配；没有"快模式"要记得打开。
5. **写只有一行，没有多余对象。** `value` 持有内核的可变文档（8 字节：一个指针，`nullptr` 就是 null 值），`value_ref` 是进入它的游标——所以 `v["a"]["b"] = 1` 读起来像易用型基线，代价仍是一个节点。
6. **一个头文件，一个钉死的内核。** `minijson.h` 加 `third_party/yyjson/{yyjson.h,yyjson.c}`。不用包管理器，不用对 ABI，不会版本漂移：内核在仓库里，版本不会在你脚下变动。
7. **失败模式是诚实的。** 无异常、无 RTTI，读在 TSan 下线程安全，每一处落后的地方都实测并连原因一起列出来（见 §它在哪里不是最快的）。
8. **后门被围起来了。** 手写热点扫描从 `mjs::detail::raw()` 拿内核指针。它放在 `detail` 里，因为它跟着内核走：公开面上不出现任何内核类型，内核升级永远不会打断你的代码。

## 这个库是什么

三个类型加一个游标，一个头文件，彼此不重叠：

- **`mjs::doc`** 持有解析好的、不可变的文档（56 字节）。默认它**不**保留你的输入副本（`drop`），所以分配次数和裸内核一致；需要 `source()` 时，`keep` 加一次拷贝。它是唯一的持有者。
- **`mjs::view`** 是指向文档的非拥有游标——两个指针，16 字节，可以像迭代器一样复制。`doc::root()` 给你一个；每一步导航再给你一个。
- **`mjs::value`** 持有可变文档，用于你需要构建而不是读取 JSON 的场合（8 字节：一个指向内核可变文档的指针）。`valid()` 回答「我到底有没有一份文档」，所以解析失败不用靠造一个哨兵值来发现。
- **`mjs::value_ref`** 是指向 `value` 的 16 字节可变游标——`operator[]`、`find`、`get`、`find_path` 交回的就是它。通过它写入是就地编辑文档，所以 `v["a"]["b"] = 1` 仍是一行。对它调 `to_value()` 会物化出一棵独立子树。

`doc` 和 `view` 上的导航是零拷贝的：`d["a"]["b"]` 走内核指针、交回游标，从不造中间对象。`value` 不是：它自己拥有字节，复制它就是深拷贝整份文档。

所以「我该拿哪个类型」由结构回答，不靠口味：**用 `view` 读，用 `value`/`value_ref` 改**，只在已经决定要改的那一刻用 `to_value()` 跨过去。

## 为什么这样设计

在 C++ 里拿到一个快的 JSON 库有三条路，前两条各自要你付点东西：

| 做法 | 你得到 | 你要付 |
| --- | --- | --- |
| 只用快的 C 内核 | 内核速度 | 你自己手写 C 风格的遍历；没有现代 API |
| 用一个易用型 C++ 库 | 舒服的 API | 解析慢 6.2×–27.1×、写慢 2.2×–26.9×、每个节点一次分配 |
| 在快内核上做薄层（本库） | 内核速度**和** API | 内核的 0.93×–1.02×；永不超过一次清零 |

第三行就是整个设计：这一层永远不许比一次拷贝更贵，而在它确实要付一次拷贝的地方，API 提供一条不付的路（`source_policy::drop`、`dump_view`、`dump_to`）。

在它之前试过并量过另外两个形状，所以这份文档能把它们的边界当事实写出来，而不是当观点：

- **从零写解析器**在长期攻坚后到达 SIMD 解析器的 0.9×–1.1×，在真正要紧的语料上仍然落后。
- **封装 SIMD 解析器**在解析上能打平，但没有东西可序列化：那个解析器不附带写器，于是写仍然靠手写——而手写的 C++ 序列化比调优过的 C 写器慢 2.8×–10.4×（下文的表就是实测）。

## 命名：动词告诉你代价

一条规则，处处适用：

| 动词 | 含义 | 分配 |
| --- | --- | --- |
| `parse` / `parse_insitu` / `reload` / `reload_insitu` / `adopt` | 构建文档 | 会，一次（输入拷贝是可选项） |
| `operator[]`、`find_path`、`items`、`elements` | 导航 | 不 |
| `is_*` | 问类型 | 不 |
| `as<T>` / `sv` | 读标量 | `sv` 不，`as<std::string>` 会 |
| `dump` | 序列化进一个新的、你拥有的 `std::string` | 会，一次（外加一次拷贝） |
| `dump_view` / `dump_to` | 序列化进复用的或调用方持有的缓冲 | 不 |
| `value_ref` 上的 `operator=` | 就地覆盖本节点 | 不（字符串仍要落进 arena） |
| `push_back` / `emplace_back` / `add` / `insert` | 追加或插入一个节点 | 会，一个节点（对象键要拷贝） |
| `erase` / `clear` / `merge_patch` / `update` | 删除 / 清空 / 合并 | 不 |
| `size`、`empty`、`contains`、`valid`、`has_source` | 问一个问题 | 不 |

不为兼容保留任何别名。每个操作恰好一个名字，而那个名字描述它要付多少代价。

## 四条写路径

序列化是接口层通常丢速度的地方：先编码进临时缓冲，长大，再拷进返回值。这里的四条路径中有三条完全跳过这一段——内核只写一次，直接写进待返回或待复用的缓冲。

| 路径 | 缓冲 | 每次调用分配 | 额外拷贝 | 相对裸内核（REST，ns/op） |
| --- | --- | --- | --- | --- |
| `dump()` | 新的、你拥有的 `std::string` | 1（线程本地暂存被复用） | 1 | 239.7 对 211.2 → +13% |
| `dump_view()` | 线程本地，复用 | 首次调用后 0 | 0 | 206.3 对 211.2 → −2% |
| `dump_to(char*, size_t)` | 你的；`cap >= 输出 + 8 × 嵌套层数 + 16` 才保持一次写 | 0 | 0 | 212.0 对 211.2 → 0% |
| `dump_to(std::string&)` | 你的，复用 | 容量够时为 0 | 1 | 216.0 对 211.2 → +2% |

三条规则让这张表站得住：

- `dump_view()` 返回指向线程本地缓冲的 `std::string_view`，在同一个线程下一次 dump 之前有效。需要更久就复制出去，或者用 `dump_to`。`dump()` 从不交回借来的内存——它总是返回你拥有的字符串。
- 每条路径都接受**任意子树**，不只是根：`d["items"].dump_to(buf, cap)` 对该节点就是一次内核调用。
- `indent` 取 `-1`（紧凑）、`2` 或 `4` 是内核自带的版式。其它非负值仍能工作：内核写紧凑，本库只插空白，因此每个转义、每个数字仍然出自内核（`dev/write_api_test.cpp` 的 N1–N3 把空白去掉后逐字节对内核做断言），但代价是紧凑耗时的 3×–5×。热点路径请用 `-1`、`2` 或 `4`。

预估尺寸有两条路，不是同一个技巧：

- **`doc`/`view`** 从 `max(内核对本篇的读取长度, 本线程同档位上次输出)` 再加 `8 × 64 + 16` 字节起算——内核写器把容器偏移栈放在缓冲末尾，需要 `输出 + 8 × 嵌套层数 + 16`，64 层余量覆盖目前见过的所有报文。常见情况下就是一次内核遍历；没命中只多付一次，因为重试直接跳到安全上界，不再盲目倍增。
- **`value`** 没有源文本可查，所以它从本线程至今产出的最大输出起算，再加同样的固定余量，不够再倍增。

## 写：每个动词，以及它的代价

读侧是薄封装过得轻松的地方。写侧才是它们通常丢速度的地方：先造一份临时值再拷进去，而且每次标量赋值都重建节点——这还会泄漏，因为被换掉的节点再也回不到 arena。这两条在这里都没有了。标量赋值就是内核自己的就地 `set_*`，节点地址不变；`push_back(int)` 和 `emplace_back()` 各是一次内核调用；整套编辑动词就是内核自己的动词。

每次迭代一个动作，本机（2 核），三轮取中位数、每轮内五回合取最小值：

| 动作 | minijson | 裸内核 | 相对内核 | 相对易用型基线 |
| --- | --- | --- | --- | --- |
| 持句柄就地覆盖一个标量 | 0.27 ns | 0.28 ns | **1.04×** | 比它的 28.8 ns 快 107× |
| `v["k"] = 1`，每次都查键 | 9.71 ns | 7.55 ns | 慢 1.29× | 比它的 28.8 ns 快 3.0× |
| 建 1 000 整数的数组，持句柄 | 1.85 ns/元素 | 1.84 ns/元素 | **1.01×** | 比它的 41.2 µs 快 22.2× |
| 建 1 000 整数的数组，每次 `v["a"].push_back(i)` | 3.12 ns/元素 | — | — | — |
| 用 `add` 建 100 键对象 | 6.20 ns/键 | 5.63 ns/键 | 慢 1.10× | 比它的 74.7 ns 快 12.0× |
| 用 `operator[]` 建 100 键对象 | 152 ns/键 | — | — | 比它的 74.7 ns 慢 2.0× |
| 结构体 → 对象，一行 `MJS_FIELDS` | 125.5 ns | 67.6 ns（同一序列手写） | 慢 1.86× | 比它手写六个字段的 820 ns **快 6.5×** |

从这张表里要读出来的三件事：

- **持句柄的写就是内核自己的成本，测法是同一循环内 A/B 交替。** 0.27 ns 对 0.28 ns 就是整个动作，所以接口税在这里会表现为整整一纳秒，不会表现为噪声；这点差距是测量本身的精度。
- **循环里写 `v["a"].push_back(i)` 每次都会重新查 `"a"`。** 这就是 3.12 对 1.85：1.7 倍代价，全是键扫描，没有一分是层。规则和读侧是同一条——把句柄拿在手上。
- **`add()` 是内核的 1.10×，而这已经是诚实的地板。** 内核的 `obj_add_int` 只把键指针存进去、不拷贝，所以它只在"键活得比文档久"时才安全；`add()` 接受临时的 `std::string` 键，因此必须拷贝。这个拷贝就是把生命周期规则挡在 API 之外的价格。至于 100 键对象上的 `operator[]` 是 152 ns/键：内核对象是链表，`add()` 是 O(1) 追加，`[]` 必须扫。**结构体映射那一行是唯一"手写同一内核序列更便宜"的地方，但那和真正要赢的那场比赛不是同一场。** 反射走一次通用访问器、每字段过一次 `value_ref` 句柄，代价是手写六次 `strncpy`+`insert` 的 1.86×（125.5 ns 对 67.6 ns）——摊到每字段约 9 ns。对上易用型基线的排序则完全反过来：nlohmann 手写六次赋值要 820 ns，所以一行 `MJS_FIELDS` 比手写字段**快 6.5×**。本表早先那一版写的是 1 010 ns、"慢 1.2×"：那次测的是把同一个长期文档反复覆盖 20 万次，量到的全是内核只增不减的池（裸内核同形状 0.85 µs/op，是这里"每轮新文档"的五倍），跟层没有关系。现在这一行两侧都是每轮新建文档、新建对象，并且都含同样的读回。

动词全表。它们都同时存在于 `value` 和 `value_ref` 上，名字与含义完全一致：

| 动词 | 做什么 | 说明 |
| --- | --- | --- |
| `v["k"] = x` / `v[i] = x` | 找到或补出节点，然后就地覆盖 | 节点地址永不改变 |
| `push_back(x)` | 往数组追加一个值，并把刚落下的那个节点交回来 | 标量、字符串、`value`、`value_ref`、容器、结构体；返回的句柄就是数组里的那个元素 |
| `emplace_back()` | 追加一个空节点并把句柄交回来 | `v.emplace_back()["id"] = 1` |
| `add(key, x)` | 追加一个对象成员，不查重 | 每键 O(1) |
| `insert(i, x)` | 在下标处插入；越过末尾即追加 | 末尾 O(1) |
| `erase(key)` / `erase(i)` | 删掉一个成员 / 一个元素 | 返回它原本是否存在 |
| `clear()` | 清空本节点承载的容器 | 标量不动 |
| `merge_patch(other)` | RFC 7396：对象合并，`null` 删键，其它类型整体替换 | 就是标准的 PATCH 语义 |
| `update(other)` | 浅层成员并入 | 等价于逐成员一次 `operator[]` |

结构体与容器各用一行就能双向映射。`struct Person { std::string name; int age; MJS_FIELDS(name, age) };` 给你 `mjs::value v(person);`、`v["p"] = person;` 和 `Person back = v["p"].as<Person>();`。JSON 里缺的字段保留你在结构体里写的默认值；它不认识的字段被忽略。`std::vector<T>`、`std::map<K, V>`、嵌套结构体和 `std::vector<结构体>` 都走同样这两个函数。带 `MJS_FIELDS` 的结构体必须定义在命名空间作用域：宏生成的是一个成员模板，而局部类不许有成员模板。

## 性能：六个库，一个进程

下面所有数字来自同一个二进制、同一个进程、同一台机器。这台机器 2 核，跨进程波动有 ±20%–40%，所以单进程比对是唯一诚实的比法。

- 语料：`twitter` 0.43 MB、`tw_indent` 1.40 MB、`nums` 2.31 MB、`s32` 0.96 MB、`esc` 3.19 MB。
- `minijson view` 是本库的读路径在默认模式（`source_policy::drop`）下的表现——服务不提要求就拿到的那个。`minijson value` 是自有的可变文档（内核读 + 一次整块拷进可变 arena）。
- 六个对照配置编进同一进程：SIMD 解析器、易用型 C++ 基线、直接驱动的随仓库 C 内核、RapidJSON，以及在 SIMD 解析器 DOM 上写的手写序列化器（那个解析器不附带写器，所以这是该设计唯一能拿出的序列化器）。RapidJSON 是纯头文件，从 `RAPIDJSON_INC` 取；没配它时该列打 `—`，绝不打 `0.0000`。
- 时间单位 ms，**三轮独立运行取中位数，每格是那一轮里五个 60 轮回合的最小值**；每轮让所有参测方逐轮交替、正逆序各一遍（见 §这些数字是怎么产生的）。
- `vs nlohmann` / `vs simdjson` / `vs kernel` 是 `view` 相对该列的加速倍数：大于 1.0 表示本库更快。`kernel` 列就是随仓库的内核本身，所以它的倍数衡量的是接口税，不是竞品。

### 解析（ms，越低越好）

| 语料 | minijson `view` | minijson `value` | simdjson | nlohmann | yyjson | RapidJSON | 对 nlohmann | 对 simdjson | 对内核 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2063** | 0.3322 | 0.2032 | 4.4731 | 0.2073 | 0.7761 | 21.68× | 0.98× | 1.00× |
| tw_indent (1.40 MB) | **0.4058** | 0.5342 | 0.3146 | 7.5820 | 0.4060 | 1.2052 | 18.68× | 0.78× | 1.00× |
| nums (2.31 MB) | **1.6467** | 3.0855 | 1.8090 | 30.7771 | 1.4597 | 4.8449 | 18.69× | 1.10× | 0.89× |
| s32 (0.96 MB) | **0.2552** | 0.3819 | 0.2504 | 6.9160 | 0.2558 | 1.2859 | 27.10× | 0.98× | 1.00× |
| esc (3.19 MB) | **2.8914** | 3.1507 | 3.4392 | 17.9485 | 2.9083 | 3.2633 | 6.21× | 1.19× | 1.01× |

这张表怎么读：解析比易用型 C++ 基线快 **6.2×–27.1×**；相对随仓库内核，在这个六方同轮循环里量到 **0.89×–1.01×** —— 但对同样五份语料做一次独立的 `view` vs 内核 A/B，拿到的是 **0.990×–1.003×**（见 §这些数字是怎么产生的），所以按"接口层在读路径上不花钱"读，把内核列里 `nums` 那一格（0.89×）读成这个循环自己的分配器状态，而不是层的成本。相对 SIMD 解析器在 **0.78×–1.19×** 之间：那个解析器的两趟扫描在它被造出来的那个形状上取胜（`tw_indent` 0.78×），内核读器在 `twitter`、`s32` 上持平（0.98×），在 `nums`、`esc` 上领先（1.10×、1.19×）。这是内核层面的差别，不是层的成本——直接调内核时同样的数字也在。RapidJSON 的 DOM 解析器在这里比 `view` **慢 1.1×–5.0×**（`twitter` 上 0.78 ms 对 0.21 ms）。`minijson value` 为它构建的可变文档付费：是读路径的 **1.09×–1.87×**。

### 解析 + 完整遍历（ms）

| 语料 | minijson `view` | minijson `value` | simdjson | nlohmann | yyjson | RapidJSON | 对 nlohmann | 对 simdjson | 对内核 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2892** | 0.6073 | 0.3048 | 4.5197 | 0.2704 | 0.8336 | 15.63× | 1.05× | 0.93× |
| tw_indent (1.40 MB) | **0.4880** | 0.8121 | 0.4164 | 7.5522 | 0.4688 | 1.2715 | 15.48× | 0.85× | 0.96× |
| nums (2.31 MB) | **2.4022** | 5.8140 | 2.5700 | 31.2155 | 2.2024 | 5.3751 | 12.99× | 1.07× | 0.92× |
| s32 (0.96 MB) | **0.3288** | 0.4494 | 0.3246 | 6.7470 | 0.3165 | 1.3331 | 20.52× | 0.99× | 0.96× |
| esc (3.19 MB) | **3.0370** | 3.2592 | 3.5541 | 16.7525 | 3.0188 | 3.3524 | 5.52× | 1.17× | 0.99× |

遍历在解析之上加 **5%–46%**，并且不分配：没有节点对象、没有字符串、没有 vector。遍历一个 `view` 就是顺内核自己的数组走指针。在 `nums`（2.31 MB 的 double 数组）上走查是这一行里贵的那部分——这也正是 `value` 列在那里看起来相对便宜的原因：它在构建时就把这次走查付掉了。

### 序列化，紧凑（ms，越低越好）

| 语料 | minijson `view` | minijson `value` | 手写 / simdjson | nlohmann | yyjson | RapidJSON | 对 nlohmann | 对 simdjson | 对内核 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.1353** | 0.1673 | 0.6686 | 1.2828 | 0.1297 | 0.6802 | 9.48× | 4.94× | 0.96× |
| tw_indent (1.40 MB) | **0.1508** | 0.1677 | 0.6692 | 1.2866 | 0.1335 | 0.6828 | 8.53× | 4.44× | 0.89× |
| nums (2.31 MB) | **1.0604** | 1.2569 | 4.3416 | 6.6855 | 1.0268 | 4.7982 | 6.30× | 4.09× | 0.97× |
| s32 (0.96 MB) | **0.0980** | 0.1522 | 1.0069 | 2.3481 | 0.0997 | 0.7603 | 23.96× | 10.27× | 1.02× |
| esc (3.19 MB) | **2.6235** | 2.2581 | 4.4079 | 5.3842 | 2.7306 | 5.8904 | 2.05× | 1.68× | 1.04× |

### 序列化，缩进 2（ms）

| 语料 | minijson `view` | minijson `value` | 手写 / simdjson | nlohmann | yyjson | RapidJSON | 对 nlohmann | 对 simdjson | 对内核 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| twitter (0.43 MB) | **0.2252** | 0.2544 | 0.9892 | 1.5388 | 0.2141 | 0.9091 | 6.83× | 4.39× | 0.95× |
| tw_indent (1.40 MB) | **0.2357** | 0.2525 | 0.9642 | 1.5408 | 0.2168 | 0.9295 | 6.54× | 4.09× | 0.92× |
| nums (2.31 MB) | **1.5747** | 1.6924 | 6.3806 | 9.0061 | 1.4939 | 6.3915 | 5.72× | 4.05× | 0.95× |
| s32 (0.96 MB) | **0.1578** | 0.2058 | 1.1831 | 2.6214 | 0.1238 | 0.8197 | 16.61× | 7.50× | 0.78× |
| esc (3.19 MB) | **2.9901** | 2.8040 | 4.6294 | 5.8085 | 3.0087 | 5.8982 | 1.94× | 1.55× | 1.01× |

写才是接口层挣到自己那份工钱的地方：比易用型 C++ 基线快 **2.0×–24.0×**、比手写序列化器快 **1.7×–10.3×**，因为字节出自一个正是为此调优过的 C 写器。相对随仓库内核，紧凑路径落在 **0.89×–1.04×**、缩进 2 路径落在 **0.78×–1.01×**。RapidJSON 的写器比 `view` **慢 2.2×–7.8×**（紧凑：`s32` 上 0.76 ms 对 0.098 ms；缩进 2 的比例同量级）。剩下的不是一次拷贝，而是一次清零：这一列是 `dump()`，它必须交回一份自持的 `std::string`，而 C++17 的 `resize()` 要在内核写之前把每个字节先初始化一遍。`dump_view()` 和 `dump_to()` 交给内核的是已经定好长度的缓冲，不付这一笔（见 REST 表：内核的 0.93×–0.98×）。

每一行都带同轮字节校验：紧凑、缩进 2、`value` 写器与内核自己的写器在每份语料上逐字节比对，解析出的文档也与内核的逐节点比对。校验说 `yes`，数字才打印。

### 单请求场景：一个 656 字节的响应体

吞吐表藏住了服务真正付的东西：一个不随文档变小的每文档固定成本。这里测的是一个类订单的响应体——嵌套对象、四元素对象数组、UTF-8 字符串、整数、布尔——每轮 200 000 次，五次运行取中位数。

| 操作 | ns/op | 对裸内核 |
| --- | --- | --- |
| `yyjson_read` + free（内核） | 346.5 | 基线 |
| `mjs::doc::parse`（默认，`drop`） | **348.2** | +1% |
| `mjs::doc::parse`（`keep`，可选） | 369.0 | +7% |
| `mjs::doc::parse_insitu`（计时含交接用的 `std::string`） | 368.0 | +6% |
| `yyjson_val_write` + free（内核） | 220.7 | 基线 |
| `yyjson_val_write_buf`（内核，调用方缓冲） | 211.2 | −4% |
| `mjs::doc::dump_to(char*)` | **212.0** | −4% |
| `mjs::doc::dump_view()` | 206.3 | −7% |
| `mjs::doc::dump_to(std::string&)` | 216.0 | −2% |
| `mjs::doc::dump()` | 239.7 | +9% |
| 子树 `dump()`（那个 `items` 数组） | 133.4 | — |
| 子树 `dump_to(char*)` | 100.9 | — |

默认解析加 `dump_to(char*)` 的往返是**进 348 ns、出 212 ns**，而手工调内核是进 347 ns、出 221 ns。于是一个不做别事的单核每秒能跑约 **180 万**次往返；这一层在小文档上每边只值几 ns，在大文档上成本保持平坦，因为层里没有任何东西随节点数增长。

### 这些数字是怎么产生的

基准（`dev/bench.sh`、`dev/bench_rest.cpp`）是仓库的一部分，它方法上有两个细节关系到怎么读这些表：

- **所有参测方在同一轮里交替计时，而且轮次正逆序交替。** 一次只给一个库计时，会让先跑的那一列把分配器加热到适合它的状态，接着同一段代码再测时就是冷的：在 `nums` 上这曾造出"这个 C++ 封装比它封装的内核解析快 29%"，那是不可能的。两个方向都交替就消除了它。另做独立验证：两方对抗（`view` 对它封装的那次内核调用，40 轮交替，各自取最小）在五份语料上给出 **0.990×–1.003×**。六方挤在同一个循环里仍有残留——`nums` 的内核列报 0.89×，而两方对抗报 1.000×——所以那一列按 ±10%–20% 读，接口税一律引两方对抗的数字。
- **每个格是三轮完整运行的中位数，而每轮本身是五个回合的最小值**，因为这台机器上单次运行逐格能移动 20%。所以六方循环里的 `vs kernel` 列就是诚实的分辨率极限：把 0.89×–1.01× 读成"相同"（真正定论的是上面那个两方对抗），把 0.78× 那一格读成"这一列在 2 核机器上分辨不到 ±10%–20% 以下"的噪声地板产物。
- **写侧单独量**（`dev/bench_write.cpp`，同样由 `dev/bench.sh` 驱动）：它回答的是"一次赋值、一次 `push_back`、建一个新键各要多少 ns"，而不是"每秒多少 MB" —— 这两个问题的分母不同，混在一张表里会误读。`dev/perf_gate.sh` 把这些比值变成一道进 CI 的通过/失败门禁。

## 它在哪里不是最快的

下面每一条都实测过，每一条都有已知原因：

1. **解析是 SIMD 解析器的 0.78×–1.19×——一份语料落后，两份持平，两份领先。** 它的两趟扫描在形状合适时取胜：空白密集的 `tw_indent`（0.78×）。`twitter` 与 `s32` 落在 0.98×，即持平；内核读器在 `nums`（1.10×）与 `esc`（1.19×）上领先。内核层面的差别，不是层的成本：直接调内核时同样的数字也在。
2. **`dump()` 在紧凑输出上是内核的 0.89×–1.04×，在缩进 2 上是 0.78×–1.01×，最差那一格（`s32` 缩进 2）落后 22%。** 返回 `std::string` 意味着它的字节要先被 `resize()` 清零，再由内核覆盖写——就是一次与输出等长的 memset。`dump_view()` 和 `dump_to()` 交给内核的缓冲已经定好长度，因此落在内核的 0.93×–0.98×。
3. **自有文档是读路径的 1.09×–1.87×。** `value::parse` 跑内核读器，再让内核把它的文档整块拷成一份可变的——不是二次解析、不是输入拷贝，但可变文档是个 arena：`erase` 后不还给分配器，索引数组是 O(i)。宽对象要用 `add()` 建（每键 O(1)），不要用要扫一遍的 `operator[]`。
4. **只有 `-1`、`2`、`4` 是内核自带的版式。** 其它非负 `indent` 是"内核紧凑输出 + 插入空白"：每个转义、每个数字仍出自内核，门禁靠把空白去掉再比字节来断言这一点；但这一趟要花紧凑耗时的 3×–5×。
5. **对象上的 `operator[]` 是一次内核键扫描。** 一次查找便宜；循环里反复用同一个键索引一个宽对象就是每次 O(n)。把那个 `view`（或 `value_ref`）拿住一次，别反复找。
6. **有一条路径受限于 C++ 栈，不是内核。** `to_value()` 逐节点递归转换（8 MB 栈容得下 20 000 层）。解析进 `doc`、以及 `value::parse` 背后的内核整块拷贝都不受这个限制：200 000 层解析没问题。对不可信输入，先调 `mjs::nesting_depth(s)`——一趟扫，字符串内的括号不算。
7. **超出 64 位范围的整数会退化成 double。** 内核选择降级而不是拒绝；要在整棵树扫描时检测它，代价超过它值。`1e400` 仍然被拒绝。
8. **`add()` 要拷贝对象键，`operator[]` 要扫描键，`MJS_FIELDS` 要付访问器税。** `add` 每键是内核的 1.10×，因为内核的 `obj_add_*` 只借用你的键指针，而 `add()` 接受临时键；100 键对象上的 `operator[]` 是 152 ns/键，因为内核对象是链表；结构体映射是手写同一内核序列的 1.86×（六字段摊到每字段约 9 ns），因为每字段都要过访问器和一次 `value_ref`。三条都在 §写 里实测过：前两条的替代写法是持句柄与 `add`，第三条是把字段手写出来——但结构体这条路依然比手写 nlohmann 快 6.5×。

## 每个调用都落在内核上

薄封装这话要能兑现，就得指得出内核调用。这是审计——每一个公开入口，以及它最终落到哪个 `yyjson` 调用上。这是全表，不是抽样：

| 公开面 | 最终落在 |
| --- | --- |
| `doc::parse`（所有重载）、`doc::parse_insitu`、`doc::reload` | `yyjson_read_opts`——`parse_insitu` 带 `YYJSON_READ_INSITU`，`comments::allow` 带 `YYJSON_READ_ALLOW_COMMENTS`；`source_policy::keep` 另存一份本地输入副本，供 `source()` 回放 |
| `is_null` … `is_object`、`is_structured`、`type()` | `yyjson_is_null/_bool/_int/_uint/_real/_str/_arr/_obj`、`yyjson_get_type` |
| `as<T>()`、`operator T()`、`sv()` | `yyjson_get_bool`、`yyjson_get_sint`、`yyjson_get_uint`、`yyjson_get_real`、`yyjson_get_str`、`yyjson_get_len` |
| `operator[](std::string_view)`、`get(key, ec)`、`contains(key)` | `yyjson_obj_getn` |
| `operator[](size_t)` | `yyjson_arr_get` |
| `size()`、`empty()`、`begin()` / `end()` | `yyjson_obj_size`、`yyjson_arr_size`、`yyjson_obj_iter_init/_next`、`yyjson_arr_iter_init/_next` |
| 编译好的路径（`mjs::path p("a.b[2].c")`，然后 `d[p]`） | 每段一次 `yyjson_obj_getn` / `yyjson_arr_get`，没有别的 |
| `doc` / `view` 上的 `dump(indent)`、`dump_view(indent)`、`dump_to(char*, cap)`、`dump_to(std::string&)` | `yyjson_val_write_opts`、`yyjson_val_write_buf` |
| `value` / `value_ref` 上的同四个 | `yyjson_mut_val_write_opts`、`yyjson_mut_val_write_buf` |
| `value::parse`、`doc::to_value()`、`value` 拷贝构造 | `yyjson_read_opts` + `yyjson_doc_mut_copy` / `yyjson_mut_doc_mut_copy`——一次内核整块拷贝，不是二次解析 |
| 句柄上的 `= nullptr`、`= true`、`= 1`、`= 1.5`、`= "s"` | `yyjson_mut_set_null`、`_bool`、`_sint`、`_uint`、`_real`、`_strncpy` |
| `push_back`、`emplace_back`、`add(key, x)`、`insert(i, x)` | `yyjson_mut_arr_add_int/_uint/_real/_bool/_strcpy`、`yyjson_mut_null`、`yyjson_mut_obj_insert`、`yyjson_mut_arr_insert`（`add` 用 `yyjson_mut_strncpy` 拷键） |
| `erase(key)`、`erase(index)` | `yyjson_mut_obj_remove_keyn`、`yyjson_mut_arr_remove` |
| `mjs::nesting_depth(s)` | 本地扫描——内核会先拒绝过深的文档，它没法在读取前回答这个问题 |

有四块逻辑是本地实现的，而它们都不在字节路径上：

1. **路径编译器。** 内核没有路径 API，所以路径只切一次段；之后每次访问仍是一次朴素查找会做的 `yyjson_obj_getn` / `yyjson_arr_get`，没有节点被走两遍。
2. **`MJS_FIELDS` 反射。** 它展开成上表里那些写调用的固定序列——没有运行期 schema，没有临时对象。
3. **非标准缩进。** 内核写紧凑、本库插空白；每个转义、每个数字仍然出自内核，由 `dev/write_api_test.cpp` 的 N1–N3 逐字节断言。
4. **迭代器与适配器。** 它们持有一个 `yyjson_obj_iter` / `yyjson_arr_iter` 并推进它；不增加任何按节点计的状态。

于是每条热点路径只有一处"像层"的差别：`doc::parse` 就是 `yyjson_read_opts` 加一次 BOM 跳过和一个析构；序列化请 `yyjson_val_write_buf` 直接写进你的缓冲，层只负责算容量提示。表里哪一格不是 1.00×，那是内核自身的摆动，或者 `dump()` 的那一次 `resize()` 清零——不是多走一遍树。


## 构建可变文档

如果你需要改 JSON 而不是读，`mjs::value` 持有可变文档，`value_ref` 是你写入用的游标。它的成本就是 arena 文档的成本：

| 语料 | `value` 解析 | `value` dump 紧凑 | `value` dump 缩进 2 |
| --- | --- | --- | --- |
| twitter | 0.3303 | 0.1647 | 0.3077 |
| tw_indent | 0.5401 | 0.1641 | 0.3071 |
| nums | 2.8307 | 1.3173 | 1.7579 |
| s32 | 0.3817 | 0.1527 | 0.1911 |
| esc | 3.1779 | 2.3121 | 3.1666 |

经验法则：**用 `doc`/`view` 读，用 `value` 建，只在边界处用 `to_value()` 转换。** 一个 `view` 或 `value_ref` 是 16 字节、复制不要钱；一个 `value` 持有整份文档，复制它就是深拷贝。


```cpp
mjs::value v;                                    // 持有一份可变文档（8 字节）
v["id"] = 42;                                     // 就地覆盖，一次内核调用
v["tags"].push_back("fast");                      // 标量重载，不造临时值
mjs::value_ref item = v["items"].emplace_back();  // 追加一个空节点，把句柄交回来
item["sku"] = "SKU-001";
v.add("created_at", "2027-01-01");                 // O(1) 追加，不查重
v["items"][0]["qty"] = 2;                          // 每处修改仍是一行
v.merge_patch(patch);                              // RFC 7396，给 PATCH 端点用
for (auto& kv : v.items()) kv.second = nullptr;    // 按引用遍历，就地改
Person p{"alice", 31};                             // 结构体与 JSON 各一行
v["user"] = p;
Person back = v["user"].as<Person>();
std::string out = v.dump();                        // 或 dump_to(buf) 零分配
```
## 易用性：同样六个任务，两个库，逐行比

要检验的不是"minijson 更好看"，而是"minijson 处处至少一样短，在要紧的地方更短或更严格"。所以下面是人写得最多的六个任务，每个写两遍，给出行数与结论。每一段的两侧都被文档门禁编译过（见 §生产就绪）——它们不会腐烂。

**S1. 解析响应体、读嵌套字符串、取默认值、查键。**

```cpp
// nlohmann
auto j = nlohmann::json::parse(body);
std::string name = j["user"]["name"].get<std::string>();
int64_t count = j["items"].size();
std::string next = j.value("next", "");

// minijson
auto d = mjs::doc::parse(body);                     // default: no source copy
std::string_view name = d["user"]["name"].sv();     // no allocation
int64_t count = d["items"].size();
std::string_view next = d["next"].sv("");           // the default rides on the getter
```

结论：**一样长（4 对 4）**。差别不在敲键数：minijson 这一版给 `name` 和 `next` 都不分配，而且它的 `parse` 没有复制 `body`。

**S2. 不拷贝地读字符串，并判断类型。**

```cpp
// nlohmann
bool is_num = j["n"].is_number_integer();
const std::string& s = j["s"].get_ref<const std::string&>();

// minijson
bool is_num = d["n"].is_int();
std::string_view s = d["s"].sv();
```

结论：**两行都是 minijson 胜。** `is_int` 去掉了 `number_` 前缀；`sv()` 是真借用（`string_view`），而 `get_ref<const std::string&>` 只是省掉一次拷贝，而且为这一点还得写一个模板实例化。

**S3. 沿路径读，不用异常报失败。**

```cpp
// nlohmann
auto j = nlohmann::json::parse(body, nullptr, false);
if (j.is_discarded()) return bad_request();
double price = j.at("order").at("items").at(2).at("price").get<double>();

// minijson
mjs::err ec{};
auto d = mjs::doc::parse(body, ec);
if (ec != mjs::err::ok) return bad_request(mjs::err_name(ec));
double price = d.find_path("order.items[2].price").as<double>(-1.0);
```

结论：**minijson 胜。** 行数相同，但基线要先靠一个哨兵（`is_discarded`）才能报失败，接着又换成抛异常的 `at()` 读缺失成员——四行里两种错误风格。minijson 只有一种：解析给错误码，读给默认值。

**S4. 遍历对象与数组。**

```cpp
// nlohmann
for (auto& kv : j["tags"].items()) { (void)kv.key(); (void)kv.value(); }
int64_t sum = 0;
for (auto& v : j["nums"]) sum += v.get<int64_t>();

// minijson
for (auto kv : d["tags"].items()) { (void)kv.first; (void)kv.second; }
int64_t sum = 0;
for (auto e : d["nums"].elements()) sum += e.as<int64_t>(0);
```

结论：**一样长（3 对 3）**。minijson 更严格：数组是 `elements()`、对象是 `items()`，所以 `for (auto v : x)` 不会在你本意是键的时候悄悄遍历成对象的值。基线的范围 for 遍历对象给的是值，这是很常见的误解来源。

**S5. 构建文档，不分配地写出。**

```cpp
// nlohmann
nlohmann::json j;
j["id"] = 7;
j["tags"] = {"a", "b"};
std::string out = j.dump(2);

// minijson
mjs::value v;
v["id"] = 7;
v["tags"] = mjs::value{"a", "b"};
static thread_local std::string out;
v.dump_to(out, 2);
```

结论：**一样长（4 对 4），minijson 赢在成本。** 构建部分两者写法一致。写出部分不同：基线每次调用都新分配一个 `std::string`（按表慢 2.2×–26.9×），而 `dump_to` 复用缓冲、预热之后不再分配。

**S6. 就地修改文档。**

```cpp
// nlohmann
auto j = nlohmann::json::parse(body);
j["counter"] = j["counter"].get<int64_t>() + 1;
j.erase("tmp");

// minijson
mjs::value m = mjs::value::parse(body);
m["counter"] = m["counter"].as<int64_t>(0) + 1;
m.erase("tmp");
```

结论：**形状与行数都相同（3 对 3）**，包括 `m["x"] = std::string("s")` 也没有歧义——因为 `value_ref` 有一个显式的 `std::string` 重载，而不是依赖两次隐式转换。

这六段覆盖下面 18 行里的 14 行。另外四行——insitu 解析、`contains`、读时键缺失、头文件数量——都是单次调用的差别，不需要代码块。完整矩阵如下，包括基线确实更省事的那几行：

| 场景 | nlohmann | minijson | 结论 |
| --- | --- | --- | --- |
| 解析一个字符串 | `auto j = json::parse(s);` | `auto d = mjs::doc::parse(s);` | 一样 |
| 带错误码解析 | `json::parse(s, nullptr, false)` + `is_discarded()` | `mjs::doc::parse(s, ec)` + `ec == mjs::err::ok` | minijson：一个枚举，没有 discarded 哨兵 |
| 解析但不留源文本 | —（总是拷贝） | `mjs::doc::parse(s)`——默认就丢掉；`keep` 是可选项 | minijson：快的选择就是默认，且 `has_source()` 会报告 |
| 解析一个你已经拥有的请求体 | — | `mjs::doc::parse_insitu(std::move(body))` | minijson：输入的第二次拷贝也不做 |
| 读嵌套字符串 | `j["a"]["b"].get<std::string>()` | `d["a"]["b"].as<std::string>()` | 一样 |
| 不拷贝地读字符串 | `j["a"]["b"].get_ref<const std::string&>()` | `d["a"]["b"].sv()` | minijson：更短，而且真零拷贝 |
| 带默认值读 | `j.value("k", 0)` | `d["k"].as<int64_t>(0)` | minijson：默认值搭在取值器上，不用另一个 `value()` 动词 |
| 检查键 | `j.contains("k")` | `d.contains("k")` | 一样 |
| 判断类型 | `j.is_number_integer()` | `d.is_int()` | minijson：没有 `number_` 前缀 |
| 走一条路径 | `j["a"]["b"]["c"]` | `d["a"]["b"]["c"]` 或 `d.find_path("a.b.c")` | minijson：字符串形式一次调用 |
| 遍历对象 | `for (auto& [k, v] : j.items())` | `for (auto kv : d.items())` | 一样 |
| 遍历数组 | `for (auto& v : j)` | `for (auto v : d.elements())` | minijson：数组和对象不是同一件事 |
| 序列化 | `j.dump()` / `j.dump(2)` | `d.dump()` / `d.dump(2)` | 一样 |
| 不分配地序列化 | — | `d.dump_to(buf, cap)` / `d.dump_view()` | minijson：基线没有的两条路 |
| 构建 JSON | `json j; j["a"] = 1;` | `mjs::value v; v["a"] = 1;` | 一样 |
| 读时键缺失 | 插入 `null`；`at()` 抛异常 | 读侧返回无效 `view`，不插入任何东西 | minijson：读不可能改文档 |
| 错误报告 | `at`/`get` 抛异常 | `get(key, ec)` 返回错误码；`as<T>(def)` 返回默认值 | minijson：`-fno-exceptions` 下可用 |
| 头文件数量 | 一个合并头，或很多头 | `minijson.h` + 一个 C 文件 | 一样 |

统计：**7 个一样长、11 个更短或更严格、0 个需要更多代码。** 基线确实更趁手的地方，这份文档直说而不是装作没有：`j.value("k", 0)` 一次调用就够，而 minijson 的 `as<int64_t>(0)` 要把类型写出来；`j["a"]["b"]["c"]` 能链式写得和 `d["a"]["b"]["c"]` 一样，但 nlohmann 的 `operator[]` 在非 const 对象上还会插入，而 minijson 在读路径上刻意不插入。

## 它刻意不做什么

- **`view` 上不做 `operator[]` 插入。** 按构造就是只读的；插入是 `value` 的操作。把两者合成一个类型，就是你得到"为什么我的读会分配"的方式。
- **不做隐式转换。** `as<T>(def)` 是显式的、自带默认值；没有任何东西背着你转成 `std::string`，而 `as<std::string_view>` 是一个编译错误，它指向 `sv()`。
- **不搞 JSON5，默认不容注释。** 注释默认关：要开就显式写 `mjs::parse_opts{source_policy::drop, comments::allow}`，`doc::parse` 与 `value::parse` 都收同一个形状。允许注释是一次看得见的参数，不是全局开关。
- **没有流式解析器。** 这是一个 DOM 库。需要 SAX 就直接用内核——它就在 `third_party/` 里。
- **没有兼容别名。** 名字在对之前允许改；留着旧名就废了上面那条命名规则。
- **没有隐藏拷贝。** `doc` 从不复制你的输入，除非你要了 `keep`（默认不要）；除 `dump()` 之外，写路径从不绕经中间缓冲。
- **`dump()` 从不交回借来的内存。** `dump()` 总是返回你拥有的 `std::string`，所以它能活过下一次 dump。零分配的输出去用 `dump_view()`（线程本地，会被该线程下一次 dump 作废）或 `dump_to(...)`；`dump()` 永远不会被悄悄改成交回借来的内存。

## 一个动词，四种受体

`doc`、`view`、`value`、`value_ref` 在有意义之处共享同一套词汇，于是你不必记住手里拿的是哪个类型。

| 操作 | doc | view | value | value_ref |
| --- | --- | --- | --- | --- |
| `operator[]` | 有（缺键 → 无效 view） | 有（相同） | 有（插入一个 null） | 有（相同） |
| `find` | —（用 `operator[]`） | —（用 `operator[]`） | 有 | 有 |
| `find_path` | 有 | 有 | 有 | 有 |
| `get(key, ec)` / `get_path(p, ec)` | 有 | 有 | 有 | 有 |
| `contains` | 有 | 有 | 有 | 有 |
| `size` / `empty` | 有 | 有 | 有 | 有 |
| `items` / `elements` | 有 | 有 | 有 | 有 |
| `is_*` / `as<T>` / `sv` | 有 | 有 | 有 | 有 |
| `type()` | 有 | 有 | 有 | 有 |
| `dump` / `dump(2)` | 有 | 有 | 有 | 有 |
| `dump_view` / `dump_to(char*, cap)` | 有 | 有 | 有 | 有 |
| `dump_to(std::string&)` | 有 | 有 | 有 | 有 |
| `dump_to(std::ostream&)` | 有 | 有 | 有 | 有 |
| `valid` | 有（文档） | 有（节点） | 有（有文档，或没有） | 有（节点） |
| `operator bool` | 有 | 有 | 有 | 有 |
| `source` / `has_source` | 有 | —（去问 `doc`） | — | — |
| `to_value` | 有 | 有 | 有 | 有 |
| 修改 | — | — | 有 | 有 |

`doc` 那一列是**生成式词汇**：`doc` 上每个读成员都是 `root()` 转发，故意保留，好让 `doc` 与 `view` 读起来一样，并由门禁盯着两边不许漂移。某行空白处表示该操作不存在，而不是存在但在运行时失败；这张表现在已经没有空白。`dump_to(char*, cap)` 有一点要注意：写的时候内核把你的缓冲**末尾**当作容器偏移栈，所以想保持一次写就要 `cap >= 输出 + 8 × 嵌套层数 + 16`。只按输出长度给容量，调用照样返回正确字节，但要付第二遍（样例里约 120 ns 对 79 ns）；`dump_to(std::string&)` 没有这条规则，因为字符串会自己长。

四条规则让它成为一一对应，而不只是"看起来像"：

- **标量读取的公开名只有 `as<T>(def)`。** `i64`/`u64`/`dbl`/`bl` 在每个接收者上都是私有的分支实现，共享同一套契约：`bool` 只从 bool 节点来、整数越界回你给的默认值而不回绕、`as<std::string>` 物化而 `sv()` 借用。门禁按九个节点种类把只读层与可写层逐格比对。
- **const 接收者只给只读句柄。** `const value& j; j["a"] = 1;` 是编译期错误，因为 const 下标返回 `const value_ref`；用它读则一切照旧。共用一个类型，两层各留一个名字，而不是再加一个"只读的可写节点"。
- **`to_value()` 有右值形态。** `std::move(v).to_value()` 移动 arena 而不是深拷贝；左值形态仍是零成本的 `const value&`。
- **诊断形态收结构体，只有最简那一格给简写。** 单开关调用有 `doc::parse(s, sp)`；凡是问 `err` 或 `bad_pos` 的一律传 `parse_opts`，于是"诊断 × 开关"不会按组合长出一串重载。`value` 收 `comments`（它的树没有源文本可留），同时也收 `parse_opts` 只为形状对称，只取 `cs`。

## 值得知道的语义

- **`source()` 返回你交进来的文本**（去掉 BOM 之后），只在你要求 `keep` 时。`parse` 默认 `drop`，所以 `source()` 为空、`has_source()` 为假——那就是你没做的那次拷贝。查 `has_source()`，别去记自己调了哪个重载。
- **`parse_insitu` 接管你的缓冲。** insitu 解析器需要末尾之外 `YYJSON_PADDING_SIZE`（8）个可写字节。你的缓冲有（`reserve(size + 8)`）就在原地解码：字符串值指向你的字节、转义就地解在上面、`source()` 保持为空。没有的话，本库**不会**为了造出填充位就重新分配你的缓冲——内核改为保留自己的一份，所以这次调用仍然省掉了层的拷贝，`source()` 也可用。两条路都不会解析两遍：有位置就一次也不拷输入，没位置就拷一次，和 `keep` 完全一样。
- **`valid()` 的意思是「我手里有没有一份文档」，不是「值是不是 null」。** 对 `value`，`parse("null")` 有效而 `parse("not json")` 无效——没有 `valid()` 时两者无法区分，因为它们的 `is_null()` 都为真、`dump()` 都写 `null`。
- **`reload()` 会换掉整份文档；在它之前拿到的每个 `view` 与 `value_ref` 都悬垂。** 句柄是借用，不是所有者：`reload` 之后重新取，不要跨过它持有。这和 `vector` 在 `clear()` 之后的迭代器是同一条规则。
- **一个选项结构，不是两个位置开关。** `parse_opts{policy, cs}` 在 `doc::parse` 与 `value::parse` 上是同一个形状；`value` 忽略 `policy` —— 它的树本来就是自持的可变副本，没有源文本可留。`doc::reload_insitu` 与 `parse_insitu` 对称，给重解析循环用。
- **重复键：** 查找时最后一个胜出，`items()` 里全部出现。这与对比表里的每个库一致。
- **数字类型：** 内核把非负整数一律按无符号存，但这一层只在**装不进** `int64_t` 时才报 `kind::uinteger`，装得进就报 `kind::integer` —— 于是 `3` 与 `-3` 都是 `integer`，`is_int()` 对两者都为真。`as<int64_t>()` 与 `as<uint64_t>()` 两种存储都能读。（nlohmann 把所有非负数都叫 unsigned，所以两库的 `is_number_unsigned()` 不一致；`is_int()` 与 `as<T>()` 一致。）
- **`as<T>` 绝不回绕。** 存着的值在 `T` 里表示不出来时——`2^64-1` 读 `int64_t`、`-5` 读 `uint64_t`、`3e9` 读 `int32_t`、`1e300` 读任何整数——你拿到的是自己传进去的默认值，而不是截断值或补码值。nlohmann 恰好在这几格是 `static_cast` 静默回绕；这里的差别是有意的：`18446744073709551615` 的 id 悄悄变成 `-1`，是绝大多数 JSON 相关线上事故的形状。越界双精度转整数在这里也不再是未定义行为（UBSan 以前会当场报）。
- **NaN 与无穷序列化为 `null`。** JSON 没有这种值，写出 `nan`/`inf` 会造出一份没有标准解析器能读回的文档。double 在内存里保留原值；只有写出的字节是 `null`，这也正是易用型基线的做法。
- **dump 时的字符串转义：** 控制字符写成 `\u001F`（大写十六进制），`0x7F` 不转义，输出与内核写器逐字节一致——每份语料在每轮基准里都验证。
- **dump 时的数字格式：** 整数和实数都走内核的格式化器，所以同一个数字经 `doc`、`view`、`value` 产出的字节相同——包括 `1e308`、`5e-324` 和 `-0.0`。逐语料交叉核对，并由差分模糊门禁复核。
- **`dump_view()` 的生命周期：** 返回的 `std::string_view` 指向线程本地缓冲，会被该线程下一次 dump 作废。需要更久就复制，或用 `dump_to`。
- **线程安全：** 多线程读同一个 `doc` 是安全的（TSan 门禁）。改一个 `value` 不是，而且失败方式不优雅：并发写在核心 arena 和节点链上竞争，你得到的是损坏的文档或崩溃，不是异常。跨线程共享一个 `value` 就只能读，否则每个线程一份拷贝。每个线程有自己的 `dump_view` 缓冲。
- **深度：** 内核用显式栈读，所以解析进 `doc` 不受调用栈限制——200 000 层没问题，`value::parse`（内核读 + 一次整块拷贝）也能到同样深度。唯一递归的路径是 `to_value()`（8 MB 栈约容 20 000 层）。
- **文档没有尺寸上限。** 2 MB 的单个字符串和 100 000 元素的数组都在门禁覆盖内。
- **生命周期：** `view` 从它的 `doc` 借。让 `doc` 活着，别在 doc 没了之后还去 dump 那个 view。
- **只有一个后门，而且它住在 `detail` 里。** `mjs::detail::raw(v)` 交回内核节点指针，供手写热点扫描。公开面上不出现任何内核类型，所以内核变化只碰 `detail`——这就是 `raw()` 不是 `view` 或 `value_ref` 成员的原因。

## 生产就绪

本库不声称自己没有 bug——没有库能这样声称，一份这样说的 README 说明的是作者，不是代码。它声称一件更窄、可核查的事：**凡是能建起来的反例搜索都已接进仓库、每次提交都跑，而它们目前什么都没找到。** 下面每一行都能被你在几分钟内用一条命令推翻；最后一节写的就是怎么攻它。

| 声明 | 仓库里的证据 | 怎么自己重跑 |
| --- | --- | --- |
| API 是被执行过的，不是抽样 | 675 个运行期断言点 + 96 条编译期断言；仅一致性运行每次就执行 **5 022 870** 次检查，零失败 | `dev/gate.sh` 第 10、18 步；`dev/assert_count.sh` |
| 写动词是行为正确，不只是能编过 | 就地赋值保持节点地址；`merge_patch` 对照整张 RFC 7396 表；`MJS_FIELDS` 双向往返；按引用遍历真的改到文档 | `dev/gate.sh` 第 18 步 |
| 没有哪个方法只在顺手的输入上测过 | **1 542** 格：每个只读方法 × 8 种 JSON 种类 × 4 种句柄，每格都真执行并断言其定义结果 | `dev/gate.sh` 第 17 步 |
| 在真实形状上正确，不是玩具 | 10 份基准语料（12.6 MB：unicode、转义、浮点、深嵌套、一个 2 MB 字符串、一个 100 000 元素数组）+ 125 个模糊输入 | `dev/gate.sh` 第 10 步 |
| 在真实报文上正确，不只是形状 | 14 份按真实 API/协议造的报文（GitHub issue 列表、Stripe webhook、Kubernetes Pod、OpenAPI、package-lock、Prometheus、Elasticsearch、JWKS、S3 列表、订单回执、日志批、深配置、它的缩进版、96 KB 长串）：7 519 个节点、1 778 条抽样路径、三种写器逐字节比对、每个节点与 nlohmann 对拍 | `dev/gate.sh` 第 19 步；抓包：`MJS_CORPUS_DIR=<目录> dev/realworld_gate` |
| 性能不会悄悄退化 | 同进程比值：对裸内核的封装税、对 nlohmann 的下限；阈值与每条阈值的理由都写在脚本头部，所以红一行意味着「比已记录的原因更差」，而不是「这台机器刚才忙」 | `bash dev/perf_gate.sh`；CI 的 `perf` job |
| 解析与序列化和内核一致 | 遍历签名逐节点比对；三个写器在每份语料上逐字节比对，每轮基准都做 | `dev/gate.sh` 第 4 步、`dev/bench.sh` |
| 与一套独立实现一致 | 每个节点的 kind 和值都与 nlohmann 差分，覆盖每份语料 | `NLOHMANN_INC=… dev/gate.sh` 第 10 步 |
| 值能活过往返 | doc → dump → parse → dump 必须字节稳定，紧凑与缩进 2 都要，对每份语料与模糊输入 | `dev/gate.sh` 第 10 步 |
| 没有内存错误 | 整个一致性运行**和** 1 542 格矩阵都套 ASan，C 内核也用 ASan 编 | `dev/gate.sh` 第 12、17 步 |
| 没有数据竞争 | 对一个 `doc` 的并发 dump 套 TSan | `dev/gate.sh` 第 11 步 |
| 没有未定义行为 | CI 里 ASan + UBSan，整个一致性运行，泄漏检查打开 | CI job `asan + ubsan` |
| 随机输入不会破坏一致 | 差分模糊：生成文档 + 字节变异，三个写器必须一致，两套实现必须同样接受/拒绝。一次本地跑：**600 生成 + 2 000 变异，0 失败** | `dev/gate.sh` 第 14 步 |
| 覆盖率引导的探索 | libFuzzer，四条不变式（接受/拒绝一致、往返稳定、三写器相等、读不崩） | CI job `fuzz`，每次推送 120 秒 |
| 32 位不是事后补的 | `-m32` 编一致性 + 200/600 差分模糊（值布局、uint64、指针截断、长路径） | CI job `linux / g++ -m32` |
| 五种构建配置、三个编译器 | GCC、Clang、MSVC 在 ubuntu / ubuntu-arm / macos / windows | CI 矩阵，5 个 job |
| 宣称的标准就是构建用的标准 | `-std=c++17` 编译头文件、探针、矩阵和完整一致性运行 | `dev/gate.sh` 第 16 步、CI 的 `C++17 build` 步骤 |
| 文档不会漂移 | 本 README 里印出的每个 API 调用、以及六段 S 对照的两侧，都被一个探针编译 | `dev/gate.sh` 第 13 步 |

十九道门禁，全部必须通过，而它们在已提交的树上全部通过：

01. 头文件单独可编译（不需要别的 include）。
02. `-Wall -Wextra -Wpedantic` 零警告。
03. `-fno-exceptions -fno-rtti` 可编译。
04. `view_gate`——只读层对内核，逐字节。
05. `value_gate`——自有层对内核，逐字节。
06. 公开头文件恰好一个。
07. 内核依赖是显式的（`#include "yyjson.h"`），不是靠运气。
08. `api_gate`——命名契约：每个文档化的名字都存在，每个被删的别名都编不过，一个只读算法必须同时接受 `view` 与 `value_ref`，`value` 必须有 `valid()` 而 `doc` 不许有 `ok()`，`i64/u64/dbl/bl` 在四个接收者上都不许公开，const 下标必须返回 `const value_ref`，`to_value() &&` 必须返回 `value`，且 `(s, ec, sp)` 形态的 parse/reload 必须保持不存在。
09. CMake 从单一事实源读版本（`MJ_GATE_CMAKE=1` 还会构建并跑 `ctest`）。
10. `conformance`——断言点里最大的一块：5 022 870 次检查、10 语料 + 125 模糊输入，零失败。
11. ThreadSanitizer 下的并发契约。
12. AddressSanitizer 覆盖整个一致性运行。
13. 本 README 里印出的每个 API 调用、以及 S1–S6 的两侧，都真的能编译。
14. 差分模糊：三个写器必须写出相同字节，字节变异必须被两套实现同样接受或拒绝。
15. 覆盖率引导模糊（libFuzzer；本地无 clang 时跳过，CI 里总是跑 120 秒）。
16. 头文件与整个公开面在 `-std=c++17` 下可编译，也就是本库宣称的最低标准。
17. 方法 × 句柄 × 种类矩阵：1 542 格，每一格都真执行并断言结果。
18. `write_api`——每个写动词；就地赋值必须保持节点地址；`merge_patch` 对照整张 RFC 7396 表；`MJS_FIELDS` 双向；`dump_view` 四层一致；带错误位置的流解析；按引用遍历；四种路径写法。
19. `realworld`——14 份按真实协议形状造的报文，每份都走完整条链：解析、三种写器与裸内核逐字节相同、可变文档往返、三种输入形态、`dump_to` 契约、与 nlohmann 逐节点、1 778 条抽样路径、层数口径。抓来的真实流量用 `MJS_CORPUS_DIR=…` 再叠一层。

这个矩阵不是装饰。写它的时候，它发现了五件否则这份文档会写错或干脆不会提的事：

- **`value["k"] = std::string("x")` 编译不过**——`std::string` 同时能隐式转成 `std::string_view` 和 `value`，赋值因此成为歧义。给 `value_ref` 加显式的 `const std::string&` / `std::string&&` 重载后修好。用户写第一行就会撞上它。
- **`reload()` 会作废所有已存在的句柄**，跨过它持有 `value_ref` 就是 use-after-free，ASan 会抓到。这现在是一条写明的规则，而不是一个惊喜。
- **`value::parse` 的失败与合法 `null` 文档无法区分**——`is_null()` 相同、`dump()` 相同。`value::valid()` 就是因为它才存在。
- **`doc` 同时有 `valid()` 和 `ok()`** 表达同一个谓词；`ok()` 已删除。
- **`value` 有 `valid()` 却没有 `operator bool`**，于是 `if (v)` 在 `doc`、`view`、`value_ref` 上都编得过，偏偏在解析被拒后最可能为空的那个类型上编不过。已补；下面那张四种受体的表现在是齐的。

此前还有两个缺陷是同一套机制抓到的，所以它才是常设的、不是一次性的：内核封装的短字符串 SIMD 越界读，以及给 `parse_insitu` 传没有填充余量的缓冲时的越界写——两个都由 ASan（第 12 步）抓到。第二个正是那条路径改为要求 `capacity() >= size() + 8`、而不是相信 `size()` 的原因。

如果你想攻这些声明，可以这样试：

1. **写出我们漏掉的输入。** 任何让 `conformance` 打印 `FAIL` 的字节序列，或任何一份 `dump()` 与内核写器不一致的文档，都是 bug——门禁就是为此写的，而它们没有抓到。
2. **调用矩阵没覆盖的方法。** 整个公开面上有 1 542 格；落在它们之外的公开方法就是证据上的洞，我们宁愿补上它，而不是为它辩护。
3. **把差分模糊开得更大。** `dev/gate.sh` 每次提交跑 150 份文档、400 次变异；同一个二进制接受更大的数量，本地一次 600 + 2 000 是干净的。

一个服务该怎么用它，按顺序：

1. **解析**用默认 `drop`；如果请求体本来就是你自己拥有的 `std::string`，用 `parse_insitu(std::move(body))`。
2. **读**走 `view`：`contains`、`find_path`、`as<T>(默认值)`。别对缺失的键索引两次——把那个 `view` 拿住。
3. **写**走 `dump_to(char*, cap)`，配固定的线程本地缓冲（记得留 8 字节/层的嵌套余量），尺寸未知时走 `dump_to(std::string&)`。
4. **给不可信输入设界**：用 `mjs::nesting_depth(s)` 加上你自己的尺寸上限；解析器按设计没有尺寸限制。
5. **只读共享**跨线程；必须写就每个线程一份 `value`。

## 安装

把三个文件拷进你的树：

```sh
minijson.h
third_party/yyjson/yyjson.h
third_party/yyjson/yyjson.c
```

C 文件按 C 编译，然后 include 头文件：

```sh
cc  -O2 -c third_party/yyjson/yyjson.c -o yyjson.o
c++ -std=c++17 -O2 -I. main.cpp yyjson.o
```

用 CMake 就 `add_subdirectory(minijson)` 并链接 `minijson::minijson`；随仓库的内核作为该目标的一部分被构建（接口要求是 `cxx_std_17`）。`third_party/` 里还带着基准要链接的 SIMD 解析器，库本身只需要那两个 yyjson 文件。没有东西要拉取，也没有内核版本要对——版本在树里，钉死。

一个典型的服务循环：

```cpp
static thread_local std::string out;                  // reused across requests
auto d = mjs::doc::parse(body);                        // default: no source copy
out.clear();
d.dump_to(out);                                       // one kernel write, no allocation
```

## 稳定性与支持

- 版本只存在一处：头里的 `MINIJSON_VERSION_MAJOR/MINOR/PATCH`，`CMakeLists.txt` 反向读取它，所以头文件与 CMake 包不可能对不上。
- **C++17 及以上**是这个头文件需要、也是它宣称的标准：每次提交都在 `-std=c++17` 下编译头文件、探针、矩阵和完整 conformance（第 16 道门禁），CI 还会用 `-std=c++17` 在 GCC 与 Clang 上重跑一遍 conformance。基准与 sanitizer 脚本传 `-std=c++20` 只是因为它们的 harness 用了它。本机用 GCC 11.4 测过，CI 里用 GCC / Clang / MSVC 测过，`-Wall -Wextra -Wpedantic` 干净，且可用 `-fno-exceptions -fno-rtti` 构建。
- **1.0.0 是第一个生产版，公开 API 从这一版起冻结。** 名字、四种受体、动词表、错误枚举在 1.x 内都不变；新增走次版本号，删名或改语义只在 2.0.0 发。每一次变更都记在 [`CHANGELOG.md`](CHANGELOG.md)。1.0.0 之前是换了两次内核的开发期版本，没有作为兼容层保留 —— 与那些版本的源码兼容是有意不承诺的。
- **支持范围：** GCC 9+、Clang 10+、MSVC 19.20+，x86-64 / ARM64 / macOS / Windows；头文件只需要 C++17，别的都不要。门禁是九个 CI job（GCC、Clang、ARM64、`-m32`、Windows-MSVC、macOS、ASan+UBSan、libFuzzer、性能门禁），最近一轮九个全绿，含 macOS —— 之前有一轮 macOS job 是 GitHub 的 runner 排队把它取消掉的（0 步执行，不是编译或测试失败），所以看到 macOS 红先确认是不是"再跑一次"的问题。问题按门禁回答：能让你把某道门禁跑出 `FAIL` 的反例就是 bug，会在补丁版修掉。

## 许可

MIT。随仓库的内核也是 MIT；其许可文本在 `third_party/yyjson/` 里。
