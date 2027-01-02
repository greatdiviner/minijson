// 六方对比基准（随机下标）：minijson（view / value，各带不带 mjs::index）/
// simdjson / nlohmann / yyjson / RapidJSON
//
// 为什么单开一支：bench.cpp 量的是"整棵语料过一遍"的吞吐，这一支量的是**同一份文档上
// 反复按随机下标取一个元素**要多少 ns。两种口径混在一张表里会互相误读，所以分开。
//
// 两个形状，因为它们在内核里的复杂度不同：
//   objs  {"items":[{"id":0},...,{"id":999}]}  元素是对象 → yyjson 的数组不是 flat，
//                                                arr_get 要沿节点链走（O(i)）
//   ints  {"items":[0,...,999]}                元素全是标量 → flat，arr_get 就是 first + idx（O(1)）
//
// 每个库吃同一串预先算好的随机下标，并**核对总和相等**：这一格不只是时间，也是一次
// 六个库同答案的正确性对拍。
//
// 对照库都是可选的：没有 simdjson.h / nlohmann / yyjson / rapidjson 就少一列，绝不打 0.0
// （0 会被读成"极快"）。perf_gate.sh 走的就是"只带内核"的那一种编法。
//
// 用法：bench_index <rounds> [lookups-per-round]
#include "minijson.h"
#if __has_include("simdjson.h")
#include "simdjson.h"
#define MJ_HAVE_SIMDJSON 1
#else
#define MJ_HAVE_SIMDJSON 0
#endif
#if __has_include(<nlohmann/json.hpp>)
#include <nlohmann/json.hpp>
#define MJ_HAVE_NLOHMANN 1
#else
#define MJ_HAVE_NLOHMANN 0
#endif
#if __has_include(<yyjson.h>)
#include <yyjson.h>
#define MJ_HAVE_YYJSON 1
#else
#define MJ_HAVE_YYJSON 0
#endif
#if __has_include(<rapidjson/document.h>)
#include <rapidjson/document.h>
#define MJ_HAVE_RAPIDJSON 1
#else
#define MJ_HAVE_RAPIDJSON 0
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#if MJ_HAVE_SIMDJSON
using namespace simdjson;
#endif
#if MJ_HAVE_NLOHMANN
using njson = nlohmann::json;
#endif

static long long g_sink = 0;

static double now() {
  using namespace std::chrono;
  return duration<double, std::nano>(steady_clock::now().time_since_epoch()).count();
}

// rounds 轮里的最小值 ÷ 每轮查询数 → ns/次。最小值最接近"没有被抢跑"的那一轮。
template <class F>
static double ns_per(int rounds, int lookups, F&& f) {
  double best = 1e30;
  for (int r = 0; r < rounds; r++) {
    const double b = now();
    f();
    const double d = now() - b;
    if (d < best) best = d;
  }
  return best / lookups;
}

// 同一串下标，两个形状共用；确定性线性同余，便于任何人复算
static std::vector<unsigned> make_idx(int lookups, unsigned len) {
  std::vector<unsigned> v(static_cast<size_t>(lookups));
  unsigned x = 20270102u;
  for (int i = 0; i < lookups; i++) {
    x = x * 1664525u + 1013904223u;
    v[static_cast<size_t>(i)] = (x >> 8) % len;
  }
  return v;
}

static std::string make_body(bool objs, unsigned len) {
  std::string s = "{\"items\":[";
  for (unsigned i = 0; i < len; i++) {
    if (i) s += ',';
    if (objs) {
      s += "{\"id\":";
      s += std::to_string(i);
      s += '}';
    } else {
      s += std::to_string(i);
    }
  }
  s += "]}";
  return s;
}

