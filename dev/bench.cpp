// 六方对比基准：minijson（view 只读层 / value 可写层）/ simdjson / nlohmann / yyjson / RapidJSON
//
// 四个维度，全部在同一进程、同一 TU、同一语料上跑：
//   parse        纯解析
//   parse+scan   解析后递归遍历整棵树（累加所有数值、所有字符串长度，两边做同样的活）
//   ser compact  序列化为紧凑 JSON（解析在计时外）
//   ser indent2  序列化为缩进 2 空格 JSON（解析在计时外）
//
// 关于 simdjson 的序列化：
//   simdjson 不提供通用序列化器。表里的 simdjson 列是手写的 dom::element 递归 dump，
//   用来隔离「封装层自身开销」——它不是库能力，只是把 minijson 的实现砍到最朴素样子。
//   库自带的相关能力只有 minify()（仅去空白、只能产紧凑输出），单独作为参考值打印。
#include "minijson.h"
#include "simdjson.h"   // 只为本文件的对比列（minijson 本身不再依赖 simdjson）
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
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#define MJ_HAVE_RAPIDJSON 1
#else
#define MJ_HAVE_RAPIDJSON 0
#endif

#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <tuple>
#include <utility>

using namespace simdjson;
#if MJ_HAVE_NLOHMANN
using njson = nlohmann::json;
#endif

static std::string slurp(const char* p) {
  FILE* f = fopen(p, "rb");
  if (!f) { fprintf(stderr, "cannot open %s\n", p); exit(2); }
  std::string s;
  char b[1 << 16];
  size_t n;
  while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
  fclose(f);
  return s;
}

template <class F> static double best(int iters, F&& f) {
  double b = 1e9;
  for (int i = 0; i < iters; i++) {
    auto t0 = std::chrono::steady_clock::now();
    f();
    auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    if (ms < b) b = ms;
  }
  return b;
}

// 交替取最小 + 正逆序交替：所有参与方在同一轮里轮流跑一遍。
//
// 为什么必须交替：一列一列地顺序测，先测的一方会把堆焐成自己合适的样子，
// 后测的同源内核吃到坏状态 —— 实测能造出「C++ 封装比它所封装的内核快 29%」这种不可能的数。
//
// 为什么还要正逆序交替：单纯交替时相邻关系是固定的（cyclic 顺序下每个参与方的邻居永不变），
// 邻居的分配行为仍会稳定偏置它。偶数轮正序、奇数轮逆序，每个参与方在两种邻居关系下各测一半。
template <bool Rev, class Tuple, std::size_t N, std::size_t... I>
static void alt_round(Tuple& t, std::array<double, N>& b, std::index_sequence<I...>) {
  (([&] {
     constexpr std::size_t k = Rev ? (N - 1 - I) : I;
     auto t0 = std::chrono::steady_clock::now();
     std::get<k>(t)();
     auto t1 = std::chrono::steady_clock::now();
     const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
     if (ms < b[k]) b[k] = ms;
   }()),
   ...);
}

template <class... F>
static std::array<double, sizeof...(F)> best_alt(int iters, F&&... f) {
  constexpr std::size_t N = sizeof...(F);
  auto tup = std::make_tuple(std::forward<F>(f)...);
  std::array<double, N> b;
  b.fill(1e18);
  for (int i = 0; i < iters; i++) {
    if (i & 1)
      alt_round<true>(tup, b, std::make_index_sequence<N>{});
    else
      alt_round<false>(tup, b, std::make_index_sequence<N>{});
  }
  return b;
}

long long g_sink = 0;

struct acc {
  long long i = 0;
  double d = 0;
  size_t s = 0;
};

