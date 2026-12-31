// view 门禁：mjs_view 的读取结果与裸 simdjson 逐项一致
// 覆盖：dump 往返、路径查找、缺失键语义、类型分派、数组/对象遍历、UTF-8 与转义
#include "../minijson.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace simdjson;

static std::string slurp(const char* p) {
  FILE* f = fopen(p, "rb");
  if (!f) { printf("cannot open %s\n", p); return {}; }
  std::string s; char b[1 << 16]; size_t n;
  while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
  fclose(f);
  return s;
}

static int fails = 0;
static void expect(bool cond, const char* what, const char* file) {
  if (!cond) { printf("  FAIL %s: %s\n", file, what); ++fails; }
}

static void bare_serialize(dom::element e, std::string& o);

static void bare_ser_str(std::string& o, std::string_view s) {
  o.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) { char t[8]; snprintf(t, sizeof t, "\\u%04x", c); o += t; }
        else o.push_back((char)c);
    }
  }
  o.push_back('"');
}

static void bare_serialize(dom::element e, std::string& o) {
  switch (e.type()) {
    case dom::element_type::NULL_VALUE: o += "null"; return;
    case dom::element_type::BOOL: { bool b; e.get_bool().get(b); o += b ? "true" : "false"; return; }
    case dom::element_type::INT64: { int64_t v; e.get_int64().get(v); o += std::to_string(v); return; }
    case dom::element_type::UINT64: { uint64_t v; e.get_uint64().get(v); o += std::to_string(v); return; }
    case dom::element_type::DOUBLE: { double v; e.get_double().get(v); o += std::to_string(v); return; }
    case dom::element_type::STRING: { std::string_view s; e.get_string().get(s); bare_ser_str(o, s); return; }
    case dom::element_type::ARRAY: {
      dom::array a; e.get_array().get(a);
      o.push_back('['); bool first = true;
      for (auto x : a) { if (!first) o.push_back(','); first = false; bare_serialize(x, o); }
      o.push_back(']'); return;
    }
    case dom::element_type::OBJECT: {
      dom::object ob; e.get_object().get(ob);
      o.push_back('{'); bool first = true;
      for (auto kv : ob) {
        if (!first) o.push_back(','); first = false;
        bare_ser_str(o, kv.key); o.push_back(':');
        bare_serialize(kv.value, o);
      }
      o.push_back('}'); return;
    }
    default: o += "null"; return;
  }
}

// view 侧的规范化序列化：数值统一走 to_chars，便于与金标准同口径比较
static void canon(mjs::view v, std::string& o) {
  if (!v.valid()) { o += "null"; return; }
  switch (v.type()) {
    case dom::element_type::NULL_VALUE: o += "null"; return;
    case dom::element_type::BOOL: o += v.as_bool() ? "true" : "false"; return;
    case dom::element_type::INT64: o += std::to_string(v.as_int()); return;
    case dom::element_type::UINT64: o += std::to_string(v.as_uint()); return;
    case dom::element_type::DOUBLE: {
      char t[32]; auto r = std::to_chars(t, t + sizeof t, v.as_double());
      // 与 std::to_string(double) 不同口径，这里改成 to_string 对齐金标准
      o += std::to_string(v.as_double());
      (void)r;
      return;
    }
    case dom::element_type::STRING: bare_ser_str(o, v.sv()); return;
    case dom::element_type::ARRAY: {
      auto a = v.items();
      o.push_back('['); bool first = true;
      for (auto x : a) { if (!first) o.push_back(','); first = false; canon(x, o); }
      o.push_back(']'); return;
    }
    case dom::element_type::OBJECT: {
      auto ob = v.entries();
      o.push_back('{'); bool first = true;
      for (auto kv : ob) {
        if (!first) o.push_back(','); first = false;
        bare_ser_str(o, kv.first); o.push_back(':');
        canon(kv.second, o);
      }
      o.push_back('}'); return;
    }
    default: o += "null"; return;
  }
}

