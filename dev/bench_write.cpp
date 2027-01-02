// 写侧基准：最小可写动作的固定成本。全部是 ns/op，取 5 轮最小值。
// 对照三方：minijson / 裸 yyjson 内核 / nlohmann（有 -I 时）。
// 这一组数字回答的是"接口层到底加了多少税"，所以每一项都是同一个动作、
// 同一份工作量，只是写法不同。
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "minijson.h"
#include "yyjson.h"
#ifdef MJ_HAVE_NLOHMANN
#include <nlohmann/json.hpp>
#endif

namespace {

long long g_sink = 0;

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

void row(const char* what, double ns) { std::printf("%-46s %10.2f ns/op\n", what, ns); }
// mine / base：<1 表示本库更快；打印成"base 是 mine 的多少倍速"
void ratio(const char* what, double mine, double base) {
  const double k = base / mine;
  std::printf("%-46s %10.2fx %s\n", what, k, mine <= base ? "（更快）" : "（更慢）");
}

// 一个 8 字段的结构体：验证"逐字段建对象"路径
struct Row {
  int64_t id = 0;
  int64_t qty = 0;
  double price = 0.0;
  bool paid = false;
  std::string sku;
  std::string name;
  MJS_FIELDS(id, qty, price, paid, sku, name)
};

}  // namespace