// ---------------------------------------------------------------- 全树遍历：四个后端各一份
static void scan_sj(dom::element e, acc& a) {
  switch (e.type()) {
    case dom::element_type::INT64: {
      int64_t v = 0;
      if (!e.get_int64().get(v)) a.i += v;
      return;
    }
    case dom::element_type::UINT64: {
      uint64_t v = 0;
      if (!e.get_uint64().get(v)) a.i += static_cast<long long>(v);
      return;
    }
    case dom::element_type::DOUBLE: {
      double v = 0;
      if (!e.get_double().get(v)) a.d += v;
      return;
    }
    case dom::element_type::STRING: {
      std::string_view sv;
      if (!e.get_string().get(sv)) a.s += sv.size();
      return;
    }
    case dom::element_type::ARRAY: {
      dom::array ar;
      if (!e.get_array().get(ar)) for (auto x : ar) scan_sj(x, a);
      return;
    }
    case dom::element_type::OBJECT: {
      dom::object ob;
      if (!e.get_object().get(ob)) for (auto kv : ob) scan_sj(kv.value, a);
      return;
    }
    default: return;
  }
}

static void scan_v(mjs::view v, acc& a) {
  switch (v.type()) {
    case mjs::kind::integer:  a.i += v.as<int64_t>();  return;
    case mjs::kind::uinteger: a.i += static_cast<long long>(v.as<uint64_t>()); return;
    case mjs::kind::real:     a.d += v.as<double>(); return;
    case mjs::kind::string:   a.s += v.sv().size(); return;
    case mjs::kind::array:
      for (auto x : v.elements()) scan_v(x, a);
      return;
    case mjs::kind::object:
      for (auto kv : v.items()) scan_v(kv.second, a);
      return;
    default: return;
  }
}

static void scan_jv(mjs::value_ref j, acc& a);

static void scan_jv(const mjs::value& j, acc& a) {
  // 顶层直接用 value 的读接口；往下走同一条 value_ref 路径（与用户代码一致）
  if (j.is_array()) {
    for (auto x : j.elements()) scan_jv(x, a);
    return;
  }
  if (j.is_object()) {
    for (auto m : j.items()) scan_jv(m.second, a);
    return;
  }
  if (j.is_string()) { a.s += j.sv().size(); return; }
  if (j.is_int() || j.is_uint()) a.i += j.as<long long>();
  else if (j.is_double()) a.d += j.as<double>();
}

static void scan_jv(mjs::value_ref j, acc& a) {
  if (j.is_array()) {
    for (auto x : j.elements()) scan_jv(x, a);
    return;
  }
  if (j.is_object()) {
    for (auto m : j.items()) scan_jv(m.second, a);
    return;
  }
  if (j.is_string()) {
    a.s += j.sv().size();
    return;
  }
  if (j.is_int() || j.is_uint()) a.i += j.as<long long>();
  else if (j.is_double()) a.d += j.as<double>();
}

#if MJ_HAVE_NLOHMANN
static void scan_nl(const njson& j, acc& a) {
  if (j.is_string()) {
    a.s += j.get_ref<const std::string&>().size();
    return;
  }
  if (j.is_number_unsigned()) {
    a.i += static_cast<long long>(j.get<unsigned long long>());
    return;
  }
  if (j.is_number_integer()) {
    a.i += j.get<long long>();
    return;
  }
  if (j.is_number_float()) {
    a.d += j.get<double>();
    return;
  }
  if (j.is_array()) {
    for (auto it = j.begin(); it != j.end(); ++it) scan_nl(it.value(), a);
    return;
  }
  if (j.is_object()) {
    for (auto it = j.begin(); it != j.end(); ++it) scan_nl(it.value(), a);
  }
}
#endif

#if MJ_HAVE_YYJSON
static void scan_yy(yyjson_val* v, acc& a) {
  if (!v) return;
  switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_NUM:
      switch (yyjson_get_subtype(v)) {
        case YYJSON_SUBTYPE_UINT: a.i += static_cast<long long>(yyjson_get_uint(v)); return;
        case YYJSON_SUBTYPE_SINT: a.i += yyjson_get_sint(v); return;
        case YYJSON_SUBTYPE_REAL: a.d += yyjson_get_real(v); return;
        default: return;
      }
    case YYJSON_TYPE_STR: a.s += yyjson_get_len(v); return;
    case YYJSON_TYPE_ARR: {
      size_t idx, max;
      yyjson_val* x;
      yyjson_arr_foreach(v, idx, max, x) scan_yy(x, a);
      return;
    }
    case YYJSON_TYPE_OBJ: {
      size_t idx, max;
      yyjson_val *k, *x;
      yyjson_obj_foreach(v, idx, max, k, x) scan_yy(x, a);
      return;
    }
    default: return;
  }
}
#endif

