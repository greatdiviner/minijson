// api_gate —— 把"一个意图一种拼写"变成可执行断言。
// 这里不比对语料，只检查命名契约本身：同名必须同义，同一件事不允许两种拼写，
// 每一个错误码都必须真的能被某个 API 产出。
// 任何一条改动如果破坏契约，这里先红（编译期用 SFINAE 断言"多余的拼写不存在"）。
#include "minijson.h"

#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

static int g_bad = 0;
static void ck(bool cond, const char* what) {
  if (!cond) {
    std::printf("  FAIL  %s\n", what);
    ++g_bad;
  }
}

// ---- 编译期断言：某个拼写必须不存在（否则"一个意图两种拼写"又回来了）----
template <class T, class = void>
struct has_find_key : std::false_type {};
template <class T>
struct has_find_key<T, std::void_t<decltype(std::declval<const T&>().find(std::declval<std::string_view>()))>>
    : std::true_type {};

template <class T, class = void>
struct has_get_keydef : std::false_type {};
template <class T>
struct has_get_keydef<T, std::void_t<decltype(std::declval<const T&>().get(std::declval<std::string_view>(), 1LL))>>
    : std::true_type {};

template <class T, class = void>
struct has_get_pathdef : std::false_type {};
template <class T>
struct has_get_pathdef<T, std::void_t<decltype(std::declval<const T&>().get_path(std::declval<std::string_view>(), 1LL))>>
    : std::true_type {};

// find 只属于 value：视图/doc 的 [] 本来就不插入，find 只是 [] 的重复。
static_assert(!has_find_key<mjs::doc>::value, "doc 不该有 find（视图侧只有 []）");
static_assert(!has_find_key<mjs::view>::value, "view 不该有 find（[] 已不插入）");
static_assert(has_find_key<mjs::value>::value, "value 必须有 find（[] 会插入 null）");
// 带默认值的 get / get_path 一律不存在：默认值只有一个机制 as_*(def) / as<T>(def)。
static_assert(!has_get_keydef<mjs::doc>::value, "doc 不该有 get(key, def)");
static_assert(!has_get_keydef<mjs::view>::value, "view 不该有 get(key, def)");
static_assert(!has_get_keydef<mjs::value>::value, "value 不该有 get(key, def)");
static_assert(!has_get_pathdef<mjs::doc>::value, "doc 不该有 get_path(p, def)");
static_assert(!has_get_pathdef<mjs::view>::value, "view 不该有 get_path(p, def)");