int main(int argc, char** argv) {
  const int rounds = argc > 1 ? std::atoi(argv[1]) : 20;
  const int lookups = argc > 2 ? std::atoi(argv[2]) : 2000;
  const unsigned len = 1000;

  std::printf("rounds=%d  lookups/round=%d  数组长度=%u\n", rounds, lookups, len);
  std::printf("minijson %s", MINIJSON_VERSION_STRING);
#if MJ_HAVE_SIMDJSON
  std::printf("  |  simdjson %s", SIMDJSON_VERSION);
#else
  std::printf("  |  simdjson (absent)");
#endif
#if MJ_HAVE_YYJSON
  std::printf("  |  yyjson %s", YYJSON_VERSION_STRING);
#else
  std::printf("  |  yyjson (absent)");
#endif
#if MJ_HAVE_NLOHMANN
  std::printf("  |  nlohmann %d.%d.%d", NLOHMANN_JSON_VERSION_MAJOR, NLOHMANN_JSON_VERSION_MINOR,
              NLOHMANN_JSON_VERSION_PATCH);
#else
  std::printf("  |  nlohmann (absent)");
#endif
#if MJ_HAVE_RAPIDJSON
  std::printf("  |  rapidjson %d.%d.%d\n", RAPIDJSON_MAJOR_VERSION, RAPIDJSON_MINOR_VERSION,
              RAPIDJSON_PATCH_VERSION);
#else
  std::printf("  |  rapidjson (absent)\n");
#endif

  const std::vector<unsigned> idx = make_idx(lookups, len);

  for (int shape = 0; shape < 2; shape++) {
    const bool objs = shape == 0;
    const std::string body = make_body(objs, len);

    // ---- 各库的文档（准备时间不计入）----
    mjs::doc d = mjs::doc::parse(body);
    mjs::view a = d["items"];
    auto ix_view = mjs::index(a);

    mjs::value vb = mjs::value::parse(body);
    mjs::value_ref va = vb["items"];
    auto ix_ref = mjs::index(va);

#if MJ_HAVE_SIMDJSON
    padded_string pad(body);
    dom::parser parser;
    dom::element sj_root;
    dom::array sj_arr;
    const bool sj_ok = !parser.parse(pad).get(sj_root) && !sj_root["items"].get_array().get(sj_arr);
#else
    const bool sj_ok = false;
#endif

#if MJ_HAVE_NLOHMANN
    const njson nj = njson::parse(body);
    const njson& nj_arr = nj["items"];
#endif

#if MJ_HAVE_YYJSON
    yyjson_doc* yd = yyjson_read(body.data(), body.size(), 0);
    yyjson_val* yy_arr = yd ? yyjson_obj_get(yd->root, "items") : nullptr;
#endif

#if MJ_HAVE_RAPIDJSON
    rapidjson::Document rd;
    rd.Parse(body.data(), body.size());
    const rapidjson::Value& rj_arr = rd["items"];
#endif

    // ---- 每格：同样的下标序列，累加读到的值 ----
    auto run_view = [&] {
      long long s = 0;
      if (objs) {
        for (unsigned k : idx) s += a[k]["id"].as<int>();
      } else {
        for (unsigned k : idx) s += a[k].as<int>();
      }
      g_sink += s;
      return s;
    };
    auto run_view_ix = [&] {
      long long s = 0;
      if (objs) {
        for (unsigned k : idx) s += ix_view[k]["id"].as<int>();
      } else {
        for (unsigned k : idx) s += ix_view[k].as<int>();
      }
      g_sink += s;
      return s;
    };
    auto run_val = [&] {
      long long s = 0;
      if (objs) {
        for (unsigned k : idx) s += va[k]["id"].as<int>();
      } else {
        for (unsigned k : idx) s += va[static_cast<size_t>(k)].as<int>();
      }
      g_sink += s;
      return s;
    };
    auto run_val_ix = [&] {
      long long s = 0;
      if (objs) {
        for (unsigned k : idx) s += ix_ref[k]["id"].as<int>();
      } else {
        for (unsigned k : idx) s += ix_ref[k].as<int>();
      }
      g_sink += s;
      return s;
    };
#if MJ_HAVE_SIMDJSON
    auto run_sj = [&] {
      long long s = 0;
      dom::element e;
      if (!sj_ok) return s;
      if (objs) {
        for (unsigned k : idx) {
          if (!sj_arr.at(k).get(e)) {
            dom::element id;
            if (!e["id"].get(id)) s += id.get_int64();
          }
        }
      } else {
        for (unsigned k : idx) {
          if (!sj_arr.at(k).get(e)) s += e.get_int64();
        }
      }
      g_sink += s;
      return s;
    };
#else
    auto run_sj = [&] { return 0LL; };
#endif
#if MJ_HAVE_NLOHMANN
    auto run_nl = [&] {
      long long s = 0;
      if (objs) {
        for (unsigned k : idx) s += nj_arr[k]["id"].get<long long>();
      } else {
        for (unsigned k : idx) s += nj_arr[k].get<long long>();
      }
      g_sink += s;
      return s;
    };
#else
    auto run_nl = [&] { return 0LL; };
#endif
#if MJ_HAVE_YYJSON
    auto run_yy = [&] {
      long long s = 0;
      if (objs) {
        for (unsigned k : idx) s += yyjson_get_sint(yyjson_obj_get(yyjson_arr_get(yy_arr, k), "id"));
      } else {
        for (unsigned k : idx) s += yyjson_get_sint(yyjson_arr_get(yy_arr, k));
      }
      g_sink += s;
      return s;
    };
#else
    auto run_yy = [&] { return 0LL; };
#endif
#if MJ_HAVE_RAPIDJSON
    auto run_rj = [&] {
      long long s = 0;
      if (objs) {
        for (unsigned k : idx) s += rj_arr[static_cast<rapidjson::SizeType>(k)]["id"].GetInt64();
      } else {
        for (unsigned k : idx) s += rj_arr[static_cast<rapidjson::SizeType>(k)].GetInt64();
      }
      g_sink += s;
      return s;
    };
#else
    auto run_rj = [&] { return 0LL; };
#endif

    // ---- 正确性：同一串下标，各库读到的总和必须相同 ----
    const long long s_view = run_view();
    const long long s_view_ix = run_view_ix();
    const long long s_val = run_val();
    const long long s_val_ix = run_val_ix();
    const long long s_sj = run_sj();
    const long long s_yy = run_yy();
    const long long s_rj = run_rj();
    const long long s_nl = run_nl();
    const bool same = s_view == s_view_ix && s_view == s_val && s_view == s_val_ix &&
                      s_view == s_sj && s_view == s_yy && s_view == s_rj && s_view == s_nl;

    // ---- 计时 ----
    const double t_view = ns_per(rounds, lookups, run_view);
    const double t_view_ix = ns_per(rounds, lookups, run_view_ix);
    const double t_val = ns_per(rounds, lookups, run_val);
    const double t_val_ix = ns_per(rounds, lookups, run_val_ix);
    const double t_sj = MJ_HAVE_SIMDJSON ? ns_per(rounds, lookups, run_sj) : 0.0;
    const double t_nl = MJ_HAVE_NLOHMANN ? ns_per(rounds, lookups, run_nl) : 0.0;
    const double t_yy = MJ_HAVE_YYJSON ? ns_per(rounds, lookups, run_yy) : 0.0;
    const double t_rj = MJ_HAVE_RAPIDJSON ? ns_per(rounds, lookups, run_rj) : 0.0;

    const std::string shape_name = objs ? "objs" : "ints";
    auto cell = [](double v, bool have) {
      char b[24];
      if (have) {
        std::snprintf(b, sizeof b, "%.1f", v);
      } else {
        std::snprintf(b, sizeof b, "—");
      }
      return std::string(b);
    };

    std::printf("\n== %s（%u 个元素）ns/次，lower is better ==\n",
                objs ? "objs：元素是对象" : "ints：元素全是标量", len);
    std::printf("%-14s %8s %8s %8s %8s %8s %8s %8s %8s   %s\n", "", "view", "view+ix", "value", "value+ix",
                "simdjson", "nlohmann", "yyjson", "rapidjson", "same");
    std::printf("%-14s %8s %8s %8s %8s %8s %8s %8s %8s   %s\n", "random a[k]", cell(t_view, true).c_str(),
                cell(t_view_ix, true).c_str(), cell(t_val, true).c_str(), cell(t_val_ix, true).c_str(),
                cell(t_sj, MJ_HAVE_SIMDJSON).c_str(), cell(t_nl, MJ_HAVE_NLOHMANN).c_str(),
                cell(t_yy, MJ_HAVE_YYJSON).c_str(), cell(t_rj, MJ_HAVE_RAPIDJSON).c_str(),
                same ? "yes" : "NO");
    // 比值一律两位小数：0.0x 会被读成"极快"，0.01x 才是真话
    std::printf("  以 view 为 1 的比值：index %.2fx", t_view_ix > 0 ? t_view / t_view_ix : 0.0);
    if (MJ_HAVE_SIMDJSON) std::printf("   simdjson %.2fx", t_view / t_sj);
    if (MJ_HAVE_YYJSON) std::printf("   yyjson %.2fx", t_view / t_yy);
    if (MJ_HAVE_NLOHMANN) std::printf("   nlohmann %.2fx", t_view / t_nl);
    if (MJ_HAVE_RAPIDJSON) std::printf("   rapidjson %.2fx", t_view / t_rj);
    std::printf("\n");

    // ---- 给 perf_gate.sh 摘的数（它只认 "<label> <n> ns/op"）----
    auto gline = [&](const char* what, double v) {
      const std::string label = std::string(what) + " (" + shape_name + ")";
      std::printf("%-34s %9.2f ns/op\n", label.c_str(), v);
    };
    gline("minijson direct view", t_view);
    gline("minijson index", t_view_ix);
    gline("minijson direct value", t_val);
    gline("minijson value index", t_val_ix);
    if (MJ_HAVE_YYJSON) gline("yyjson direct", t_yy);
    if (MJ_HAVE_SIMDJSON) gline("simdjson at", t_sj);
    if (MJ_HAVE_NLOHMANN) gline("nlohmann direct", t_nl);
    if (MJ_HAVE_RAPIDJSON) gline("rapidjson direct", t_rj);

#if MJ_HAVE_YYJSON
    yyjson_doc_free(yd);
#endif
  }
  std::printf("\n(sink=%lld)\n", g_sink);
  return 0;
}