#if MJ_HAVE_RAPIDJSON
static void scan_rj(const rapidjson::Value& v, acc& a) {
  if (v.IsString()) { a.s += v.GetStringLength(); return; }
  if (v.IsUint64()) { a.i += static_cast<long long>(v.GetUint64()); return; }
  if (v.IsInt64()) { a.i += v.GetInt64(); return; }
  if (v.IsDouble()) { a.d += v.GetDouble(); return; }
  if (v.IsArray()) {
    const auto& ar = v.GetArray();
    for (rapidjson::SizeType i = 0; i < ar.Size(); i++) scan_rj(ar[i], a);
    return;
  }
  if (v.IsObject()) {
    for (auto it = v.MemberBegin(); it != v.MemberEnd(); ++it) scan_rj(it->value, a);
  }
}
#endif

// ---------------------------------------------------------------- 手写 simdjson 序列化基线
namespace raw {
static void num(std::string& o, double v) {
  char t[32];
  const auto r = std::to_chars(t, t + sizeof t, v, std::chars_format::general);
  const size_t n = static_cast<size_t>(r.ptr - t);
  o.append(t, n);
  if (!std::memchr(t, '.', n) && !std::memchr(t, 'e', n) && !std::memchr(t, 'E', n)) o += ".0";
}

static void str(std::string& o, std::string_view s) {
  o += '"';
  const char* p = s.data();
  const size_t n = s.size();
  size_t start = 0;
  for (size_t i = 0; i < n; i++) {
    const unsigned char c = static_cast<unsigned char>(p[i]);
    if (c >= 0x20 && c != '"' && c != '\\') continue;
    o.append(p + start, i - start);
    switch (c) {
      case '"':  o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n";  break;
      case '\r': o += "\\r";  break;
      case '\t': o += "\\t";  break;
      case '\b': o += "\\b";  break;
      case '\f': o += "\\f";  break;
      default: {
        char b[8];
        snprintf(b, sizeof b, "\\u%04x", static_cast<unsigned>(c));
        o += b;
      }
    }
    start = i + 1;
  }
  o.append(p + start, n - start);
  o += '"';
}

static void pad(std::string& o, int w) { o.append(static_cast<size_t>(w), ' '); }

static void walk(std::string& o, dom::element e, int ind, int level) {
  switch (e.type()) {
    case dom::element_type::NULL_VALUE: o += "null"; return;
    case dom::element_type::BOOL: {
      bool b = false;
      if (e.get_bool().get(b)) { o += "null"; return; }
      o += b ? "true" : "false";
      return;
    }
    case dom::element_type::INT64: {
      int64_t v = 0;
      if (e.get_int64().get(v)) { o += "null"; return; }
      char t[24];
      const auto r = std::to_chars(t, t + sizeof t, v);
      o.append(t, static_cast<size_t>(r.ptr - t));
      return;
    }
    case dom::element_type::UINT64: {
      uint64_t v = 0;
      if (e.get_uint64().get(v)) { o += "null"; return; }
      char t[24];
      const auto r = std::to_chars(t, t + sizeof t, v);
      o.append(t, static_cast<size_t>(r.ptr - t));
      return;
    }
    case dom::element_type::DOUBLE: {
      double v = 0;
      if (e.get_double().get(v)) { o += "null"; return; }
      num(o, v);
      return;
    }
    case dom::element_type::STRING: {
      std::string_view sv;
      if (e.get_string().get(sv)) { o += "null"; return; }
      str(o, sv);
      return;
    }
    case dom::element_type::ARRAY: {
      dom::array ar;
      if (e.get_array().get(ar)) { o += "null"; return; }
      if (ar.size() == 0) { o += "[]"; return; }
      o += '[';
      if (ind >= 0) o += '\n';
      bool first = true;
      for (auto x : ar) {
        if (!first) { o += ','; if (ind >= 0) o += '\n'; }
        first = false;
        if (ind >= 0) pad(o, ind * (level + 1));
        walk(o, x, ind, level + 1);
      }
      if (ind >= 0) { o += '\n'; pad(o, ind * level); }
      o += ']';
      return;
    }
    case dom::element_type::OBJECT: {
      dom::object ob;
      if (e.get_object().get(ob)) { o += "null"; return; }
      if (ob.size() == 0) { o += "{}"; return; }
      o += '{';
      if (ind >= 0) o += '\n';
      bool first = true;
      for (auto kv : ob) {
        if (!first) { o += ','; if (ind >= 0) o += '\n'; }
        first = false;
        if (ind >= 0) pad(o, ind * (level + 1));
        str(o, kv.key);
        o += ':';
        if (ind >= 0) o += ' ';
        walk(o, kv.value, ind, level + 1);
      }
      if (ind >= 0) { o += '\n'; pad(o, ind * level); }
      o += '}';
      return;
    }
    default: o += "null"; return;
  }
}

static std::string dump(dom::element e, int ind, size_t cap) {
  std::string o;
  o.reserve(cap);
  walk(o, e, ind, 0);
  return o;
}
}  // namespace raw