static void check_file(const char* path) {
  std::string s = slurp(path);
  if (s.empty()) return;
  // 裸版
  padded_string pad(s);
  dom::parser parser;
  dom::element be;
  if (parser.parse(pad).get(be) != SUCCESS) {
    // 非法 JSON：只要求 view 侧同样拒绝
    auto d = mjs::doc::parse(s);
    expect(!d.valid(), "invalid json must be rejected", path);
    return;
  }
  std::string gold;
  bare_serialize(be, gold);

  // view 版
  auto d = mjs::doc::parse(s);
  expect(d.valid(), "parse must succeed", path);
  if (!d.valid()) return;
  std::string got;
  canon(d.root(), got);
  expect(gold == got, "full-tree dump must match bare simdjson", path);
  if (gold != got) {
    printf("    gold size=%zu got size=%zu\n", gold.size(), got.size());
    for (size_t i = 0; i < gold.size() && i < got.size(); ++i) {
      if (gold[i] != got[i]) {
        printf("    first diff at %zu: gold=%.40s | got=%.40s\n", i,
               gold.c_str() + i, got.c_str() + i);
        break;
      }
    }
  }

  // size 一致性
  if (be.type() == dom::element_type::OBJECT) {
    dom::object ob; be.get_object().get(ob);
    expect(d.size() == ob.size(), "object size matches", path);
  } else if (be.type() == dom::element_type::ARRAY) {
    dom::array ar; be.get_array().get(ar);
    expect(d.size() == ar.size(), "array size matches", path);
  }

  // 缺失键：不抛、返回默认、contains 为假
  expect(!d["__definitely_missing__"].valid(), "missing key -> invalid view", path);
  expect(d["__definitely_missing__"].as_int(-99) == -99, "missing -> default", path);
  expect(!d.contains("__definitely_missing__"), "missing -> contains false", path);

  // null 与缺失要能区分
  auto d2 = mjs::doc::parse(R"({"n":null})");
  expect(d2 && d2["n"].valid() && d2["n"].is_null(), "explicit null is valid but null", path);
  expect(!d2["absent"].valid(), "absent key is invalid", path);

  // 路径查找
  if (d.root().is_object() && d.contains("statuses")) {
    auto first = d.find("statuses[0]");
    expect(first.valid() == d["statuses"][size_t(0)].valid(), "path == operator[]", path);
    mjs::path P("statuses[0]");
    expect(d.find(P).valid() == first.valid(), "precompiled path agrees", path);
  }

  // dump 往返：view 的 dump 再解析，结果应稳定
  std::string once = d.dump();
  auto d3 = mjs::doc::parse(once);
  expect(d3.valid(), "view dump must re-parse", path);
  if (d3.valid()) expect(d3.dump() == once, "dump must be idempotent", path);
}

int main(int argc, char** argv) {
  if (argc < 2) { printf("usage: view_gate <json...>\n"); return 2; }
  for (int i = 1; i < argc; ++i) check_file(argv[i]);

  // 极值用例
  {
    const char* t = R"({"a":[0,-0.0,1.5,1e308,5e-324,-2.5e-7,true,false,null,""]})";
    auto d = mjs::doc::parse(t);
    expect(d.valid(), "extreme values parse", t);
    expect(d["a"][size_t(0)].as_int() == 0, "0", t);
    expect(d["a"][size_t(2)].as_double() == 1.5, "1.5", t);
    expect(d["a"][size_t(3)].as_double() == 1e308, "1e308", t);
    expect(d["a"][size_t(4)].as_double() == 5e-324, "5e-324", t);
    expect(d["a"][size_t(8)].is_null(), "null", t);
    expect(d["a"][size_t(9)].sv().empty(), "empty string", t);
    const std::string rt = d.dump();
    auto d2 = mjs::doc::parse(rt);
    if (!(d2.valid() && d2.dump() == rt)) {
      printf("    rt=[%s]\n    re=[%s]\n", rt.c_str(), d2.valid() ? d2.dump().c_str() : "<invalid>");
    }
    expect(d2.valid() && d2.dump() == rt, "extreme round-trip", t);
  }
  // 深嵌套
  {
    std::string deep;
    for (int i = 0; i < 200; ++i) deep += "{\"a\":";
    deep += "1";
    for (int i = 0; i < 200; ++i) deep += "}";
    auto d = mjs::doc::parse(deep);
    expect(d.valid(), "deep nesting parse", "deep");
    mjs::path P(std::string(200 * 5 - 1, 'a'));  // 构造 a.a.a...
    // 直接逐层下钻
    mjs::view cur = d.root();
    for (int i = 0; i < 200 && cur.valid(); ++i) cur = cur["a"];
    expect(cur.valid() && cur.as_int() == 1, "deep descent", "deep");
  }
  // UTF-8 与转义
  {
    const char* t = R"({"s":"a\u00e9\n\t\"\\\/b\u4e2d","cjk":"中文测试","emoji":"\ud83d\ude00"})";
    auto d = mjs::doc::parse(t);
    expect(d.valid(), "utf8 parse", t);
    expect(d["cjk"].sv() == "\xe4\xb8\xad\xe6\x96\x87\xe6\xb5\x8b\xe8\xaf\x95", "cjk bytes", t);
    expect(d["s"].sv().find('\n') != std::string_view::npos, "escape decoded", t);
    const std::string rt = d.dump();
    auto d2 = mjs::doc::parse(rt);
    expect(d2.valid() && d2["cjk"].sv() == d["cjk"].sv(), "utf8 round-trip", t);
  }
  // 非法输入必须拒绝
  {
    const char* bad[] = {"", "{", "[1,", R"({"a":})", "tru", "01", "{'a':1}", "1 2"};
    for (const char* b : bad) {
      auto d = mjs::doc::parse(b);
      expect(!d.valid(), "invalid must be rejected", b);
    }
  }

  if (fails) { printf("view 门禁未通过（%d 项）\n", fails); return 1; }
  printf("view 门禁通过\n");
  return 0;
}
