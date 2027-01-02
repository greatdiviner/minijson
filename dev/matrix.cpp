// 方法 × 句柄 × JSON 种类 的三维矩阵。
//
// 目的不是再验一遍取值（那是 conformance 与三方对拍的事），而是回答一个 README 里
// 无法用文字证明的问题：「有没有哪个公开方法，只在顺手的那一种输入上被测过？」
// 这里把每个只读方法在 8 种 JSON 种类（null/bool/int/uint/real/string/array/object）
// 上、在 4 种句柄（doc / view / value / value_ref）上各真调一次，逐格断言"定义行为"：
// 类型谓词互斥且与种类一致、size/empty 与种类一致、读不崩、写回稳定。
// 任何一格崩、卡死、被 ASan 报错，都说明该组合从未被走过 —— 那正是"某场景没测过"的定义。
#include "minijson.h"

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

static long g_cells = 0;
static long g_bad = 0;
#define CELL(...) do { ++g_cells; (void)(__VA_ARGS__); } while (0)
#define BAD(COND) do { if (!(COND)) { ++g_bad; std::printf("BAD %s:%d %s\n", __FILE__, __LINE__, #COND); } } while (0)

struct Case {
  const char* name;
  const char* text;
  mjs::kind k;
  size_t size;          // 标量 0；array 3；object 2
  int n_pred;           // 应该为真的类型谓词个数（is_number 与 is_int 会同时为真）
};

// 8 种种类，每种都是独立的一份文档：数组/对象走 size、标量走 0。
static const Case cases[] = {
    {"null",   "null",                          mjs::kind::null,     0, 1},
    {"bool",   "true",                          mjs::kind::boolean,  0, 1},
    {"int",    "-7",                            mjs::kind::integer,  0, 2},   // is_number + is_int
    {"uint",   "18446744073709551615",          mjs::kind::uinteger, 0, 2},   // is_number + is_uint
    {"real",   "1.5",                           mjs::kind::real,     0, 2},   // is_number + is_double
    {"string", "\"h\\u00e9llo\\t\"",            mjs::kind::string,   0, 1},
    {"array",  "[1,2,3]",                       mjs::kind::array,    3, 2},   // is_array + is_structured
    {"object", "{\"k\":1,\"a\":{\"b\":2}}",     mjs::kind::object,   2, 2},   // is_object + is_structured
};

static void expect_preds(mjs::view v, const Case& c) {
  int n = 0;
  n += v.is_null() + v.is_bool() + v.is_number() + v.is_int() + v.is_uint() + v.is_double() +
       v.is_string() + v.is_array() + v.is_object() + v.is_structured();
  BAD(n == c.n_pred);
  BAD(v.is_number() == (c.k == mjs::kind::integer || c.k == mjs::kind::uinteger || c.k == mjs::kind::real));
  BAD(v.is_structured() == (c.k == mjs::kind::array || c.k == mjs::kind::object));
}

