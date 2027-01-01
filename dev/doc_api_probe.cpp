// 文档契约探针：README（中英两份）里出现的每一个调用，在这里逐条真编一次。
// 编不过就说明文档写了不存在的 API —— 这类漂移只能靠编译期检查挡住，不能靠人眼。
// 由 dev/gate.sh 第 13 项执行（只做语法与类型检查，不运行）。
// README 里出现的每个调用，逐条真编一次：编不过说明文档写了不存在的 API。
#include "minijson.h"
#include <string>
#include <string_view>
int main() {
  std::string s = R"({"a":{"b":"x"},"k":7,"arr":[1,2]})";
  std::string body = s;
  mjs::err ec{};
  auto d = mjs::doc::parse(s);
  auto d2 = mjs::doc::parse(s, ec); if (ec == mjs::err::ok) {}
  auto d3 = mjs::doc::parse(s, mjs::source_policy::drop);
  auto d4 = mjs::doc::parse_insitu(std::move(body));
  auto d5 = mjs::doc::adopt(std::string(s));
  (void)d2; (void)d3; (void)d4; (void)d5;

  std::string r1 = d["a"]["b"].as<std::string>();
  int64_t r2 = d["k"].as<int64_t>(0);
  bool r3 = d.contains("k");
  if (auto v = d["k"]) { (void)v; }
  for (auto kv : d.items()) { (void)kv; }
  for (auto e : d.elements()) { (void)e; }
  bool r4 = d.is_int();
  int64_t r5 = d.as<int64_t>();
  std::string r6 = d.dump(-1), r7 = d.dump(2);
  std::string_view r8 = d.dump_view();
  std::string out; d.dump_to(out);
  char buf[512]; size_t r9 = d.dump_to(buf, sizeof buf);
  auto root = d.root();
  std::string_view src = d.source();
  auto val = d.to_value();
  (void)r1;(void)r2;(void)r3;(void)r4;(void)r5;(void)r6;(void)r7;(void)r8;(void)r9;(void)src;(void)root;

  // 三层同名表逐格
  (void)root["k"]; (void)root.find_path("a.b"); (void)root.contains("k");
  (void)root.size(); (void)root.empty(); (void)root.items(); (void)root.elements();
  (void)root.is_int(); (void)root.as<int64_t>(); (void)root.dump();
  (void)root.dump_view(); (void)root.dump_to(buf, sizeof buf); (void)root.valid();

  (void)val["k"]; (void)val.find_path("a.b"); (void)val.contains("k");
  (void)val.size(); (void)val.empty(); (void)val.items(); (void)val.elements();
  (void)val.is_int(); (void)val.as<int64_t>(); (void)val.dump();

  // 构建与修改
  mjs::value w; w["a"] = 1; w["b"] = "t"; w["c"] = 1.5; w["d"] = true;
  std::string r10 = w.dump();
  (void)r10;
  // 服务循环片段
  static thread_local std::string out2;
  out2.clear(); d.dump_to(out2);
  std::string o3; d.dump_to(o3, 2);
  (void)o3;
  return 0;
}