int main() {
  std::printf("api_gate：命名契约\n");

  // ---- 1. 路径绝不嗅探；find_path 只走路径 ---------------------------------
  // 语料故意让"同名键"和"路径"给出不同答案，任何嗅探都会在这里露馅。
  const mjs::doc d = mjs::doc::parse(R"({"a.b":1,"a":{"b":2},"s":"hello","n":-3,"f":1.5,"t":[1,2]})");
  ck(d["a.b"].as_int() == 1, "d[\"a.b\"] 取字面键，不是路径");
  ck(d.find_path("a.b").as_int() == 2, "find_path(\"a.b\") 才走路径");
  ck(!d.find_path("a.zz").valid(), "find_path 死路给无效视图");

  const mjs::path p("a.b");
  ck(d.find_path(p).as_int() == 2, "预编译 path 走 find_path");

  // ---- 2. 三种意图三种拼写：给默认 / 给无效 / 给原因 ----------------------
  // 给默认：唯一机制是 as_*(def) / as<T>(def)，不再有 get(key, def) 这条第二拼写。
  ck(d["n"].as_int(-1) == -3 && d["zz"].as_int(-1) == -1, "缺省只需 as_int(def)");
  ck(d.find_path("a.b").as_int(-1) == 2 && d.find_path("a.zz").as_int(-1) == -1, "路径缺省只需 as_int(def)");
  ck(d["s"].as<std::string>("D") == "hello" && d["zz"].as<std::string>("D") == "D", "as<T>(def) 与 as<T>() 同义");
  // 给原因：只有 get(key, ec) 与 get_path(p, ec)。
  mjs::err ec = mjs::err::ok;
  ck(d.get("n", ec).as_int() == -3 && ec == mjs::err::ok, "doc::get(key,ec) 命中");
  ck(!d.get("zz", ec) && ec == mjs::err::no_such_key, "doc::get(key,ec) 缺键");
  ck(!d["s"].get("n", ec) && ec == mjs::err::type_mismatch, "view::get(key,ec) 非对象");
  ck(d.get_path("a.b", ec).as_int() == 2 && ec == mjs::err::ok, "get_path(sv,ec) 命中");
  ck(d.root().get_path(p, ec).as_int() == 2 && ec == mjs::err::ok, "get_path(path,ec) 与 doc 同义");

  // ---- 3. 每个错误码都能被真实产出，且与 err_name 同名 --------------------
  ck(!d.get_path("a.zz", ec) && ec == mjs::err::no_such_key, "路径缺键 -> no_such_key");
  ck(!d.get_path("t[9]", ec) && ec == mjs::err::no_such_index, "下标越界 -> no_such_index");
  ck(!d.get_path("s.x", ec) && ec == mjs::err::type_mismatch, "中途撞上标量 -> type_mismatch");
  ck(!d.get_path("a..b", ec) && ec == mjs::err::bad_path, "路径写错 -> bad_path");
  ck(!mjs::doc::parse("{oops", ec) && ec == mjs::err::bad_syntax, "语法错 -> bad_syntax");
  ck(d.get_path("a.b", ec) && ec == mjs::err::ok, "命中 -> ok");
  for (int i = 0; i <= int(mjs::err::bad_syntax); ++i) {
    const mjs::err e = static_cast<mjs::err>(i);
    ck(std::strcmp(mjs::err_name(e), "?") != 0, "每个错误码都有名字");
  }
  // 三族三后缀：缺失 no_such_*、语法 bad_*、类型 *_mismatch（没有 bad/wrong 同义形容词）
  ck(std::strcmp(mjs::err_name(mjs::err::type_mismatch), "type_mismatch") == 0, "wrong_type 已改名为 type_mismatch");

  // ---- 4. size()/empty() 跨类型同答案 -------------------------------------
  const mjs::value v = mjs::to_value(d.root());
  ck(d["s"].size() == 0 && v["s"].size() == 0, "字符串 size 在两侧都是 0");
  ck(d["s"].empty() == v["s"].empty(), "字符串 empty 在两侧同答案");
  ck(d["s"].sv().size() == 5, "字符串长度走 sv()");
  ck(d.size() == v.size() && d.size() == 6, "对象 size 在两侧一致");
  ck(d.empty() == v.empty(), "对象 empty 在两侧一致");

  // ---- 5. is_* 与 kind 一一对应，两侧同集 --------------------------------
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

  // ---- 6. 序列化只有一个公开签名（reserve 是 doc 内部旋钮）---------------
  ck(d.dump() == d.dump(-1) && d.root().dump() == d.root().dump(-1), "dump() 与 dump(-1) 同内容");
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

  // ---- 7. 取值只有一条路：as_* / as<T> ----------------------------------
  ck(v["n"].as<int>() == -3 && v["n"].as_int() == -3, "as<T> 与 as_int 同值");
  ck(v["s"].as<std::string>() == "hello", "as<string>");
  ck(v["s"].as<std::string_view>() == "hello", "as<string_view>");
  ck(v["s"].as<std::string>("D") == "hello" && v["zz"].as<std::string>("D") == "D", "value::as<T>(def)");
  ck(v["zz"].as<const char*>() != nullptr, "as<const char*>() 缺省给空串而不是 nullptr");
  const mjs::value vv = mjs::value::parse(R"({"ids":[1,2,3]})");
  ck(vv["ids"].as<std::vector<long long>>().size() == 3, "as<vector>");
  ck(v["zz"].as<std::vector<long long>>().empty(), "as<vector> 类型不符给空容器");
  ck(v["a"]["b"].as<int>() == 2, "嵌套 as<T>");

  // ---- 8. 缺键的指针 / 原因：value 侧 get 与 get_path 分开 ----------------
  ck(v.get("n", ec) && ec == mjs::err::ok, "value::get(key,ec) 命中");
  ck(!v.get("zz", ec) && ec == mjs::err::no_such_key, "value::get(key,ec) 缺键");
  const mjs::value nonobj;
  ck(!nonobj.get("x", ec) && ec == mjs::err::type_mismatch, "value::get(key,ec) 非对象");
  ck(v.get_path("a.b", ec) && ec == mjs::err::ok && v.get_path("a.b", ec)->as_int() == 2, "value::get_path 命中");
  ck(v.get_path("a.zz", ec) == nullptr && ec == mjs::err::no_such_key, "value::get_path 缺键");
  ck(v.get_path("t[9]", ec) == nullptr && ec == mjs::err::no_such_index, "value::get_path 越界");
  ck(v.get_path("n.x", ec) == nullptr && ec == mjs::err::type_mismatch, "value::get_path 撞标量");
  ck(v.get_path("a..b", ec) == nullptr && ec == mjs::err::bad_path, "value::get_path 路径写错");

  // ---- 9. find / find_path 在 value 上也分开 ----------------------------
  ck(v.find("a.b") && v.find("a.b")->as_int() == 1, "value::find 键语义");
  ck(v.find_path("a.b") && v.find_path("a.b")->as_int() == 2, "value::find_path 路径语义");
  ck(v.find_path("a.zz") == nullptr, "value::find_path 死路给 nullptr");
  ck(v.find("zz") == nullptr, "value::find 缺键给 nullptr");

  // ---- 10. key(i) 与 path::token::key 同名同义 ---------------------------
  ck(v.key(0) == "a.b", "value::key(0)");
  ck(p[0].key == "a" && !p[0].is_index, "path token 自带键");
  ck(mjs::path("a[2]")[1].is_index && mjs::path("a[2]")[1].index == 2, "path token 下标");
  ck(mjs::path().empty(), "默认 path 为空");
  // 写错的 path 会留下已解析的前缀 token，所以 empty() 不能当 valid() 用：
  // 传 path 前一律先问 valid()（find_path / get_path 内部已经这么做）。
  ck(!mjs::path("a..b").valid() && !mjs::path("a..b").empty(), "无效 path 的 empty 不可当 valid 用");

  // ---- 11. 工厂：造空容器，不与谓词同名 ---------------------------------
  ck(mjs::value::empty_array().is_array() && mjs::value::empty_array().empty(), "empty_array");
  ck(mjs::value::empty_object().is_object() && mjs::value::empty_object().empty(), "empty_object");

  // ---- 12. 解析入口：parse / parse(s,ec) / parse_into / adopt / reload ----
  const mjs::value withc = mjs::value::parse(R"({"a":1, /*c*/ "b":2})", mjs::comments::allow);
  ck(withc.is_object() && withc.size() == 2, "comments::allow");
  ck(!mjs::value::parse(R"({"a":1} // x)").is_object(), "默认拒绝注释");
  mjs::value reuse = mjs::value::parse("[9]");
  ck(mjs::value::parse_into(R"({"k":1})", reuse) && reuse["k"].as_int() == 1, "parse_into 复用目标");

  mjs::doc adopted = mjs::doc::adopt(simdjson::padded_string(std::string_view(R"({"k":7})")));
  ck(adopted.valid() && adopted["k"].as_int() == 7 && adopted.source().size() == 7, "doc::adopt 接管缓冲");

  mjs::doc reused;
  ck(reused.reload(R"({"k":1})") && reused["k"].as_int() == 1, "doc::reload 复用 parser");
  ec = mjs::err::ok;
  ck(!reused.reload("{oops", ec) && ec == mjs::err::bad_syntax, "doc::reload(s,ec) 给 bad_syntax");
  ck(reused.reload(R"({"k":2})", ec) && ec == mjs::err::ok, "doc::reload(s,ec) 给 ok");

  // ---- 13. 版本号 -------------------------------------------------------
  ck(std::strcmp(MINIJSON_VERSION_STRING, "1.1.0") == 0, "版本 1.1.0");

  if (g_bad == 0) {
    std::printf("api_gate 全部通过\n");
    return 0;
  }
  std::printf("api_gate 失败 %d 项\n", g_bad);
  return 1;
}
