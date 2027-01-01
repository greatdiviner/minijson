// REST 形态基准：单个 KB 级文档、逐条 parse + serialize，报 ns/op。
// 与 bench.cpp 的大语料吞吐基准互补 —— 那边看带宽，这边看「每请求固定成本」，
// 也就是真实服务里真正决定 CPU 占比的那一项。
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "minijson.h"
#include "yyjson.h"

namespace {

// 一份典型的订单响应体（UTF-8 中文、嵌套对象、数组、整数、布尔）
const char kDoc[] = R"({"order_id":"ORD-2027-000123456","status":"paid","created_at":"2027-01-01T12:34:56Z","amount":123456,"currency":"CNY","items":[{"sku":"SKU-001","name":"机械键盘","qty":1,"price":39900},{"sku":"SKU-002","name":"鼠标","qty":2,"price":12900},{"sku":"SKU-003","name":"显示器支架","qty":1,"price":25900},{"sku":"SKU-004","name":"Type-C 扩展坞","qty":1,"price":45900}],"customer":{"id":88213,"name":"张三","phone":"13800000000","vip":true},"shipping":{"province":"陕西","city":"西安","district":"雁塔区","address":"科技路 1 号 A 座 1801","zip":"710000"},"tags":["priority","prepaid","gift"],"remark":"请在 18:00 前送达，谢谢"})";

long long g_sink = 0;

// 取多轮最小值，单位 ns/op
template <class F>
double ns_per_op(int iters, F f) {
  for (int i = 0; i < 200; ++i) f();  // 预热
  double best = 1e18;
  for (int round = 0; round < 5; ++round) {
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < iters; ++i) f();
    const auto t1 = std::chrono::steady_clock::now();
    const double ns =
        std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(iters);
    if (ns < best) best = ns;
  }
  return best;
}

void row(const char* what, double ns) { printf("%-26s %9.1f ns/op\n", what, ns); }

}  // namespace

int main(int argc, char** argv) {
  const int N = argc > 1 ? atoi(argv[1]) : 200000;
  const std::string src(kDoc, sizeof(kDoc) - 1);
  std::printf("\n== REST 形态：单个 %.0f 字节文档，%d 次/轮 ==\n\n",
              static_cast<double>(src.size()), N);

  // ---- 解析 ----
  row("yyjson_read + free", ns_per_op(N, [&] {
        yyjson_doc* d = yyjson_read(src.data(), src.size(), 0);
        g_sink += d ? 1 : 0;
        yyjson_doc_free(d);
      }));
  row("minijson parse (keep)", ns_per_op(N, [&] {
        auto d = mjs::doc::parse(src, mjs::source_policy::keep);
        g_sink += static_cast<long long>(d.size());
      }));
  row("minijson parse (drop)", ns_per_op(N, [&] {
        auto d = mjs::doc::parse(std::string_view(src), mjs::source_policy::drop);
        g_sink += static_cast<long long>(d.size());
      }));
  row("minijson parse_insitu", ns_per_op(N, [&] {
        std::string body(src);  // 网络已写入的可写 body
        auto d = mjs::doc::parse_insitu(std::move(body));
        g_sink += static_cast<long long>(d.size());
      }));

  // ---- 序列化（解析在计时外）----
  auto d = mjs::doc::parse(std::string_view(src), mjs::source_policy::drop);
  yyjson_val* root = mjs::detail::raw(d.root());
  std::vector<char> buf(src.size() * 4);
  std::string out;
  out.reserve(src.size() * 4);

  row("yyjson_val_write + free", ns_per_op(N, [&] {
        size_t len = 0;
        char* o = yyjson_val_write(root, YYJSON_WRITE_NOFLAG, &len);
        g_sink += static_cast<long long>(len);
        std::free(o);
      }));
  row("yyjson_val_write_buf", ns_per_op(N, [&] {
        yyjson_write_err e{};
        g_sink += static_cast<long long>(
            yyjson_val_write_buf(buf.data(), buf.size(), root, YYJSON_WRITE_NOFLAG, &e));
      }));
  row("minijson dump()", ns_per_op(N, [&] { g_sink += static_cast<long long>(d.dump().size()); }));
  row("minijson dump_view()", ns_per_op(N, [&] {
        g_sink += static_cast<long long>(d.dump_view().size());
      }));
  row("minijson dump_to(char*)", ns_per_op(N, [&] {
        g_sink += static_cast<long long>(d.dump_to(buf.data(), buf.size()));
      }));
  row("minijson dump_to(string&)", ns_per_op(N, [&] {
        d.dump_to(out);
        g_sink += static_cast<long long>(out.size());
      }));

  // ---- 子视图序列化（取响应里的 items 数组）----
  auto items = d["items"];
  row("minijson subview dump()", ns_per_op(N, [&] {
        g_sink += static_cast<long long>(items.dump().size());
      }));
  row("minijson subview dump_to(buf)", ns_per_op(N, [&] {
        g_sink += static_cast<long long>(items.dump_to(buf.data(), buf.size()));
      }));

  std::printf("\n(sink=%lld)\n", g_sink);
  return 0;
}
