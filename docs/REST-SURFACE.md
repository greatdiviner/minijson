# REST 调用面契约（给 UVPP 的 HTTP 层）

这份文档只回答一个问题：**在一个每请求建一份文档、读写双向的 HTTP 服务里，minijson 的哪些接口该用、哪些不该用、哪些留着但不该在这里出现。** 它不是 API 参考（那是 README），也不是性能报告（那是 README 的 Numbers 一节和 `dev/perf_gate.sh`），而是一份可以直接贴进 MR 模板的判据。

适用：REST 请求/响应编解码。不适用：配置文件、CLI、测试夹具、运维工具——这些地方本文档的"禁用"一节不成立，README 里每个接口都有它们的正当用法。

## 1. 判据：不按"用不用"判生死

一个接口在 REST 里用不上，不等于它该不存在。判三条：

1. **有没有第二个调用方。** 这个库不止服务 REST：配置、工具、测试对拍都要 JSON。
2. **不用的调用方是否付代价。** 单头库里，未调用的非虚成员函数**不产生任何代码**（模板只在实例化时生成），`doc`/`view` 也不会因为多一个名字而变大。留着不用 = 零运行时、零内存，只有文档面积和读者的判断成本。
3. **留着会不会诱发误用。** 这条才是真成本：误用不打折扣地写在数字上——热路径用 `dump()` 多付 9%，用 `keep` 多付 7%，用 `value::parse` 约两倍读代价。

所以结论不是"删接口"，而是"**在 REST 层收窄调用面**"：让会诱发误用的名字在调用点根本不存在。

## 2. 允许面：REST 层唯一的 JSON 入口

```cpp
// uvpp/http/json_io.h —— REST 层的 JSON 入口，别的地方不要直接 include minijson.h
namespace uvpp::http {

// 请求：只读、不回放原文、带诊断信息
inline mjs::doc parse_body(std::string_view body, mjs::err& ec, size_t& at) {
  return mjs::doc::parse(body, ec, at);          // 对裸内核 +1%
}

// 响应：覆盖写、复用容量；不暴露 dump_view —— 它跨挂起点会失效
inline void write_body(const mjs::value& v, std::string& out) {
  v.dump_to(out);                                // 对裸内核 −2%
}

}  // namespace uvpp::http
```

门面之外，这两个入口返回的句柄照常用：`operator[]`、`items()`、`elements()`、`as<T>(def)`、`sv()`、`is_*()`、`contains()`、`find_path()`（含预编译的 `mjs::path`）、`size()`、`empty()`、`operator==`（条件 GET / ETag）、`merge_patch`（RFC 7396）、`update`（浅并）、`MJS_FIELDS`（DTO 双向映射）、`value` 侧全套写动词、`mjs::index(arr)`（列表端点分页）、`mjs::nesting_depth`（见 §3 第 1 条）、`mjs::err_name`。

## 3. 条件允许：用之前必须先满足条件

| 接口 | 条件 | 为什么 |
| --- | --- | --- |
| `to_value()` / `value::parse` | 这个端点**真的要改**，且输入不可信时先 `mjs::nesting_depth(body) < 20000` | `to_value()` 是递归深拷贝，约 2 万层耗尽调用栈（内核解析用显式栈、任意深度安全）；`value::parse` 直接建可变树，约两倍读代价。只回显字段的端点做这次变更，等于为一次从不发生的修改付费 |
| `adopt(std::move(body))` | 这个端点需要 `source()`（webhook HMAC、审计原文、按原始字节算 ETag），且愿意把 body 缓冲交出去 | 内核本来就要拷一份，`adopt` 只多一次 O(1) move，避开 `keep` 那层拷贝。**`dev/bench_rest.cpp` 和 `perf_gate.sh` 里都没有 `adopt` 这一格**（README 的单请求表也没有），所以这里不宣称它比 `drop` 快多少，只宣称它从结构上比 `keep` 少一层拷贝 |
| `dump_to(Sink&)` | sink 是你自己的 socket 缓冲，不是 `std::ostream` | 这个重载内部走 `dump_view()`，比 `dump_to(string&)` 多一次线程本地缓冲；`ostream` 本身慢，只适合日志和文件 |
| `parse_insitu` | body 很大、内存吃紧，且你能接受缓冲被拿走、被改写 | 656 B body 上是 **+6% 不是省**（368.0 对 348.2）。真就地只在 `capacity ≥ size + 8` 时发生，否则退回内核自持拷贝（实测仍比 `keep` 便宜一次拷贝） |
| `dump_view()` | 中间**没有挂起点**地当场写掉 | 它指向线程本地缓冲（`minijson.h:203`），同线程下一次 dump 就覆盖 |
| `raw_access` / `detail::raw()` | 要按元素流式编码 | 唯一的内核后门，随内核版本变化，不承诺稳定 |

## 4. 禁用清单（REST 请求/响应路径上不要出现）