// ---- 只读面：view（doc 转发同一套，见下） ----
static void probe_view(mjs::view v, const Case& c) {
  CELL(v.valid());
  CELL(static_cast<bool>(v));
  BAD(v.valid());
  BAD(v.type() == c.k);
  CELL(v.type());
  expect_preds(v, c);
  CELL(v.is_null()); CELL(v.is_bool()); CELL(v.is_number()); CELL(v.is_int()); CELL(v.is_uint());
  CELL(v.is_double()); CELL(v.is_string()); CELL(v.is_array()); CELL(v.is_object()); CELL(v.is_structured());
  BAD(v.size() == c.size);
  CELL(v.size());
  BAD(v.empty() == (c.size == 0));
  CELL(v.empty());

  // 缺键读：不插入、给无效视图；对象上存在的键给有效视图
  CELL(v.contains("k"));
  BAD(v.contains("k") == (c.k == mjs::kind::object && std::string_view(c.text).find("\"k\"") != std::string_view::npos));
  CELL(v["k"]);
  CELL(v["z"]); BAD(!v["z"].valid());
  CELL(v[0]); CELL(v[2]); CELL(v[9]); BAD(!v[9].valid());
  CELL(v[std::string_view("k")]);

  // 相等：自己与自己、跨文档同一个值、和标量/字符串字面量 —— 每种种类都必须给定义答案。
  // 这一格曾经是空的：view 上一个 operator== 都没有，于是 j["a"] == 1 编译不过，
  // 而 v["a"] == 1 会悄悄把 1 转成 value（每次比较新建一份 mut_doc）。
  CELL(v == v); BAD(v == v);
  CELL(v != v); BAD(!(v != v));
  CELL(v == nullptr); CELL(v != nullptr);
  CELL(v == true); CELL(v == 1); CELL(v == uint64_t(1)); CELL(v == 1.5);
  CELL(v == "h\xc3\xa9llo\t"); CELL(v == std::string_view("x"));
  {
    auto d2 = mjs::doc::parse(std::string_view(c.text));
    BAD(d2.valid());
    CELL(v == d2.root()); BAD(v == d2.root()); BAD(d2.root() == v);
  }
  if (c.k == mjs::kind::null) BAD(v == nullptr); else BAD(!(v == nullptr));
  if (c.k == mjs::kind::boolean) BAD(v == true); else BAD(!(v == true));
  if (c.k == mjs::kind::integer) { BAD(v == int64_t(-7)); BAD(v == -7.0); }  // 数值按 double 比，1 == 1.0
  if (c.k == mjs::kind::uinteger) BAD(v == uint64_t(18446744073709551615ull));
  if (c.k == mjs::kind::real) BAD(v == 1.5);
  if (c.k == mjs::kind::string) { BAD(v == std::string_view("h\xc3\xa9llo\t")); BAD(v != "y"); }
  if (c.k == mjs::kind::null || c.k == mjs::kind::boolean || c.k == mjs::kind::string) BAD(!(v == 1));

  mjs::err ec{};
  CELL(v.get("k", ec));
  CELL(v.get("z", ec));
  BAD(ec == mjs::err::no_such_key || ec == mjs::err::type_mismatch);
  CELL(v.get_path("a.b", ec));
  CELL(v.get_path("zz.b", ec));
  CELL(v.find_path("a.b"));
  CELL(v.find_path("a.b[1]"));
  CELL(v.find_path("zz"));
  CELL(v.find_path(mjs::path("a.b")));

  // 取值：四种标量 + 借用，全部带默认值，任何种类上都必须给出定义结果
  CELL(v.as<int64_t>(0));
  CELL(v.as<uint64_t>(0));
  CELL(v.as<double>(0.5));
  CELL(v.as<bool>(false));
  CELL(v.as<std::string>(std::string("d")));
  CELL(v.sv("d"));
  if (c.k == mjs::kind::integer) BAD(v.as<int64_t>(0) == -7);
  if (c.k == mjs::kind::null) BAD(v.as<int64_t>(99) == 99);   // 默认值原样返回

  // 遍历：标量也必须有定义行为（0 个元素），数组/对象给 size 个
  size_t ne = 0; for (auto e : v.elements()) { CELL(e.type()); ++ne; }
  BAD(ne == (c.k == mjs::kind::array ? c.size : 0));
  BAD(v.elements().size() == ne);
  BAD(v.elements().empty() == (ne == 0));
  size_t ni = 0; for (auto kv : v.items()) { CELL(kv.first); CELL(kv.second.type()); ++ni; }
  BAD(ni == (c.k == mjs::kind::object ? c.size : 0));
  BAD(v.items().size() == ni);
  BAD(v.items().empty() == (ni == 0));

  // 四条写出口：任何种类都要能写，且写出的东西能被重新解析
  std::string s1 = v.dump();  BAD(!s1.empty());
  std::string s2 = v.dump(2); BAD(s2.size() >= s1.size());
  std::string s3 = v.dump(4); BAD(s3.size() >= s1.size());
  std::string_view sv = v.dump_view(); BAD(!sv.empty());
  CELL(v.dump_view(2));
  char buf[4096];
  size_t n1 = v.dump_to(buf, sizeof buf); BAD(n1 == s1.size()); BAD(std::string_view(buf, n1) == s1);
  std::string s4; v.dump_to(s4); BAD(s4 == s1);
  std::string s5; v.dump_to(s5, 2); BAD(s5 == s2);
  CELL(v.dump_to(buf, sizeof buf, 2));
  // 写出的字节必须能读回来，且读回来还是同一个种类
  auto back = mjs::doc::parse(s1);
  BAD(back.valid()); BAD(back.root().type() == c.k);
  CELL(v.to_value());
}