int main() {
  std::printf("\n== 写侧：单动作固定成本（ns/op，越小越好）==\n\n");

  // ---------- 1. 就地改一个标量（持有句柄，不再查键） ----------
  {
    const int N = 3000000;
    mjs::value v;
    v["k"] = 0;
    mjs::value_ref h = v["k"];
    int t = 0;
    const double mj = ns_per_op(N, [&] { h = int64_t(t++); });   // 值必须变，否则整次写入被提到循环外
    yyjson_mut_doc* kd = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* kn = yyjson_mut_int(kd, 0);
    yyjson_mut_doc_set_root(kd, kn);
    int t2 = 0;
    const double yy = ns_per_op(N, [&] { yyjson_mut_set_int(kn, t2++); });
    row("持句柄就地写 minijson", mj);
    row("持句柄就地写 裸 yyjson", yy);
    ratio("  minijson / 裸内核", mj, yy);
#ifdef MJ_HAVE_NLOHMANN
    nlohmann::json nj;
    nj["k"] = 0;
    int t3 = 0;
    const double nl = ns_per_op(N, [&] { nj["k"] = t3++; });
    row("持引用就地写 nlohmann（nj[\"k\"]=1）", nl);
    ratio("  minijson / nlohmann", mj, nl);
#endif
    g_sink += static_cast<long long>(v.dump().size());
    yyjson_mut_doc_free(kd);
  }

  // ---------- 2. 每次写都过一遍键查找（v["k"] = i） ----------
  {
    // 两个键交替写：否则"同一个键"的查键会被编译器提到循环外，
    // 内核那一侧就变成"只测了 set_int"，比值不可比。
    const int N = 1000000;
    const char* ks[2] = {"k1", "k2"};
    mjs::value v;
    v["k1"] = 0;
    v["k2"] = 0;
    int t = 0;
    const double mj = ns_per_op(N, [&] { v[ks[(t++) & 1]] = int64_t(t); });
    yyjson_mut_doc* kd = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* ko = yyjson_mut_obj(kd);
    yyjson_mut_doc_set_root(kd, ko);
    yyjson_mut_obj_add_int(kd, ko, "k1", 0);
    yyjson_mut_obj_add_int(kd, ko, "k2", 0);
    int t2 = 0;
    const double yy = ns_per_op(N, [&] {
      yyjson_mut_val* c = yyjson_mut_obj_get(ko, ks[(t2++) & 1]);
      yyjson_mut_set_int(c, t2);
    });
    row("查键+就地写 minijson（v[\"k\"]=1）", mj);
    row("查键+就地写 裸 yyjson", yy);
    ratio("  minijson / 裸内核", mj, yy);
    g_sink += static_cast<long long>(v.dump().size());
    yyjson_mut_doc_free(kd);
  }

  // ---------- 3. 建数组：1000 个整数（每次新建一份文档，即"造一个响应体"） ----------
  {
    const int N = 2000, LEN = 1000;
    const double mj_push = ns_per_op(N, [&] {
      mjs::value v;
      for (int i = 0; i < LEN; ++i) v["a"].push_back(i);
      g_sink += static_cast<long long>(v.size());
    });
    const double mj_emp = ns_per_op(N, [&] {
      mjs::value v;
      for (int i = 0; i < LEN; ++i) v["a"].emplace_back() = int64_t(i);
      g_sink += static_cast<long long>(v.size());
    });
    const double mj_hold = ns_per_op(N, [&] {         // 一次查键，之后持句柄追加
      mjs::value v;
      mjs::value_ref a = v["a"];
      for (int i = 0; i < LEN; ++i) a.push_back(i);
      g_sink += static_cast<long long>(v.size());
    });
    const double mj_tmp = ns_per_op(N, [&] {          // 旧写法：每条先造一份 value 再深拷
      mjs::value v;
      for (int i = 0; i < LEN; ++i) v["a"].push_back(mjs::value(i));
      g_sink += static_cast<long long>(v.size());
    });
    const double yy = ns_per_op(N, [&] {
      yyjson_mut_doc* d = yyjson_mut_doc_new(nullptr);
      yyjson_mut_val* a = yyjson_mut_arr(d);
      yyjson_mut_doc_set_root(d, a);
      for (int i = 0; i < LEN; ++i) yyjson_mut_arr_add_int(d, a, i);
      g_sink += static_cast<long long>(yyjson_mut_arr_size(a));
      yyjson_mut_doc_free(d);
    });
    row("建数组 1000 整数 minijson 持句柄 push_back", mj_hold);
    row("建数组 1000 整数 minijson 每次 v[\"a\"] 再 push", mj_push);
    row("建数组 1000 整数 minijson emplace_back", mj_emp);
    row("建数组 1000 整数 minijson push_back(value)", mj_tmp);
    row("建数组 1000 整数 裸 yyjson arr_add_int", yy);
    ratio("  持句柄 push_back / 裸内核", mj_hold, yy);
    ratio("  每次查键 push_back / 裸内核", mj_push, yy);
    ratio("  旧写法 push_back(value) / 裸内核", mj_tmp, yy);
    std::printf("  （每元素：持句柄 %.1f、每次查键 %.1f、value %.1f、内核 %.1f ns）\n",
                mj_hold / LEN, mj_push / LEN, mj_tmp / LEN, yy / LEN);
#ifdef MJ_HAVE_NLOHMANN
    const double nl = ns_per_op(N, [&] {
      nlohmann::json j;
      for (int i = 0; i < LEN; ++i) j["a"].push_back(i);
      g_sink += static_cast<long long>(j.size());
    });
    row("建数组 1000 整数 nlohmann", nl);
    ratio("  push_back(int) / nlohmann", mj_push, nl);
#endif
  }

  // ---------- 4. 建对象：100 个整数键（键来自数据，必须被拷贝） ----------
  {
    const int N = 2000, LEN = 100;
    std::vector<std::string> keys;
    for (int i = 0; i < LEN; ++i) keys.push_back("key_" + std::to_string(i));
    const double mj_add = ns_per_op(N, [&] {
      mjs::value v;
      for (int i = 0; i < LEN; ++i) v.add(keys[i], i);
      g_sink += static_cast<long long>(v.size());
    });
    const double mj_idx = ns_per_op(N, [&] {
      mjs::value v;
      for (int i = 0; i < LEN; ++i) v[keys[i]] = int64_t(i);
      g_sink += static_cast<long long>(v.size());
    });
    // 公平的内核基线：键也拷一份（obj_add_int 的键是零拷贝的，键必须长期存活）
    const double yy_copy = ns_per_op(N, [&] {
      yyjson_mut_doc* d = yyjson_mut_doc_new(nullptr);
      yyjson_mut_val* o = yyjson_mut_obj(d);
      yyjson_mut_doc_set_root(d, o);
      for (int i = 0; i < LEN; ++i)
        yyjson_mut_obj_add(o, yyjson_mut_strncpy(d, keys[i].c_str(), keys[i].size()),
                           yyjson_mut_int(d, i));
      g_sink += static_cast<long long>(yyjson_mut_obj_size(o));
      yyjson_mut_doc_free(d);
    });
    const double yy_nocopy = ns_per_op(N, [&] {
      yyjson_mut_doc* d = yyjson_mut_doc_new(nullptr);
      yyjson_mut_val* o = yyjson_mut_obj(d);
      yyjson_mut_doc_set_root(d, o);
      for (int i = 0; i < LEN; ++i) yyjson_mut_obj_add_int(d, o, keys[i].c_str(), i);
      g_sink += static_cast<long long>(yyjson_mut_obj_size(o));
      yyjson_mut_doc_free(d);
    });
    row("建对象 100 键 minijson add(key,x)", mj_add);
    row("建对象 100 键 minijson operator[]", mj_idx);
    row("建对象 100 键 裸 yyjson（键也拷贝）", yy_copy);
    row("建对象 100 键 裸 yyjson obj_add_int（键零拷贝）", yy_nocopy);
    ratio("  add() / 裸内核（键也拷贝）", mj_add, yy_copy);
    std::printf("  （每键：add %.1f ns、内核拷贝键 %.1f ns、内核零拷贝键 %.1f ns）\n",
                mj_add / LEN, yy_copy / LEN, yy_nocopy / LEN);
#ifdef MJ_HAVE_NLOHMANN
    const double nl = ns_per_op(N, [&] {
      nlohmann::json j;
      for (int i = 0; i < LEN; ++i) j[keys[i]] = i;
      g_sink += static_cast<long long>(j.size());
    });
    row("建对象 100 键 nlohmann", nl);
    ratio("  add() / nlohmann", mj_add, nl);
#endif
  }

  // ---------- 5. 结构体直接进文档（MJS_FIELDS） ----------
  {
    const int N = 200000;
    Row r;
    r.id = 1;
    r.qty = 2;
    r.price = 3.5;
    r.paid = true;
    r.sku = "SKU-001";
    r.name = "机械键盘";
    // 每轮新建文档：与 nlohmann 侧"每轮新建 json"对等。长期 doc 反复覆盖同一个成员
    // 测到的是 yyjson 池只增不减带来的页错误（裸内核同形状约 0.85 us/op），不是封装层成本。
    const double mj = ns_per_op(N, [&] {
      mjs::value v;
      v["row"] = r;
      g_sink += v["row"]["id"].as<int64_t>();
    });
    row("结构体 -> 对象 minijson（含一次读回）", mj);
    // 同一个形状手写内核序列：新 doc + 键拷贝 + 6 次 建节点/insert + 一次读回。
    // 这一行是"接口税 = 0"的证据——层没有做别的事。
    const double yy = ns_per_op(N, [&] {
      yyjson_mut_doc* d = yyjson_mut_doc_new(nullptr);
      yyjson_mut_val* root = yyjson_mut_obj(d);
      yyjson_mut_doc_set_root(d, root);
      yyjson_mut_val* sub = yyjson_mut_obj(d);
      yyjson_mut_obj_insert(root, yyjson_mut_strncpy(d, "row", 3), sub, 0);
      yyjson_mut_obj_insert(sub, yyjson_mut_strncpy(d, "id", 2), yyjson_mut_sint(d, r.id), 0);
      yyjson_mut_obj_insert(sub, yyjson_mut_strncpy(d, "qty", 3), yyjson_mut_sint(d, r.qty), 1);
      yyjson_mut_obj_insert(sub, yyjson_mut_strncpy(d, "price", 5), yyjson_mut_real(d, r.price), 2);
      yyjson_mut_obj_insert(sub, yyjson_mut_strncpy(d, "paid", 4), yyjson_mut_bool(d, r.paid), 3);
      yyjson_mut_obj_insert(sub, yyjson_mut_strncpy(d, "sku", 3),
                            yyjson_mut_strncpy(d, r.sku.data(), r.sku.size()), 4);
      yyjson_mut_obj_insert(sub, yyjson_mut_strncpy(d, "name", 4),
                            yyjson_mut_strncpy(d, r.name.data(), r.name.size()), 5);
      yyjson_mut_val* back = yyjson_mut_obj_get(root, "row");
      g_sink += static_cast<long long>(yyjson_mut_get_sint(yyjson_mut_obj_get(back, "id")));
      yyjson_mut_doc_free(d);
    });
    row("结构体 -> 对象 裸内核（手写同一序列）", yy);
    ratio("  minijson / 裸内核", mj, yy);
#ifdef MJ_HAVE_NLOHMANN
    const double nl = ns_per_op(N, [&] {
      nlohmann::json j;
      j["id"] = r.id;
      j["qty"] = r.qty;
      j["price"] = r.price;
      j["paid"] = r.paid;
      j["sku"] = r.sku;
      j["name"] = r.name;
      nlohmann::json o;
      o["row"] = j;
      g_sink += o["row"]["id"].get<int64_t>();
    });
    row("结构体 -> 对象 nlohmann（手写逐字段）", nl);
    ratio("  minijson / nlohmann", mj, nl);
#endif
  }

  // ---------- 6. 序列化出口：dump() / dump_view() / dump_to(sink) ----------
  {
    const char* txt =
        R"({"a":[1,2,3,{"b":null}],"s":"一个字符串","n":123.5,"t":true,"o":{"x":1,"y":2}})";
    mjs::value v = mjs::value::parse(txt);
    const int N = 200000;
    struct Sink {
      std::string out;
      void write(const char* p, size_t n) {
        out.assign(p, n);
        g_sink += static_cast<long long>(out.size());
      }
    } s;
    const double d1 = ns_per_op(N, [&] { g_sink += static_cast<long long>(v.dump().size()); });
    const double d2 = ns_per_op(N, [&] {
      const std::string_view sv = v.dump_view();
      g_sink += static_cast<long long>(sv.size());
    });
    const double d3 = ns_per_op(N, [&] { v.dump_to(s); });
    std::string out;
    const double d4 = ns_per_op(N, [&] { v.dump_to(out); g_sink += static_cast<long long>(out.size()); });
    std::vector<char> cbuf(v.dump().size() + 8);
    const double d5 = ns_per_op(N, [&] {
      g_sink += static_cast<long long>(v.dump_to(cbuf.data(), cbuf.size()));
    });
    row("dump_to(char*, cap, 0 分配)", d5);
    row("dump()（造一份 std::string）", d1);
    row("dump_view()（零拷贝）", d2);
    row("dump_to(自定义 sink)", d3);
    row("dump_to(std::string&)（复用容量）", d4);
    ratio("  dump_to(char*) / dump()", d5, d1);
    ratio("  dump_to(string&) / dump()", d4, d1);
  }

  // ---------- 7. 路径取值：一条 2 级键 + 1 个下标 ----------
  {
    mjs::value v = mjs::value::parse(R"({"a":{"b":[1,2,3]}})");
    const int N = 300000;
    const double s1 = ns_per_op(N, [&] { g_sink += v.find_path("a.b[2]").as<int64_t>(); });
    const mjs::path p("a.b[2]");
    const double s2 = ns_per_op(N, [&] { g_sink += v.find_path(p).as<int64_t>(); });
    const double s3 = ns_per_op(N, [&] { g_sink += v["a"]["b"][2].as<int64_t>(); });
    row("find_path(\"a.b[2]\")（流式扫描）", s1);
    row("find_path(预编译 path)", s2);
    row("手写 v[\"a\"][\"b\"][2]", s3);
    ratio("  find_path 字符串 / 手写下标", s1, s3);
  }

  std::printf("\n(sink=%lld)\n\n", g_sink);
  return 0;
}
