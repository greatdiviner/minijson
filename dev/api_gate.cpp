// api_gate —— 把"一个意图一种拼写"变成可执行断言。
// 这里不比对语料，只检查命名契约本身：同名必须同义，同一件事不允许两种拼写。
// 任何一条改动如果破坏契约，这里先红。
#include "minijson.h"

#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

static int g_bad = 0;
static void ck(bool cond, const char* what) {
  if (!cond) {
    std::printf("  FAIL  %s\n", what);
    ++g_bad;
  }
}

int main() {
  std::printf("api_gate：命名契约\n");

  // ---- 1. find 只查单个键，路径必须显式 find_path -------------------------
  // 语料故意让"同名键"和"路径"给出不同答案，任何嗅探都会在这里露馅。
  const mjs::doc d = mjs::doc::parse(R"({"a.b":1,"a":{"b":2},"s":"hello","n":-3,"f":1.5})");
  ck(d.find("a.b").as_int() == 1, "find(\"a.b\") 取字面键，不是路径");
  ck(d["a.b"].as_int() == 1, "find 与 operator[] 同义");
  ck(d.find_path("a.b").as_int() == 2, "find_path(\"a.b\") 才走路径");
  ck(!d.find("no.such.key").valid(), "缺键返回无效视图");
  ck(d.get("a.b", -1LL) == 1, "doc::get 是键语义");
  ck(d.get_path("a.b", -1LL) == 2, "doc::get_path 是路径语义");
  ck(d.root().get_path("a.b", -1LL) == 2, "view::get_path 与 doc::get_path 同义");

  const mjs::path p("a.b");
  ck(d.find_path(p).as_int() == 2, "预编译 path 走 find_path");
  ck(d.get_path(p, -1LL) == 2, "预编译 path 走 get_path");

  // ---- 2. size()/empty() 跨类型同答案 -------------------------------------
  const mjs::value v = mjs::to_value(d.root());
  ck(d["s"].size() == 0 && v["s"].size() == 0, "字符串 size 在两侧都是 0");
  ck(d["s"].empty() == v["s"].empty(), "字符串 empty 在两侧同答案");
  ck(d["s"].sv().size() == 5, "字符串长度走 sv()");
  ck(d.size() == v.size() && d.size() == 5, "对象 size 在两侧一致");
  ck(d.empty() == v.empty(), "对象 empty 在两侧一致");

  // ---- 3. is_* 与 kind 一一对应，两侧同集 --------------------------------
  ck(d.is_null() == false && d["n"].is_int() && !d["n"].is_uint(), "负整数是 integer");
  ck(d["f"].is_double() && !d["f"].is_int(), "小数是 real");
  ck(d["s"].is_string() && !d["s"].is_structured(), "字符串不是结构化");
  ck(d["a"].is_structured() && d["a"].is_object(), "对象是结构化");
  const mjs::doc du = mjs::doc::parse(R"({"big":18446744073709551615})");
  ck(du["big"].is_uint() && !du["big"].is_int(), "超 int64 才是 uinteger");
  ck(du["big"].as_uint() == 18446744073709551615ull, "as_uint 取到原值");
  // 两侧同一组谓词：逐个比对同名函数在两个类型上的结果
  const mjs::view dv = d.root();
  ck(dv.is_object() == v.is_object() && dv.is_structured() == v.is_structured(), "is_object/is_structured 两侧一致");
  ck(d["n"].is_number() == v["n"].is_number(), "is_number 两侧一致");
  ck(d["n"].is_int() == v["n"].is_int(), "is_int 两侧一致");
  ck(d["f"].is_double() == v["f"].is_double(), "is_double 两侧一致");

  // ---- 4. doc 是根句柄：根上的读法不必写 root() -------------------------
  ck(d.type() == mjs::kind::object && d.is_object(), "doc::type / doc::is_object");
  ck(d.items().size() == d.size(), "doc::items");
  ck(d.elements().size() == 0, "doc::elements 在对象上是空范围");
  ck(d.as_int(-7) == -7, "doc::as_int 类型不符给默认值");
  std::string s1;
  d.dump_to(s1, -1);
  std::ostringstream os1;
  d.dump_to(os1, -1);
  ck(!s1.empty() && os1.str() == s1, "doc::dump_to 两种 sink 同内容");
  std::string s2;
  d.root().dump_to(s2, 2);
  std::ostringstream os2;
  d.root().dump_to(os2, 2);
  ck(os2.str() == s2, "view::dump_to 两种 sink 同内容");
  FILE* fp = std::tmpfile();
  d.dump_to(fp, -1);
  std::fclose(fp);
  ck(true, "doc::dump_to(FILE*) 可调用");

  // ---- 5. 取值只有一条路：as_* / as<T> ----------------------------------
  ck(v["n"].as<int>() == -3 && v["n"].as_int() == -3, "as<T> 与 as_int 同值");
  ck(v["s"].as<std::string>() == "hello", "as<string>");
  ck(v["s"].as<std::string_view>() == "hello", "as<string_view>");
  const mjs::value vv = mjs::value::parse(R"({"ids":[1,2,3]})");
  ck(vv["ids"].as<std::vector<long long>>().size() == 3, "as<vector>");
  ck(v["a"]["b"].as<int>() == 2, "嵌套 as<T>");

  // ---- 6. 缺键只有一条可查的路：get(key, ec) ----------------------------
  mjs::err ec = mjs::err::ok;
  ck(v.get("n", ec) && ec == mjs::err::ok, "value::get(key,ec) 命中");
  ck(!v.get("zz", ec) && ec == mjs::err::no_such_key, "value::get(key,ec) 缺键");
  const mjs::value nonobj;
  ck(!nonobj.get("x", ec) && ec == mjs::err::wrong_type, "value::get(key,ec) 非对象");
  ck(d.get("n", ec).as_int() == -3 && ec == mjs::err::ok, "doc::get(key,ec) 命中");
  ck(!d.get("zz", ec) && ec == mjs::err::no_such_key, "doc::get(key,ec) 缺键");

  // ---- 7. find / find_path 在 value 上也分开 ----------------------------
  ck(v.find("a.b") && v.find("a.b")->as_int() == 1, "value::find 键语义");
  ck(v.find_path("a.b") && v.find_path("a.b")->as_int() == 2, "value::find_path 路径语义");
  ck(v.find_path("a.zz") == nullptr, "value::find_path 死路给 nullptr");
  ck(v.find("zz") == nullptr, "value::find 缺键给 nullptr");

  // ---- 8. key(i) 与 path::token::key 同名同义 ---------------------------
  ck(v.key(0) == "a.b", "value::key(0)");
  ck(p[0].key == "a" && !p[0].is_index, "path token 自带键");
  ck(mjs::path("a[2]")[1].is_index && mjs::path("a[2]")[1].index == 2, "path token 下标");

  // ---- 9. 工厂：造空容器，不与谓词同名 ---------------------------------
  ck(mjs::value::empty_array().is_array() && mjs::value::empty_array().empty(), "empty_array");
  ck(mjs::value::empty_object().is_object() && mjs::value::empty_object().empty(), "empty_object");

  // ---- 10. 解析三入口：值 / 值+码 / 进目标 ------------------------------
  const mjs::value withc = mjs::value::parse(R"({"a":1, /*c*/ "b":2})", mjs::comments::allow);
  ck(withc.is_object() && withc.size() == 2, "comments::allow");
  ck(!mjs::value::parse(R"({"a":1} // x)").is_object(), "默认拒绝注释");
  mjs::value reuse = mjs::value::parse("[9]");
  ck(mjs::value::parse_into(R"({"k":1})", reuse) && reuse["k"].as_int() == 1, "parse_into 复用目标");
  ec = mjs::err::ok;
  ck(!mjs::value::parse("{oops", ec).is_object() && ec == mjs::err::bad_syntax, "err::bad_syntax");
  ck(std::strcmp(mjs::err_name(mjs::err::bad_syntax), "bad_syntax") == 0, "err_name 与枚举同名");
  for (int i = 0; i <= int(mjs::err::bad_syntax); ++i) {
    ck(std::strcmp(mjs::err_name(static_cast<mjs::err>(i)), "?") != 0, "每个错误码都有名字");
  }

  // ---- 11. 版本号 -------------------------------------------------------
  ck(std::strcmp(MINIJSON_VERSION_STRING, "1.0.0") == 0, "版本 1.0.0");

  if (g_bad == 0) {
    std::printf("api_gate 全部通过\n");
    return 0;
  }
  std::printf("api_gate 失败 %d 项\n", g_bad);
  return 1;
}