// ---- 只读面：doc（同一套名字，根视图转发；doc 另有源文本与 reload） ----
static void probe_doc(mjs::doc& d, const Case& c) {
  CELL(d.valid());
  CELL(static_cast<bool>(d));
  BAD(d.type() == c.k);
  CELL(d.type());
  CELL(d.is_null()); CELL(d.is_bool()); CELL(d.is_number()); CELL(d.is_int()); CELL(d.is_uint());
  CELL(d.is_double()); CELL(d.is_string()); CELL(d.is_array()); CELL(d.is_object()); CELL(d.is_structured());
  BAD(d.size() == c.size);
  CELL(d.size()); CELL(d.empty());
  CELL(d.contains("k")); CELL(d["k"]); CELL(d["z"]); CELL(d[0]); CELL(d[9]);
  mjs::err ec{};
  CELL(d.get("k", ec)); CELL(d.get("z", ec));
  CELL(d.get_path("a.b", ec)); CELL(d.get_path("zz.b", ec));
  CELL(d.find_path("a.b")); CELL(d.find_path("a.b[1]")); CELL(d.find_path(mjs::path("a.b")));
  CELL(d.as<int64_t>(0)); CELL(d.as<uint64_t>(0)); CELL(d.as<double>(0.5));
  CELL(d.as<bool>(false)); CELL(d.as<std::string>(std::string("d"))); CELL(d.sv("d"));
  size_t n = 0; for (auto e : d.elements()) { CELL(e.type()); ++n; }
  BAD(n == (c.k == mjs::kind::array ? c.size : 0));
  for (auto kv : d.items()) { CELL(kv.first); CELL(kv.second.type()); }
  CELL(d.dump()); CELL(d.dump(2)); CELL(d.dump_view()); CELL(d.dump_view(2));
  char buf[4096]; CELL(d.dump_to(buf, sizeof buf)); CELL(d.dump_to(buf, sizeof buf, 2));
  std::string s; CELL(d.dump_to(s)); CELL(d.dump_to(s, 2));
  CELL(d.to_value());
  CELL(d.root().type());
  CELL(d.source()); CELL(d.has_source());
  // 两条解析入口在任意种类上都要成立：整份文本、以及"你已经拥有的一段缓冲"
  CELL(d.reload(c.text));
  CELL(d.reload(c.text, ec));
  BAD(d.valid() && d.type() == c.k);
  CELL(mjs::doc::parse_insitu(std::string(c.text)));
  CELL(mjs::doc::adopt(std::string(c.text)));
  CELL(mjs::nesting_depth(c.text));
}

