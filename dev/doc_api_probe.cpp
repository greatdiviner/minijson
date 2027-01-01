// 文档契约探针：README（中英两份）里出现的每一个调用，在这里逐条真编一次。
// 编不过就说明文档写了不存在的 API —— 这类漂移只能靠编译期检查挡住，不能靠人眼。
// 由 dev/gate.sh 第 13 项执行（只做语法与类型检查，不运行）。
#include "minijson.h"
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
int main() {
  std::string s = R"({"a":{"b":"x"},"k":7,"arr":[1,2]})";
  std::string body = s;
  mjs::err ec{};
  auto d = mjs::doc::parse(s);
  auto d2 = mjs::doc::parse(s, ec); if (ec == mjs::err::ok) {}
  auto d3 = mjs::doc::parse(s, mjs::source_policy::drop);
  auto d3b = mjs::doc::parse(s, ec, mjs::source_policy::drop);
  auto d4 = mjs::doc::parse_insitu(std::move(body));
  auto d5 = mjs::doc::adopt(std::string(s));
  (void)d2; (void)d3; (void)d3b; (void)d4; (void)d5;

  // ---- 读 ----
  std::string r1 = d["a"]["b"].as<std::string>();
  std::string_view r1b = d["a"]["b"].sv();
  int64_t r2 = d["k"].as<int64_t>(0);
  bool r3 = d.contains("k");
  if (auto v = d["k"]) { (void)v; }
  for (auto kv : d.items()) { (void)kv; }
  for (auto e : d.elements()) { (void)e; }
  bool r4 = d.is_int();
  int64_t r5 = d.as<int64_t>();
  size_t n_items = d["items"].size();
  auto n_next = d["next"]; if (n_next) { std::string_view nv = n_next.sv(); (void)nv; }

  // ---- 路径：a.b[2].c 这一种写法 ----
  (void)d.find_path("a.b.c");
  (void)d.find_path("order.items[2].price").as<double>(-1.0);
  (void)d.find_path(mjs::path("a.b"));

  // ---- 序列化四条路 ----
  std::string r6 = d.dump(), r7 = d.dump(2), r7b = d.dump(4);
  std::string_view r8 = d.dump_view();
  std::string_view r8b = d.dump_view(2);
  std::string out; d.dump_to(out); d.dump_to(out, 2); d.dump_to(out, 4);
  char buf[512];
  size_t r9 = d.dump_to(buf, sizeof buf);
  (void)d.dump_to(buf, sizeof buf, 2);
  (void)r1; (void)r1b; (void)r2; (void)r3; (void)r4; (void)r5; (void)n_items;
  (void)r6; (void)r7; (void)r7b; (void)r8; (void)r8b; (void)r9;

  auto root = d.root();
  std::string_view src = d.source();
  auto val = d.to_value();
  (void)src; (void)root;

  // ---- 三层同名表逐格 ----
  (void)root["k"]; (void)root.find_path("a.b"); (void)root.contains("k");
  (void)root.size(); (void)root.empty(); (void)root.items(); (void)root.elements();
  (void)root.is_int(); (void)root.as<int64_t>(); (void)root.sv(); (void)root.dump();
  (void)root.dump_view(); (void)root.dump_to(buf, sizeof buf); (void)root.dump_to(out);
  (void)root.valid();

  (void)val["k"]; (void)val.find_path("a.b"); (void)val.contains("k");
  (void)val.size(); (void)val.empty(); (void)val.items(); (void)val.elements();
  (void)val.is_int(); (void)val.as<int64_t>(); (void)val.sv();
  std::string r10 = val.dump(); std::string r10b = val.dump(2);
  val.dump_to(out); val.dump_to(out, 2);
  (void)r10; (void)r10b;
  mjs::value_ref fp = val.find("k");
  if (fp.valid()) (void)fp.sv();

  // ---- 错误处理 ----
  if (ec != mjs::err::ok) (void)mjs::err_name(ec);
  mjs::value_ref gp = val.get("k", ec);
  (void)gp;
  auto gv = root.get("k", ec);
  (void)gv;

  // ---- 构建与修改 ----
  mjs::value w; w["a"] = 1; w["b"] = "t"; w["c"] = 1.5; w["d"] = true;
  w["e"] = mjs::value{"a", "b"};
  w["f"] = mjs::value{{"x", 1}, {"y", 2}};
  w.erase("a");
  (void)w.size();
  std::string r11 = w.dump();
  static thread_local std::string out2;
  out2.clear(); w.dump_to(out2, 2);
  (void)r11;

  // ---- 服务循环片段 ----
  out2.clear(); d.dump_to(out2);
  (void)mjs::nesting_depth(s);
  d.reload(s);
  d.reload(s, ec);
  d.reload(s, ec, mjs::source_policy::drop);
  (void)mjs::value::parse(s);
  (void)mjs::value::parse(s, mjs::comments::allow);
  w.reload(s);

  // ---- 四层同名表的逐格编译检查（README「一个动词，四种受体」） ----
  // get/get_path/type/operator bool/dump_to(ostream) 在这四层上都必须真的存在；
  // 任何一格名字对不上，这里就编不过。
  (void)d.type(); (void)root.type(); (void)val.type(); (void)fp.type();
  if (d) {} if (root) {} if (val) {} if (fp) {}
  mjs::err e2{};
  (void)d.get_path("a.b", e2); (void)root.get_path("a.b", e2);
  (void)val.get_path("a.b", e2); (void)fp.get_path("a.b", e2);
  std::ostringstream os;
  d.dump_to(os); root.dump_to(os); val.dump_to(os); fp.dump_to(os);
  d.dump_to(os, 2);
  return 0;
}
