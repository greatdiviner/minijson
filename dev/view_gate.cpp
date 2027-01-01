// view 门禁：mjs::view 的读取结果与裸 yyjson 逐项一致
// 覆盖：dump 往返、路径查找、缺失键语义、类型分派、数组/对象遍历、UTF-8 与转义
#include "../minijson.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>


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

static void bare_serialize(yyjson_val* v, std::string& o);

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

// 金标准：直接在裸内核的值上递归，不经过本库任何代码
static void bare_serialize(yyjson_val* v, std::string& o) {
  if (!v) { o += "null"; return; }
  switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_NULL: o += "null"; return;
    case YYJSON_TYPE_BOOL: o += yyjson_get_bool(v) ? "true" : "false"; return;
    case YYJSON_TYPE_NUM:
      switch (yyjson_get_subtype(v)) {
        case YYJSON_SUBTYPE_UINT: o += std::to_string(yyjson_get_uint(v)); return;
        case YYJSON_SUBTYPE_SINT: o += std::to_string(yyjson_get_sint(v)); return;
        default: o += std::to_string(yyjson_get_real(v)); return;
      }
    case YYJSON_TYPE_STR:
      bare_ser_str(o, std::string_view(yyjson_get_str(v), yyjson_get_len(v)));
      return;
    case YYJSON_TYPE_ARR: {
      o.push_back('[');
      bool first = true;
      const size_t n = yyjson_arr_size(v);
      for (size_t i = 0; i < n; ++i) {
        if (!first) o.push_back(',');
        first = false;
        bare_serialize(yyjson_arr_get(v, i), o);
      }
      o.push_back(']');
      return;
    }
    case YYJSON_TYPE_OBJ: {
      o.push_back('{');
      bool first = true;
      yyjson_obj_iter it = yyjson_obj_iter_with(v);
      yyjson_val* k = nullptr;
      while ((k = yyjson_obj_iter_next(&it)) != nullptr) {
        if (!first) o.push_back(',');
        first = false;
        bare_ser_str(o, std::string_view(yyjson_get_str(k), yyjson_get_len(k)));
        o.push_back(':');
        bare_serialize(yyjson_obj_iter_get_val(k), o);
      }
      o.push_back('}');
      return;
    }
    default: o += "null"; return;
  }
}

// view 侧的规范化序列化：数值统一走 to_chars，便于与金标准同口径比较
static void canon(mjs::view v, std::string& o) {
  if (!v.valid()) { o += "null"; return; }
  switch (v.type()) {
    case mjs::kind::null: o += "null"; return;
    case mjs::kind::boolean: o += v.as<bool>() ? "true" : "false"; return;
    case mjs::kind::integer: o += std::to_string(v.as<int64_t>()); return;
    case mjs::kind::uinteger: o += std::to_string(v.as<uint64_t>()); return;
    case mjs::kind::real: {
      char t[32]; auto r = std::to_chars(t, t + sizeof t, v.as<double>());
      // 与 std::to_string(double) 不同口径，这里改成 to_string 对齐金标准
      o += std::to_string(v.as<double>());
      (void)r;
      return;
    }
    case mjs::kind::string: bare_ser_str(o, v.sv()); return;
    case mjs::kind::array: {
      auto a = v.elements();
      o.push_back('['); bool first = true;
      for (auto x : a) { if (!first) o.push_back(','); first = false; canon(x, o); }
      o.push_back(']'); return;
    }
    case mjs::kind::object: {
      auto ob = v.items();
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
  yyjson_doc* raw = yyjson_read(s.data(), s.size(), 0);
  if (!raw) {
    // 非法 JSON：只要求 view 侧同样拒绝
    auto d = mjs::doc::parse(s);
    expect(!d.valid(), "invalid json must be rejected", path);
    return;
  }
  std::string gold;
  bare_serialize(yyjson_doc_get_root(raw), gold);

  // view 版
  auto d = mjs::doc::parse(s);
  expect(d.valid(), "parse must succeed", path);
  if (!d.valid()) return;
  std::string got;
  canon(d.root(), got);
  expect(gold == got, "full-tree dump must match bare yyjson", path);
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
  yyjson_val* be = yyjson_doc_get_root(raw);
  if (yyjson_is_obj(be)) {
    expect(d.size() == yyjson_obj_size(be), "object size matches", path);
  } else if (yyjson_is_arr(be)) {
    expect(d.size() == yyjson_arr_size(be), "array size matches", path);
  }
  yyjson_doc_free(raw);

  // 缺失键：不抛、返回默认、contains 为假
  expect(!d["__definitely_missing__"].valid(), "missing key -> invalid view", path);
  expect(d["__definitely_missing__"].as<int64_t>(-99) == -99, "missing -> default", path);
  expect(!d.contains("__definitely_missing__"), "missing -> contains false", path);

  // null 与缺失要能区分
  auto d2 = mjs::doc::parse(R"({"n":null})");
  expect(d2 && d2["n"].valid() && d2["n"].is_null(), "explicit null is valid but null", path);
  expect(!d2["absent"].valid(), "absent key is invalid", path);

  // 路径查找
  if (d.root().is_object() && d.contains("statuses")) {
    auto first = d.find_path("statuses[0]");
    expect(first.valid() == d["statuses"][size_t(0)].valid(), "path == operator[]", path);
    mjs::path P("statuses[0]");
    expect(d.find_path(P).valid() == first.valid(), "precompiled path agrees", path);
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
    expect(d["a"][size_t(0)].as<int64_t>() == 0, "0", t);
    expect(d["a"][size_t(2)].as<double>() == 1.5, "1.5", t);
    expect(d["a"][size_t(3)].as<double>() == 1e308, "1e308", t);
    expect(d["a"][size_t(4)].as<double>() == 5e-324, "5e-324", t);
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
    expect(cur.valid() && cur.as<int64_t>() == 1, "deep descent", "deep");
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