// ---- 可写面：value（自有文档）与 value_ref（就地改） ----
static void probe_mutable(mjs::value& w, const Case& c) {
  CELL(w.valid());
  CELL(static_cast<bool>(w));
  CELL(w.type());
  CELL(w.is_null()); CELL(w.is_bool()); CELL(w.is_number()); CELL(w.is_int()); CELL(w.is_uint());
  CELL(w.is_double()); CELL(w.is_string()); CELL(w.is_array()); CELL(w.is_object()); CELL(w.is_structured());
  BAD(w.size() == c.size);
  CELL(w.size()); CELL(w.empty());
  // 相等必须在任何"缺键查找会补占位"的调用之前测：w["k"]/w[0] 会把标量节点
  // 就地变成对象/数组（那是写语义），之后的比较就不再是这一种种类了。
  CELL(w == w); BAD(w == w); CELL(w != w); CELL(w == nullptr); CELL(w == true);
  CELL(w == 1); CELL(w == "h\xc3\xa9llo\t"); CELL(w["k"] == 1); CELL(w["k"] != 1);
  CELL(w.contains("k")); CELL(w["k"]); CELL(w["z"]); CELL(w[0]); CELL(w[9]);
  mjs::err ec{};
  CELL(w.get("k", ec)); CELL(w.get("z", ec));
  CELL(w.get_path("a.b", ec)); CELL(w.get_path("zz.b", ec));
  CELL(w.find("k")); CELL(w.find_path("a.b")); CELL(w.find_path("a.b[1]")); CELL(w.find_path(mjs::path("a.b")));
  CELL(w.as<int64_t>(0)); CELL(w.as<uint64_t>(0)); CELL(w.as<double>(0.5));
  CELL(w.as<bool>(false)); CELL(w.as<std::string>(std::string("d"))); CELL(w.sv("d"));
  size_t n = 0; for (auto e : w.elements()) { CELL(e.type()); ++n; }
  for (auto kv : w.items()) { CELL(kv.first); CELL(kv.second.type()); }
  CELL(w.dump()); CELL(w.dump(2));
  char buf[4096];
  std::string s; CELL(w.dump_to(s)); CELL(w.dump_to(s, 2));
  CELL(w.to_value());
  CELL(mjs::value::parse(c.text).valid());
  CELL(w.reload(c.text));   // reload 会换掉整份文档 —— 所有旧 value_ref 就此失效，
                            // 所以句柄必须在 reload 之后取，不能跨过它（见 README 语义节）

  // 句柄面：同一批只读名字 + 全部写操作。
  // 句柄必须是"这一种种类"的节点，所以单独造一份 {"n": <该种类>} 再取 n ——
  // 标量文档上没有键可插，直接 w["n"] 会拿到无效句柄，那测的就不是该种类了。
  const std::string wrap = std::string("{\"n\":") + c.text + "}";
  mjs::value w2 = mjs::value::parse(wrap);
  mjs::value_ref r = w2["n"];
  BAD(r.valid()); BAD(r.type() == c.k);
  CELL(r.valid());
  CELL(static_cast<bool>(r));
  CELL(r.type());
  CELL(r.is_null()); CELL(r.is_bool()); CELL(r.is_number()); CELL(r.is_int()); CELL(r.is_uint());
  CELL(r.is_double()); CELL(r.is_string()); CELL(r.is_array()); CELL(r.is_object()); CELL(r.is_structured());
  CELL(r.size()); CELL(r.empty());
  CELL(r == r); BAD(r == r); CELL(r != r); CELL(r == nullptr); CELL(r == 1); CELL(r == "s");
  if (c.k == mjs::kind::integer) BAD(r == int64_t(-7));
  if (c.k == mjs::kind::string) BAD(r == std::string_view("h\xc3\xa9llo\t"));
  if (c.k == mjs::kind::null) BAD(r == nullptr); else BAD(!(r == nullptr));
  CELL(r.contains("k")); CELL(r["k"]); CELL(r["z"]); CELL(r[0]); CELL(r[9]);
  CELL(r.get("k", ec)); CELL(r.get("z", ec));
  CELL(r.get_path("a.b", ec)); CELL(r.get_path("zz.b", ec));
  CELL(r.find("k")); CELL(r.find_path("a.b")); CELL(r.find_path(mjs::path("a.b")));
  CELL(r.as<int64_t>(0)); CELL(r.as<double>(0.5)); CELL(r.as<bool>(false));
  CELL(r.as<std::string>("d")); CELL(r.sv("d"));
  for (auto e : r.elements()) { CELL(e.type()); }
  for (auto kv : r.items()) { CELL(kv.first); CELL(kv.second.type()); }
  CELL(r.dump()); CELL(r.dump(2));
  CELL(r.dump_to(s)); CELL(r.dump_to(s, 2));
  CELL(r.to_value());

  // 写入：每一种赋值形态在一个节点上都走一遍，最后读回来必须与最后一次写一致
  CELL(r = nullptr);            BAD(r.is_null());
  CELL(r = true);               BAD(r.as<bool>(false));
  CELL(r = int64_t(-3));        BAD(r.as<int64_t>(0) == -3);
  CELL(r = uint64_t(7));        BAD(r.as<uint64_t>(0) == 7);
  CELL(r = 2.5);                BAD(r.as<double>(0) == 2.5);
  CELL(r = "s");                BAD(r.sv() == "s");
  CELL(r = std::string_view("sv")); BAD(r.sv() == "sv");
  CELL(r = std::string("str")); BAD(r.sv() == "str");
  CELL(r = mjs::value{"a", "b"});   BAD(r.size() == 2);
  CELL(r = mjs::value{{"x", 1}});   BAD(r.is_object());
  CELL(r = mjs::value_ref(r));       BAD(r.valid());
  CELL(r.push_back(1));
  CELL(r.erase("x"));
  CELL(w["n"] = mjs::value{1, 2, 3});
  CELL(w.erase("n"));
  CELL(w.push_back(1));
  CELL(w.update(mjs::value{{"u", 1}}));
  CELL(w.empty_array()); CELL(w.empty_object());
  BAD(r.valid());
  BAD(mjs::doc::parse(r.dump()).valid());   // 写完的节点仍能写出可解析的字节
}