int main(int argc, char** argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: %s <iters> <corpus.json> [more.json ...]\n", argv[0]);
    return 2;
  }
  const int N = atoi(argv[1]);
  // 把对照库的版本打出来：不同版本的 nlohmann 数字差别很大，混用版本会让表失去意义
#if MJ_HAVE_NLOHMANN
  printf("nlohmann %d.%d.%d", NLOHMANN_JSON_VERSION_MAJOR, NLOHMANN_JSON_VERSION_MINOR,
         NLOHMANN_JSON_VERSION_PATCH);
#else
  printf("nlohmann (absent)");
#endif
  printf("  |  simdjson %s  |  minijson %s", SIMDJSON_VERSION, MINIJSON_VERSION_STRING);
#if MJ_HAVE_YYJSON
  printf("  |  yyjson %s", YYJSON_VERSION_STRING);
#else
  printf("  |  yyjson (absent)");
#endif
#if MJ_HAVE_RAPIDJSON
  printf("  |  rapidjson %d.%d.%d\n", RAPIDJSON_MAJOR_VERSION, RAPIDJSON_MINOR_VERSION,
         RAPIDJSON_PATCH_VERSION);
#else
  printf("  |  rapidjson (absent)\n");
#endif

  for (int ai = 2; ai < argc; ai++) {
    const std::string s = slurp(argv[ai]);
    const double mb = double(s.size()) / 1e6;
    const size_t cap = s.size() + s.size() / 2 + 64;

    // ---------------- 解析 ----------------
    const auto pa = best_alt(
        N, [&] {
          padded_string pad(s);
          dom::parser p;
          dom::element e;
          (void)!p.parse(pad).get(e);
        },
        [&] {
          auto dd = mjs::doc::parse(s, mjs::source_policy::drop);
          g_sink += dd ? 1 : 0;
        },
        [&] {
          mjs::value vv;
          if (vv.reload(s)) g_sink += 1;
        },
#if MJ_HAVE_NLOHMANN
        [&] {
          auto j = njson::parse(s);
          g_sink += j.is_array() ? 1 : 0;
        },
#else
        [&] {},
#endif
#if MJ_HAVE_YYJSON
        [&] {
          yyjson_doc* yd = yyjson_read(s.data(), s.size(), 0);
          g_sink += yd ? 1 : 0;
          yyjson_doc_free(yd);
        },
#else
        [&] {},
#endif
#if MJ_HAVE_RAPIDJSON
        [&] {
          rapidjson::Document rd;
          rd.Parse(s.data(), s.size());
          g_sink += rd.IsObject() || rd.IsArray() ? 1 : 0;
        }
#else
        [&] {}
#endif
    );
    double t_sj_p = pa[0], t_v_p = pa[1], t_val_p = pa[2];
    double t_nl_p = MJ_HAVE_NLOHMANN ? pa[3] : 0.0;
    double t_yy_p = MJ_HAVE_YYJSON ? pa[4] : 0.0;
    double t_rj_p = MJ_HAVE_RAPIDJSON ? pa[5] : 0.0;

    // ---------------- 解析 + 全树遍历 ----------------
    const auto sn = best_alt(
        N, [&] {
          padded_string pad(s);
          dom::parser p;
          dom::element e;
          if (p.parse(pad).get(e)) return;
          acc a;
          scan_sj(e, a);
          g_sink += a.i + static_cast<long long>(a.d) + static_cast<long long>(a.s);
        },
        [&] {
          auto dd = mjs::doc::parse(s, mjs::source_policy::drop);
          if (!dd) return;
          acc a;
          scan_v(dd.root(), a);
          g_sink += a.i + static_cast<long long>(a.d) + static_cast<long long>(a.s);
        },
        [&] {
          mjs::value j;
          if (!j.reload(s)) return;
          acc a;
          scan_jv(j, a);

          g_sink += a.i + static_cast<long long>(a.d) + static_cast<long long>(a.s);
        },
#if MJ_HAVE_NLOHMANN
        [&] {
          auto j = njson::parse(s);
          acc a;
          scan_nl(j, a);
          g_sink += a.i + static_cast<long long>(a.d) + static_cast<long long>(a.s);
        },
#else
        [&] {},
#endif
#if MJ_HAVE_YYJSON
        [&] {
          yyjson_doc* yd = yyjson_read(s.data(), s.size(), 0);
          if (!yd) return;
          acc a;
          scan_yy(yyjson_doc_get_root(yd), a);
          g_sink += a.i + static_cast<long long>(a.d) + static_cast<long long>(a.s);
          yyjson_doc_free(yd);
        },
#else
        [&] {},
#endif
#if MJ_HAVE_RAPIDJSON
        [&] {
          rapidjson::Document rd;
          rd.Parse(s.data(), s.size());
          acc a;
          scan_rj(rd, a);
          g_sink += a.i + static_cast<long long>(a.d) + static_cast<long long>(a.s);
        }
#else
        [&] {}
#endif
    );
    double t_sj_n = sn[0], t_v_n = sn[1], t_val_n = sn[2];
    double t_nl_n = MJ_HAVE_NLOHMANN ? sn[3] : 0.0;
    double t_yy_n = MJ_HAVE_YYJSON ? sn[4] : 0.0;
    double t_rj_n = MJ_HAVE_RAPIDJSON ? sn[5] : 0.0;

    // ---------------- 序列化（解析在计时外）----------------
    const auto d = mjs::doc::parse(s, mjs::source_policy::drop);
    const auto value = mjs::value::parse(s);
    padded_string spad(s);
    dom::parser rp;
    dom::element re;
    if (!d || rp.parse(spad).get(re)) {
      fprintf(stderr, "%s: parse failed\n", argv[ai]);
      continue;
    }
#if MJ_HAVE_NLOHMANN
    const auto nj = njson::parse(s);
#endif
#if MJ_HAVE_YYJSON
    yyjson_doc* ydc = yyjson_read(s.data(), s.size(), 0);
#endif
#if MJ_HAVE_RAPIDJSON
    rapidjson::Document rdc;
    rdc.Parse(s.data(), s.size());
#endif

    // 十二路交替：紧凑六列 + 缩进六列，同处一个时间窗口。
    const auto sr = best_alt(
        N,
        [&] { std::string o = d.dump(); g_sink += (long long)o.size(); },
        [&] { std::string o = value.dump(); g_sink += (long long)o.size(); },
        [&] { std::string o = raw::dump(re, -1, cap); g_sink += (long long)o.size(); },
#if MJ_HAVE_NLOHMANN
        [&] { auto o = nj.dump(); g_sink += (long long)o.size(); },
#else
        [&] {},
#endif
#if MJ_HAVE_YYJSON
        [&] {
          size_t len = 0;
          char* o = yyjson_write(ydc, YYJSON_WRITE_NOFLAG, &len);
          g_sink += (long long)len;
          free(o);
        },
#else
        [&] {},
#endif
#if MJ_HAVE_RAPIDJSON
        [&] {
          rapidjson::StringBuffer sb;
          rapidjson::Writer<rapidjson::StringBuffer> w(sb);
          rdc.Accept(w);
          g_sink += (long long)sb.GetSize();
        },
#else
        [&] {},
#endif
        [&] { std::string o = d.dump(2); g_sink += (long long)o.size(); },
        [&] { std::string o = value.dump(2); g_sink += (long long)o.size(); },
        [&] { std::string o = raw::dump(re, 2, cap); g_sink += (long long)o.size(); },
#if MJ_HAVE_NLOHMANN
        [&] { auto o = nj.dump(2); g_sink += (long long)o.size(); },
#else
        [&] {},
#endif
#if MJ_HAVE_YYJSON
        [&] {
          size_t len = 0;
          char* o = yyjson_write(ydc, YYJSON_WRITE_PRETTY_TWO_SPACES, &len);
          g_sink += (long long)len;
          free(o);
        },
#else
        [&] {},
#endif
#if MJ_HAVE_RAPIDJSON
        [&] {
          rapidjson::StringBuffer sb;
          rapidjson::PrettyWriter<rapidjson::StringBuffer> w(sb);
          w.SetIndent(' ', 2);
          rdc.Accept(w);
          g_sink += (long long)sb.GetSize();
        }
#else
        [&] {}
#endif
    );
    double t_v_c = sr[0], t_val_c = sr[1], t_raw_c = sr[2];
    double t_nl_c = MJ_HAVE_NLOHMANN ? sr[3] : 0.0;
    double t_yy_c = MJ_HAVE_YYJSON ? sr[4] : 0.0;
    double t_rj_c = MJ_HAVE_RAPIDJSON ? sr[5] : 0.0;
    double t_v_i = sr[6], t_val_i = sr[7], t_raw_i = sr[8];
    double t_nl_i = MJ_HAVE_NLOHMANN ? sr[9] : 0.0;
    double t_yy_i = MJ_HAVE_YYJSON ? sr[10] : 0.0;
    double t_rj_i = MJ_HAVE_RAPIDJSON ? sr[11] : 0.0;

    // minify 只对 simdjson 有意义（只有去空白、只能产紧凑），单独测，不参与交替
    const auto t_min_c = best(N, [&] {
      padded_string out(s.size() + 64);
      size_t n = s.size();
      (void)simdjson::minify(s.data(), s.size(), out.data(), n);
      g_sink += (long long)n;
    });

    // ---------------- 输出一致性 ----------------
    const std::string oc = d.dump();
    const std::string rc = raw::dump(re, -1, cap);
    const std::string oi = d.dump(2);
    const std::string ri = raw::dump(re, 2, cap);
    // value 侧也必须与内核字节相同：它有自己的写器（紧凑/缩进逐字段拼装），
    // 浮点格式已改为复用内核的 yyjson_write_number，所以这一条是真能过的，
    // 而不是"看起来差不多"。
    const std::string vc = value.dump();
    const std::string vi = value.dump(2);
    std::string mc;
    {
      padded_string out(s.size() + 64);
      size_t n = s.size();
      if (!simdjson::minify(s.data(), s.size(), out.data(), n)) mc.assign(out.data(), n);
    }

    std::string yyc, yyi, rjc, rji;
#if MJ_HAVE_YYJSON
    if (ydc) {
      size_t len = 0;
      char* o = yyjson_write(ydc, YYJSON_WRITE_NOFLAG, &len);
      yyc.assign(o, len);
      free(o);
      o = yyjson_write(ydc, YYJSON_WRITE_PRETTY_TWO_SPACES, &len);
      yyi.assign(o, len);
      free(o);
    }
#endif
#if MJ_HAVE_RAPIDJSON
    if (!rdc.HasParseError()) {
      rapidjson::StringBuffer sb;
      rapidjson::Writer<rapidjson::StringBuffer> w(sb);
      rdc.Accept(w);
      rjc.assign(sb.GetString(), sb.GetSize());
      rapidjson::StringBuffer sb2;
      rapidjson::PrettyWriter<rapidjson::StringBuffer> w2(sb2);
      w2.SetIndent(' ', 2);
      rdc.Accept(w2);
      rji.assign(sb2.GetString(), sb2.GetSize());
    }
#endif
    auto sem = [](const std::string& x, const std::string& ref) -> const char* {
      if (x.empty()) return "-";
      return mjs::doc::parse(x, mjs::source_policy::drop).dump() == ref ? "yes" : "NO";
    };

    printf("\n== %s  %.2f MB ==\n", argv[ai], mb);
    printf("   view* = mjs::doc::parse(..., source_policy::drop)，生产推荐口径\n");
    printf("%-12s %9s %9s %9s %9s %9s %9s   %8s %8s %8s\n", "ms", "view*", "value", "simdjson",
           "nlohmann", "yyjson", "rapidjson", "v/sj", "v/nl", "v/yy");
    // 没编进来的对照列打 “—”，绝不打 0.0000 —— 零值会被当成"极快"，也会被抄进 README。
    auto cell = [](double v, bool have) {
      char b[16];
      if (have) std::snprintf(b, sizeof b, "%.4f", v);
      else std::snprintf(b, sizeof b, "—");
      return std::string(b);
    };
    const bool have_nl = MJ_HAVE_NLOHMANN != 0, have_yy = MJ_HAVE_YYJSON != 0,
               have_rj = MJ_HAVE_RAPIDJSON != 0;
    printf("%-12s %9s %9s %9s %9s %9s %9s   %+7.2f%% %6.1fx %6.1fx\n", "parse",
           cell(t_v_p, true).c_str(), cell(t_val_p, true).c_str(), cell(t_sj_p, true).c_str(),
           cell(t_nl_p, have_nl).c_str(), cell(t_yy_p, have_yy).c_str(), cell(t_rj_p, have_rj).c_str(),
           100.0 * (t_v_p / t_sj_p - 1), t_nl_p / t_v_p, t_yy_p / t_v_p);
    printf("%-12s %9s %9s %9s %9s %9s %9s   %+7.2f%% %6.1fx %6.1fx\n", "parse+scan",
           cell(t_v_n, true).c_str(), cell(t_val_n, true).c_str(), cell(t_sj_n, true).c_str(),
           cell(t_nl_n, have_nl).c_str(), cell(t_yy_n, have_yy).c_str(), cell(t_rj_n, have_rj).c_str(),
           100.0 * (t_v_n / t_sj_n - 1), t_nl_n / t_v_n, t_yy_n / t_v_n);
    printf("%-12s %9s %9s %9s %9s %9s %9s   %+7.2f%% %6.1fx %6.1fx\n", "ser compact",
           cell(t_v_c, true).c_str(), cell(t_val_c, true).c_str(), cell(t_raw_c, true).c_str(),
           cell(t_nl_c, have_nl).c_str(), cell(t_yy_c, have_yy).c_str(), cell(t_rj_c, have_rj).c_str(),
           100.0 * (t_v_c / t_raw_c - 1), t_nl_c / t_v_c, t_yy_c / t_v_c);
    printf("%-12s %9s %9s %9s %9s %9s %9s   %+7.2f%% %6.1fx %6.1fx\n", "ser indent2",
           cell(t_v_i, true).c_str(), cell(t_val_i, true).c_str(), cell(t_raw_i, true).c_str(),
           cell(t_nl_i, have_nl).c_str(), cell(t_yy_i, have_yy).c_str(), cell(t_rj_i, have_rj).c_str(),
           100.0 * (t_v_i / t_raw_i - 1), t_nl_i / t_v_i, t_yy_i / t_v_i);
    printf("  minify(ref) %9.4f   GB/s parse: view %.2f  simdjson %.2f  nlohmann %.2f  yyjson %.2f  rapidjson %.2f\n",
           t_min_c, mb / t_v_p, mb / t_sj_p, mb / t_nl_p, t_yy_p ? mb / t_yy_p : 0, t_rj_p ? mb / t_rj_p : 0);
    printf("  identical  compact %s  indent2 %s  value==kernel %s  minify==view %s   semantic yyjson %s  rapidjson %s\n",
           oc == rc ? "yes" : "NO", oi == ri ? "yes" : "NO", (vc == rc && vi == ri) ? "yes" : "NO",
           mc == oc ? "yes" : "NO", sem(yyc, oc), sem(rjc, oc));
  }
  printf("\n(sink=%lld)\n", g_sink);
  return 0;
}