| 别用 | 换成 | 误用代价 |
| --- | --- | --- |
| `doc::dump()` | `dump_to(string&)` | +9%：`resize()` 在 C++17 里逐字节清零（239.7 对 212.0） |
| `keep_source()` | `parse(sv)`；确实要原文用 `adopt` | +7%（369.0 对 348.2）：每文档多一次输入长度大小的拷贝 |
| `parse_insitu`（600 B 级 body） | `parse(sv)` | +6%，且 body 缓冲被拿走，下一个请求要重新分配 |
| `dump_view()` 跨 `co_await` | `dump_to(conn.out)` | 悬垂：写入的字节在下一次 dump 时被覆盖 |
| `value::parse`（只读端点） | `doc::parse` | 约两倍读代价 |
| `to_value()`（不改的端点） | 直接用 `view` | 一次整树深拷贝 |
| `doc::parse(Stream&)` / `value::parse(Stream&)` | 自己的读缓冲 + `parse(sv)` | 先整体读进 `std::string` 再解析 = 双份分配 |
| `reload*` / `reload_insitu` | 每请求 `parse` | 跨请求复用一份文档 = 跨请求共享状态；REST 里没有省下来的东西 |
| `comments_on()` | 保持默认（`reject`） | 等于对客户端放宽输入，接收非标准 JSON |

`reload*` 的例外只有一处：长驻进程刷新配置/JWKS/开关时复用一份文档是对的——但那是配置面，不是请求面。

## 5. 并发与生命周期

- **读同一份 `doc` 是线程安全的**：共享 `doc` 上的并发 `dump`、每线程各自一个 `view`，门禁第 11 步用 `-fsanitize=thread` 跑过（`dev/tsan.cpp`）。
- **写同一个 `value` 不是**：并发写不在契约内，失败形态是文档被写坏而不是抛异常。守这条不花成本——每线程一个 libuv loop 本来就只有这一个写者。
- **句柄的生命周期跟着拥有者走**：`view` 在 `doc` 析构后悬垂；`value_ref` 在节点被 `erase` 或文档被 `reload`/替换后悬垂，追加不失效。跨请求持有句柄是 bug，不是优化。

## 6. 4.0.0 候选：如果真要减面

只有两条"REST 不用、且很难找到第二个同时成立的条件"：

| 候选 | 为什么可疑 | 真要删的代价 |
| --- | --- | --- |
| `doc::reload_insitu`（两档） | 需要"长驻刷新 + 就地解码"两个条件同时成立，几乎没人同时满足 | 破坏性：只能进 4.0.0；改 `api_gate` 断言、两版 README、CHANGELOG |
| `value::parse(Stream&)` | "可变树 + 流输入"，两条都被更便宜的组合覆盖（`parse(sv)` + `to_value()`，或自己读缓冲） | 同上 |

不删的理由：收益为零（未使用 = 零代码），代价是一次破坏性版本。更划算的做法是记在这张表里，等真有第二个调用方再定。

## 7. Review 清单（可直接贴进 MR 模板）

- [ ] 请求体走 `uvpp::http::parse_body`，没有直接调 `doc::parse` 的变体
- [ ] 响应体走 `uvpp::http::write_body`，没有 `dump()` / `dump_view()` / `dump_to(char*, cap)` 的手写调用
- [ ] 没有任何 `parse_insitu` / `keep_source` / `reload*` / `comments_on` 出现在 `http/` 以外被误用进请求路径
- [ ] 出错分支用的是 `err` + `bad_pos`（`err_name` 打日志），不是异常
- [ ] 要改的端点才出现 `to_value()` / `value::parse`，且不可信输入先查 `nesting_depth`
- [ ] 没有跨 `co_await` 持有的 `view` / `value_ref` / `dump_view()` 结果
- [ ] 每个请求一份 `doc`，`value` 只有一个写者

## 8. 证据与复跑

| 数字 | 出处 |
| --- | --- |
| 656 B body：parse 348.2（内核 346.5）、keep 369.0、insitu 368.0、dump_to(char*) 212.0、dump_view 206.3、dump_to(string&) 216.0、dump() 239.7 | README `### The per-request case` |
| 上面的税：1.01× / +7% / +6% / −4% / −7% / −2% / +9% | `dev/bench_rest.cpp`，由 `dev/perf_gate.sh` 判阈值：parse(drop) 1.25×/keep 1.60×/insitu 1.45×/`dump_to(char*)` 1.50×/`dump_view()` 1.35×/`dump()` 1.70×；`dump_to(string&)` 由同一支基准输出（216.0 ns），但 `perf_gate.sh` **没有为它设阈值那一格** |
| 共享 `doc` 并发读干净 | `dev/tsan.cpp`，门禁第 11 步 |
| `to_value()` 约 2 万层耗尽栈 | `mjs::nesting_depth` 的实现注释，`minijson.h:109`–`111` |
| `dump_view()` 线程本地 | `minijson.h:199`–`204` |
| 真就地需要 `capacity ≥ size + 8` | `doc::parse_insitu`，`minijson.h:1381` 起；`YYJSON_PADDING_SIZE` 见内核 `yyjson.h:708` |

复跑：`bash dev/perf_gate.sh`（15 项比值，报告在 `/tmp/mjperf/report.txt`）；门禁 `bash dev/gate.sh`（19 项）。