// ---- 第 9 种状态：没有东西（invalid）----
// JSON 只有 8 种种类，但句柄还有第 9 种状态：缺键/越界/没物化。它不是一种 JSON 值，
// 所以不能塞进 cases（文档里造不出来），单列一块 —— 同样逐格真调，钉住"读给默认值、
// 不崩、不插占位、kind 是 invalid 而不是 null"。
static void probe_missing() {
  // 读一律走 const 句柄：非 const 的 value::operator[] 会插入 null 占位（另一条语义，下面单列）
  const mjs::view v{};
  const mjs::value_ref r{};
  const mjs::value val;                  // 默认构造：未物化 = invalid
  const mjs::value nul(nullptr);         // 对照：真 null 节点

  BAD(!v.valid() && !r.valid() && !val.valid());
  CELL(v.valid()); CELL(r.valid()); CELL(val.valid());
  BAD(v.type() == mjs::kind::invalid && r.type() == mjs::kind::invalid);
  BAD(val.type() == mjs::kind::invalid);
  CELL(v.type()); CELL(r.type()); CELL(val.type());
  // kind 对齐的反面：真 null 仍然是 null（不能被"空"吞掉）
  BAD(nul.valid() && nul.type() == mjs::kind::null && nul.is_null() && !val.is_null());
  CELL(nul.is_null()); CELL(nul.type());
  // 9 个谓词在"没有东西"上全假
  BAD(!v.is_null() && !v.is_bool() && !v.is_number() && !v.is_int() && !v.is_uint() &&
      !v.is_double() && !v.is_string() && !v.is_array() && !v.is_object() && !v.is_structured());
  BAD(!r.is_null() && !r.is_bool() && !r.is_number() && !r.is_string() && !r.is_structured());
  BAD(!val.is_null() && !val.is_bool() && !val.is_number() && !val.is_string() && !val.is_structured());
  CELL(v.is_null()); CELL(v.is_bool()); CELL(v.is_number()); CELL(v.is_int()); CELL(v.is_uint());
  CELL(v.is_double()); CELL(v.is_string()); CELL(v.is_array()); CELL(v.is_object()); CELL(v.is_structured());
  CELL(r.is_null()); CELL(r.is_bool()); CELL(r.is_number()); CELL(r.is_int()); CELL(r.is_uint());
  CELL(r.is_double()); CELL(r.is_string()); CELL(r.is_array()); CELL(r.is_object()); CELL(r.is_structured());
  CELL(val.is_null()); CELL(val.is_bool()); CELL(val.is_number()); CELL(val.is_int()); CELL(val.is_uint());
  CELL(val.is_double()); CELL(val.is_string()); CELL(val.is_array()); CELL(val.is_object()); CELL(val.is_structured());
  // 读：一律默认值，不崩
  BAD(v.size() == 0 && r.size() == 0 && val.size() == 0);
  CELL(v.size()); CELL(r.size()); CELL(val.size());
  BAD(v.empty() && r.empty() && val.empty());
  CELL(v.empty()); CELL(r.empty()); CELL(val.empty());
  BAD(v.as<int>(7) == 7 && r.as<int>(7) == 7 && val.as<int>(7) == 7);
  CELL(v.as<int>(7)); CELL(r.as<int>(7)); CELL(val.as<int>(7));
  BAD(v.sv("D") == "D" && r.sv("D") == "D" && val.sv("D") == "D");
  CELL(v.sv("D")); CELL(r.sv("D")); CELL(val.sv("D"));
  { mjs::err e1 = mjs::err::ok, e2 = mjs::err::ok, e3 = mjs::err::ok;
    CELL(v.get_path("a", e1)); CELL(r.get_path("a", e2)); CELL(val.get_path("a", e3));
    // 空句柄上路径读的失败码是 type_mismatch（根不是容器）—— 三个句柄给同一个答案
    BAD(!v.get_path("a", e1).valid() && e1 == mjs::err::type_mismatch);
    BAD(!r.get_path("a", e2).valid() && e2 == mjs::err::type_mismatch);
    BAD(!val.get_path("a", e3).valid() && e3 == mjs::err::type_mismatch); }
  CELL(v.find_path("a")); CELL(r.find_path("a")); CELL(val.find_path("a"));
  CELL(v.contains("k")); CELL(r.contains("k")); CELL(val.contains("k"));
  BAD(!v.contains("k") && !r.contains("k") && !val.contains("k"));
  CELL(v["k"]); CELL(r["k"]); CELL(val["k"]);
  BAD(!v["k"].valid() && !r["k"].valid() && !val["k"].valid());
  CELL(v[0]); CELL(r[0]); CELL(val[0]);
  BAD(!v[0].valid() && !r[0].valid() && !val[0].valid());
  BAD(v.elements().size() == 0 && v.items().size() == 0 && r.elements().size() == 0 && r.items().size() == 0);
  CELL(v.elements()); CELL(v.items()); CELL(r.elements()); CELL(r.items());
  // 写出：仍然要交一份合法 JSON（四种路径一致）
  BAD(v.dump() == "null" && r.dump() == "null" && val.dump() == "null");
  CELL(v.dump()); CELL(r.dump()); CELL(val.dump());
  { std::string b1, b2, b3; CELL(val.dump_to(b1)); CELL(val.dump_to(b2, 2));
    BAD(b1 == "null"); CELL(val.dump_view()); CELL(v.dump_to(b1, 2)); CELL(r.dump_to(b2, 2)); }
  CELL(val.dump(2));
  // 比较：只有"都没有东西"才相等；和 nullptr 比是 false（invalid 不是 null）
  BAD(v == mjs::view{} && r == mjs::value_ref{} && val == mjs::value{});
  BAD(!(v == nullptr) && !(r == nullptr) && !(val == nullptr));
  BAD(nul == nullptr && !(nul == mjs::value{}));
  CELL(v == mjs::view{}); CELL(r == mjs::value_ref{}); CELL(val == mjs::value{});
  CELL(v == nullptr); CELL(r == nullptr); CELL(val == nullptr); CELL(nul == nullptr);
  CELL(v == 1); CELL(r == "x"); CELL(val == true);

  // 写路径两条承诺都不许变：未物化的 value 第一次被写才建 doc 与 null 根；
  // 把"没有东西"插进容器时才被规约成 null 节点。
  {
    mjs::value w;
    w["k"] = 1;
    BAD(w.valid() && w.is_object() && w["k"].as<int>() == 1);
    CELL(w.valid()); CELL(w.is_object());
    mjs::value host = mjs::value::empty_object();
    host["k"] = val;
    BAD(host.valid() && host["k"].valid() && host["k"].is_null());
    CELL(host["k"].is_null()); CELL(host.dump());
    mjs::value copy = mjs::value::empty_object();
    copy = val;                          // 整体赋值是状态拷贝：把"空手"也拷过来
    BAD(!copy.valid() && copy.type() == mjs::kind::invalid && copy.dump() == "null");
    CELL(copy.valid());
  }
}

int main() {
  for (const Case& c : cases) {
    auto d = mjs::doc::parse(std::string_view(c.text));
    if (!d.valid()) { std::printf("BAD parse %s\n", c.name); ++g_bad; continue; }
    probe_doc(d, c);
    probe_view(d.root(), c);

    // 可写面按同一份种类构一份可变文档；value_ref 指向同一个节点
    mjs::value w = d.to_value();
    probe_mutable(w, c);
  }

  // 计数脚本按这一行的注释取格数（dev/assert_count.sh 的反向引用），下面的断言
  // 保证它不会在加方法之后悄悄漂移。
  probe_missing();

  // cells == 1827
  if (g_cells != 1827) { std::printf("BAD cells %ld != 1827\n", g_cells); ++g_bad; }
  std::printf("矩阵：%ld 个（方法 × 句柄 × 种类）格，失败 %ld 个\n", g_cells, g_bad);
  return g_bad == 0 ? 0 : 1;
}
