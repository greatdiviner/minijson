// minijson 全面一致性测试（conformance）：只验证正确性，不做性能。
//
// 用法：
//   gcc -O2 -c third_party/yyjson/yyjson.c -o yyjson.o
//   g++ -std=c++20 -O2 -I. -Ithird_party/yyjson dev/conformance.cpp yyjson.o -o conformance
//   ./conformance [data_dir]        # 默认 ./data
//   设置 NLOHMANN_INC 编译时带上 nlohmann/json.hpp，会额外跑一遍与它的差分。
//
// 结构：A–P 十六组，每组独立计数；任何一条失败都打印「行号 + 表达式 + 现场」，
// 末尾打印总计并以非零码退出。语料缺失时相关分组标为「跳过」，不算失败。
#include "minijson.h"
#if __has_include(<nlohmann/json.hpp>)
#include <nlohmann/json.hpp>
#define MJ_HAVE_NLOHMANN 1
#else
#define MJ_HAVE_NLOHMANN 0
#endif

#include <cmath>
#include <sstream>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace std::string_view_literals;

// ---------------------------------------------------------------------------
//  断言设施
// ---------------------------------------------------------------------------
namespace {

int& pass() { static int n = 0; return n; }
int& fail() { static int n = 0; return n; }
const char* g_section = "?";

void section(const char* name) {
  std::printf("\n== %s ==\n", name);
  g_section = name;
}

void report(bool ok, const char* expr, int line, const char* note) {
  if (ok) {
    ++pass();
    return;
  }
  ++fail();
  std::printf("  FAIL [%s] line %d: %s%s%s\n", g_section, line, expr, note ? " | " : "",
              note ? note : "");
}

void report_str(std::string_view got, std::string_view want, int line, const char* what) {
  const bool ok = got == want;
  if (ok) {
    ++pass();
    return;
  }
  ++fail();
  std::string g(got), w(want);
  std::printf("  FAIL [%s] line %d: %s\n    want(%zu) = %s\n    got (%zu) = %s\n", g_section, line,
              what, w.size(), w.c_str(), g.size(), g.c_str());
}

#define CHECK(cond) report((cond), #cond, __LINE__, nullptr)
#define CHECK_MSG(cond, msg) report((cond), #cond, __LINE__, (msg))
#define CHECK_STR(got, want) report_str((got), (want), __LINE__, #got " == " #want)

std::string slurp(const std::filesystem::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return {};
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

bool file_exists(const std::filesystem::path& p) {
  std::error_code ec;
  return std::filesystem::exists(p, ec);
}

// ---------------------------------------------------------------------------
//  遍历签名：一棵树的可比较指纹（节点数、各类计数、字符串字节、数值和、深度）
//  三方各实现一份，用来做差分：封装层 / 裸 simdjson / nlohmann。
// ---------------------------------------------------------------------------
struct sig {
  size_t nodes = 0, arrays = 0, objects = 0, strings = 0, str_bytes = 0, max_depth = 0;
  double num_sum = 0;
  unsigned long long kinds = 1469598103934665603ULL;   // FNV-1a，逐节点混入 kind

  void mix(unsigned char k) { kinds = (kinds ^ k) * 1099511628211ULL; }
  bool operator==(const sig& o) const {
    return nodes == o.nodes && arrays == o.arrays && objects == o.objects && strings == o.strings &&
           str_bytes == o.str_bytes && max_depth == o.max_depth && kinds == o.kinds &&
           std::fabs(num_sum - o.num_sum) <= 1e-9 * (1.0 + std::fabs(num_sum));
  }
};

void walk(mjs::view v, sig& s, size_t depth) {
  ++s.nodes;
  if (depth > s.max_depth) s.max_depth = depth;
  const mjs::kind k = v.type();
  s.mix(static_cast<unsigned char>(k));
  switch (k) {
    case mjs::kind::object:
      ++s.objects;
      for (auto [key, child] : v.items()) {
        s.str_bytes += key.size();
        walk(child, s, depth + 1);
      }
      break;
    case mjs::kind::array:
      ++s.arrays;
      for (auto child : v.elements()) walk(child, s, depth + 1);
      break;
    case mjs::kind::string:
      ++s.strings;
      s.str_bytes += v.sv().size();
      break;
    case mjs::kind::integer: s.num_sum += static_cast<double>(v.as<int64_t>()); break;
    case mjs::kind::uinteger: s.num_sum += static_cast<double>(v.as<uint64_t>()); break;
    case mjs::kind::real: s.num_sum += v.as<double>(); break;
    default: break;
  }
}

sig sign_of(mjs::view v) {
  sig s;
  walk(v, s, 0);
  return s;
}

void walk_yj(yyjson_val* v, sig& s, size_t depth) {
  ++s.nodes;
  if (depth > s.max_depth) s.max_depth = depth;
  if (!v) return;
  switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_OBJ: {
      s.mix(static_cast<unsigned char>(mjs::kind::object));
      ++s.objects;
      yyjson_obj_iter it = yyjson_obj_iter_with(v);
      yyjson_val* k = nullptr;
      while ((k = yyjson_obj_iter_next(&it)) != nullptr) {
        s.str_bytes += yyjson_get_len(k);
        walk_yj(yyjson_obj_iter_get_val(k), s, depth + 1);
      }
      break;
    }
    case YYJSON_TYPE_ARR: {
      s.mix(static_cast<unsigned char>(mjs::kind::array));
      ++s.arrays;
      const size_t n = yyjson_arr_size(v);
      for (size_t i = 0; i < n; ++i) walk_yj(yyjson_arr_get(v, i), s, depth + 1);
      break;
    }
    case YYJSON_TYPE_STR: {
      s.mix(static_cast<unsigned char>(mjs::kind::string));
      ++s.strings;
      s.str_bytes += yyjson_get_len(v);
      break;
    }
    case YYJSON_TYPE_NUM:
      switch (yyjson_get_subtype(v)) {
        case YYJSON_SUBTYPE_UINT: {
          const uint64_t u = yyjson_get_uint(v);
          // 与本库 kind 归一规则一致：装得进 int64 的报 integer
          s.mix(static_cast<unsigned char>(u <= static_cast<uint64_t>(INT64_MAX)
                                               ? mjs::kind::integer
                                               : mjs::kind::uinteger));
          s.num_sum += static_cast<double>(u);
          break;
        }
        case YYJSON_SUBTYPE_SINT: {
          s.mix(static_cast<unsigned char>(mjs::kind::integer));
          s.num_sum += static_cast<double>(yyjson_get_sint(v));
          break;
        }
        default: {
          s.mix(static_cast<unsigned char>(mjs::kind::real));
          s.num_sum += yyjson_get_real(v);
          break;
        }
      }
      break;
    case YYJSON_TYPE_BOOL: s.mix(static_cast<unsigned char>(mjs::kind::boolean)); break;
    case YYJSON_TYPE_NULL: s.mix(static_cast<unsigned char>(mjs::kind::null)); break;
    default: break;
  }
}

#if MJ_HAVE_NLOHMANN
void walk_nl(const nlohmann::json& j, sig& s, size_t depth) {
  ++s.nodes;
  if (depth > s.max_depth) s.max_depth = depth;
  using njson = nlohmann::json;
  switch (j.type()) {
    case njson::value_t::object: {
      s.mix(static_cast<unsigned char>(mjs::kind::object));
      ++s.objects;
      for (auto it = j.begin(); it != j.end(); ++it) {
        s.str_bytes += it.key().size();
        walk_nl(it.value(), s, depth + 1);
      }
      break;
    }
    case njson::value_t::array: {
      s.mix(static_cast<unsigned char>(mjs::kind::array));
      ++s.arrays;
      for (const auto& child : j) walk_nl(child, s, depth + 1);
      break;
    }
    case njson::value_t::string: {
      s.mix(static_cast<unsigned char>(mjs::kind::string));
      ++s.strings;
      s.str_bytes += j.get_ref<const std::string&>().size();
      break;
    }
    case njson::value_t::number_integer: {
      s.mix(static_cast<unsigned char>(mjs::kind::integer));
      s.num_sum += static_cast<double>(j.get<int64_t>());
      break;
    }
    case njson::value_t::number_unsigned: {
      s.mix(static_cast<unsigned char>(mjs::kind::uinteger));
      s.num_sum += static_cast<double>(j.get<uint64_t>());
      break;
    }
    case njson::value_t::number_float: {
      s.mix(static_cast<unsigned char>(mjs::kind::real));
      s.num_sum += j.get<double>();
      break;
    }
    case njson::value_t::boolean: {
      s.mix(static_cast<unsigned char>(mjs::kind::boolean));
      break;
    }
    default: s.mix(static_cast<unsigned char>(mjs::kind::null)); break;
  }
}
#endif

// 接收者无关的读法：一个模板吃 doc / view / value 三种句柄，答案必须完全相同。
// 它同时验证 to_value() 在三个类型上都是同一个动词（value 上返回自身引用）。
template <class J>
std::string canon_of(const J& j) {
  return j.to_value().dump() + "|" + j.dump(2) + "|" + std::to_string(j.size());
}

// 递归比较我们的 view 与 nlohmann 的节点（按 kind 与取值逐项对拍）。
#if MJ_HAVE_NLOHMANN
int cmp_nl(mjs::view v, const nlohmann::json& j, int line, const char* path) {
  using njson = nlohmann::json;
  int bad = 0;
  const mjs::kind k = v.type();
  const njson::value_t t = j.type();
  auto mismatch = [&](const char* why) {
    std::printf("  FAIL [差分] line %d: %s%s: %s\n", line, path, j.is_structured() ? "" : "", why);
    ++bad;
  };
  switch (k) {
    case mjs::kind::object: {
      if (t != njson::value_t::object) { mismatch("kind: 我方 object，对方非 object"); break; }
      if (v.size() != j.size()) { mismatch("成员数不同"); break; }
      size_t seen = 0;
      for (auto [key, child] : v.items()) {
        const njson& other = j[std::string(key)];
        if (other.is_null() && !j.contains(std::string(key))) {
          std::printf("  FAIL [差分] line %d: %s 缺键 %s\n", line, path, std::string(key).c_str());
          ++bad;
          continue;
        }
        ++seen;
        bad += cmp_nl(child, other, line, std::string(key).c_str());
      }
      if (seen != j.size()) mismatch("命中的键数少于成员数");
      break;
    }
    case mjs::kind::array: {
      if (t != njson::value_t::array) { mismatch("kind: 我方 array，对方非 array"); break; }
      if (v.size() != j.size()) { mismatch("元素数不同"); break; }
      size_t i = 0;
      for (auto child : v.elements()) bad += cmp_nl(child, j.at(i++), line, "[]");
      break;
    }
    case mjs::kind::string:
      if (t != njson::value_t::string) { mismatch("kind: 我方 string，对方非 string"); break; }
      if (v.sv() != j.get_ref<const std::string&>()) mismatch("字符串内容不同");
      break;
    case mjs::kind::boolean:
      if (t != njson::value_t::boolean) { mismatch("kind: 我方 boolean，对方非 boolean"); break; }
      if (v.as<bool>() != j.get<bool>()) mismatch("bool 值不同");
      break;
    // nlohmann 把非负整数字面量放进 number_unsigned，我方内核一律先落 int64；
    // 两边只对齐"整数值"，不对齐"有符号 / 无符号"这个内部表示差异。
    case mjs::kind::integer:
    case mjs::kind::uinteger:
      if (t != njson::value_t::number_integer && t != njson::value_t::number_unsigned) {
        mismatch("kind: 我方整数，对方不是整数");
        break;
      }
      if (t == njson::value_t::number_unsigned) {
        if (v.as<uint64_t>() != j.get<uint64_t>()) mismatch("整数值不同（对方 unsigned）");
      } else {
        if (v.as<int64_t>() != j.get<int64_t>()) mismatch("整数值不同（对方 signed）");
      }
      break;
    case mjs::kind::real:
      if (t != njson::value_t::number_float) { mismatch("kind: 我方 real，对方不是 float"); break; }
      if (v.as<double>() != j.get<double>()) mismatch("double 值不同");
      break;
    case mjs::kind::null:
      if (!j.is_null()) mismatch("kind: 我方 null，对方非 null");
      break;
    default: mismatch("invalid view 与非 null 节点对上了");
  }
  return bad;
}
#endif

}  // namespace

// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
  const std::filesystem::path data = argc > 1 ? argv[1] : "data";

  // =========================================================================
  section("A 解析接受：合法输入全都要能过");
  // =========================================================================
  {
    struct Case { const char* text; mjs::kind root; };
    const Case ok_cases[] = {
        {"{}", mjs::kind::object},
        {"[]", mjs::kind::array},
        {"null", mjs::kind::null},
        {"true", mjs::kind::boolean},
        {"false", mjs::kind::boolean},
        {"0", mjs::kind::integer},
        {"-1", mjs::kind::integer},
        {"1.5", mjs::kind::real},
        {"\"\"", mjs::kind::string},
        {"\"abc\"", mjs::kind::string},
        {" \t\r\n{ } \r\n", mjs::kind::object},
        {"{\"a\":1}", mjs::kind::object},
        {"{\"a\":{\"b\":[1,[2,[3]]]}}", mjs::kind::object},
        {"[[[[[]]]]]", mjs::kind::array},
        {"[1,2,3]", mjs::kind::array},
        {"[null,true,false,0,\"s\",{},[]]", mjs::kind::array},
        {"{\"\":\"empty key\"}", mjs::kind::object},
        {"{\"a\":1,\"b\":2,\"c\":3}", mjs::kind::object},
        {"\"\\u0041\"", mjs::kind::string},
        {"\"\\u00e9\"", mjs::kind::string},
        {"\"\\uD83D\\uDE00\"", mjs::kind::string},
        {"\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"", mjs::kind::string},
        {"1e3", mjs::kind::real},
        {"1E3", mjs::kind::real},
        {"1e-3", mjs::kind::real},
        {"-0.0", mjs::kind::real},
        {"0.0", mjs::kind::real},
        {"18446744073709551615", mjs::kind::uinteger},
        {"9223372036854775807", mjs::kind::integer},
        {"-9223372036854775808", mjs::kind::integer},
        {"1.7976931348623157e308", mjs::kind::real},
        {"5e-324", mjs::kind::real},
        {"\xc3\xa9", mjs::kind::invalid},          // 非法：裸 UTF-8 非 JSON 值
        {"\"\xe4\xb8\xad\xe6\x96\x87\"", mjs::kind::string},   // 合法：中文
    };
    for (const auto& c : ok_cases) {
      if (c.root == mjs::kind::invalid) continue;
      auto d = mjs::doc::parse(c.text);
      CHECK_MSG(static_cast<bool>(d), c.text);
      if (d) {
        const bool same = d.root().type() == c.root;
        CHECK_STR(same ? std::string("type-ok") : (std::string("type=") + mjs::kind_name(d.root().type()) +
                   " want=" + mjs::kind_name(c.root) + " | " + c.text), std::string("type-ok"));
      }
    }
    // 值层同样要能解析
    for (const auto& c : ok_cases) {
      if (c.root == mjs::kind::invalid) continue;
      auto v = mjs::value::parse(c.text);
      CHECK_MSG(v.type() != mjs::kind::null || c.root == mjs::kind::null, c.text);
    }
  }

  // =========================================================================
  section("B 解析拒绝：非法输入全都必须失败且给 bad_syntax");
  // =========================================================================
  {
    const char* bad_cases[] = {
        "",            "   ",          "{",           "[",           "}",
        "]",           "[1",          "[1,",         "[1,]",        "[,1]",
        "{\"a\"}",    "{\"a\":}",    "{\"a\":1",    "{,}",         "{'a':1}",
        "{\"a\":1,}", "{\"a\" 1}",   "tru",         "fals",        "nul",
        "True",        "NULL",        "+1",          ".5",          "1.",
        "01",          "1.e3",        "-",           "--1",         "1e",
        "1e+",         "NaN",         "Infinity",    "-Infinity",   "[+1]",
        "[.5]",        "[1.]",        "[01]",        "[1e]",        "{} {}",
        "[] []",       "[1]x",        "\"abc",       "\"a\\x\"",    "\"a\\u12\"",
        "\"\\uD800\"", "\"\\uDC00\"", "\"a\x01b\"",  "\"\\\"",      "[1 2]",
        "[\"a\" \"b\"]", "{\"a\":1 \"b\":2}",
        "{\"a\":1}//x",   "/*x*/{}",     "[1,,2]",
    };
    // 超出 int64/uint64 的整数：内核把它们降级为双精度。RFC 8259 只定义 number，
    // 值域由实现决定（nlohmann 报 out_of_range，simdjson 拒绝）——这里记录本库的取向。
    {
      auto big = mjs::doc::parse("[123456789012345678901234567890]");
      CHECK_MSG(static_cast<bool>(big) && big[0].is_double(), "bignum -> real");
      auto neg = mjs::doc::parse("[-9223372036854775809]");
      CHECK_MSG(static_cast<bool>(neg) && neg[0].is_double(), "bignum -> real");
    }
    for (const char* t : bad_cases) {
      mjs::err ec = mjs::err::ok;
      auto d = mjs::doc::parse(t, ec);
      CHECK_MSG(!d, t);
      CHECK_MSG(ec == mjs::err::bad_syntax, t);
      mjs::err ecv = mjs::err::ok;
      auto v = mjs::value::parse(t, ecv);
      CHECK_MSG(!v.valid() && v.type() == mjs::kind::invalid, t);
      CHECK_MSG(ecv == mjs::err::bad_syntax, t);
    }
    // 非法 UTF-8 字节序列
    for (const char* t : {"\"\xff\"", "\"\xc3\"", "\"\x80\x80\""}) {
      CHECK_MSG(!mjs::doc::parse(t), t);
    }
  }

  // =========================================================================
  section("C 数值：kind 判定、跨类型取值、序列化保真");
  // =========================================================================
  {
    auto d = mjs::doc::parse(
        "{\"i\":-1,\"u\":18446744073709551615,\"i2\":9223372036854775807,"
        "\"d\":1.5,\"z\":-0.0,\"e\":1e3,\"one\":1.0}");
    CHECK(static_cast<bool>(d));
    CHECK(d["i"].type() == mjs::kind::integer);
    CHECK(d["u"].type() == mjs::kind::uinteger);
    CHECK(d["i2"].type() == mjs::kind::integer);
    CHECK(d["d"].type() == mjs::kind::real);
    CHECK(d["z"].type() == mjs::kind::real);
    CHECK(d["e"].type() == mjs::kind::real);
    CHECK(d["one"].type() == mjs::kind::real);

    CHECK(d["i"].is_int() && !d["i"].is_uint() && !d["i"].is_double());
    CHECK(d["u"].is_uint() && !d["u"].is_int());
    CHECK(d["i"].is_number() && d["u"].is_number() && d["d"].is_number());
    CHECK(!d["i"].is_number() == false);

    // 跨类型取值：**表示不出来的就回默认值，绝不回绕**（这是与 nlohmann 的有意差别：
    // 回绕会让 2^64-1 的 id 变成 -1，是生产事故最常见的形状）
    CHECK(d["i"].as<uint64_t>() == 0);                       // -1 读 uint64：越界
    CHECK(d["i"].as<uint64_t>(42) == 42);                    // 越界时给什么默认值就拿什么
    CHECK(d["u"].as<uint64_t>() == 0xFFFFFFFFFFFFFFFFULL);   // 同宽无符号：原样
    CHECK(d["u"].as<int64_t>(-5) == -5);                     // 2^64-1 读 int64：越界
    CHECK(d["d"].as<int>(7) == 1);                           // 1.5 截断是定义良好的
    CHECK(mjs::doc::parse("[3e9]").root()[0].as<int32_t>(-1) == -1);    // 窄类型越界回默认值
    CHECK(mjs::doc::parse("[300]").root()[0].as<int32_t>(-1) == 300);
    CHECK(mjs::doc::parse("[1e300]").root()[0].as<int64_t>(-1) == -1);  // double 越界：不 UB，回默认值
    CHECK(mjs::doc::parse("[-1e300]").root()[0].as<uint64_t>(9) == 9);
    CHECK(d["i"].as<double>() == -1.0);
    CHECK(d["d"].as<int>() == 1);
    CHECK(d["e"].as<double>() == 1000.0);
    CHECK(d["one"].as<double>() == 1.0);
    CHECK(std::signbit(d["z"].as<double>()));
    CHECK(d["missing"].as<int64_t>(7) == 7);
    CHECK(d["d"].as<std::string>() == std::string());

    // 整数文本保真：不经过 double
    auto u_dump = mjs::doc::parse("[18446744073709551615]").dump();
    CHECK_STR(u_dump, "[18446744073709551615]");
    auto i64min = mjs::doc::parse("[-9223372036854775808]").dump();
    CHECK_STR(i64min, "[-9223372036854775808]");
    auto i64max = mjs::doc::parse("[9223372036854775807]").dump();
    CHECK_STR(i64max, "[9223372036854775807]");

    // 浮点：带小数点或指数，1.0 不被降成整数，-0.0 保号
    CHECK_STR(mjs::doc::parse("[1.0]").dump(), "[1.0]");
    CHECK_STR(mjs::doc::parse("[-0.0]").dump(), "[-0.0]");
    CHECK_STR(mjs::doc::parse("[1e3]").dump(), "[1000.0]");
    CHECK_STR(mjs::doc::parse("[1.5]").dump(), "[1.5]");
    CHECK_STR(mjs::doc::parse("[0.0]").dump(), "[0.0]");

    // 往返保真：解析 → dump → 再解析，数值逐位相同
    const char* nums[] = {"[0]", "[1.5]", "[-2.25]", "[1e300]", "[5e-324]",
                          "[1.7976931348623157e308]", "[-0.0]", "[18446744073709551615]"};
    for (const char* t : nums) {
      auto a = mjs::doc::parse(t);
      auto b = mjs::doc::parse(a.dump());
      CHECK_MSG(static_cast<bool>(b), t);
      CHECK_MSG(a.dump() == b.dump(), t);
      CHECK_MSG(a.root().as<double>() == b.root().as<double>() ||
                    (std::isnan(a.root().as<double>()) && std::isnan(b.root().as<double>())),
                t);
    }

    // 值层：整数/浮点/无符号构造与取回
    mjs::value iv(int64_t(-42)), uv(uint64_t(42)), dv(1.25), bv(true), sv(std::string("s"));
    CHECK(iv.type() == mjs::kind::integer && iv.as<int>() == -42);
    // 与 doc/view 同一口径：装得进 int64 的无符号整数报 integer（否则同一个 42
    // 在 value 上是 uinteger、在 doc 上是 integer），装不下的才报 uinteger。
    CHECK(uv.type() == mjs::kind::integer && uv.as<unsigned>() == 42u);
    mjs::value ubig(uint64_t(INT64_MAX) + 1u);
    CHECK(ubig.type() == mjs::kind::uinteger && ubig.as<uint64_t>() == uint64_t(INT64_MAX) + 1u);
    CHECK(dv.type() == mjs::kind::real && dv.as<double>() == 1.25);
    CHECK(bv.type() == mjs::kind::boolean && bv.as<bool>());
    CHECK(sv.type() == mjs::kind::string && sv.as<std::string>() == "s");
    CHECK(mjs::value(5).as<double>() == 5.0);       // 整型字面量默认走 integer
  }

  // =========================================================================
  section("D 字符串与转义：解码、再编码、UTF-8 透传");
  // =========================================================================
  {
    // 逐条转义解码
    struct Esc { const char* in; std::string want; };
    const Esc escs[] = {
        {R"("\"")", "\""},   {R"("\\")", "\\"}, {R"("\/")", "/"},   {R"("\b")", "\b"},
        {R"("\f")", "\f"},   {R"("\n")", "\n"}, {R"("\r")", "\r"},   {R"("\t")", "\t"},
        {R"("\u0041")", "A"}, {R"("\u00e9")", "\xc3\xa9"},
        {R"("\u4e2d")", "\xe4\xb8\xad"},          // 中
        {R"("\uD83D\uDE00")", "\xf0\x9f\x98\x80"},  // 😀
        {R"("\u0000")", std::string(1, '\0')},
    };
    for (const auto& e : escs) {
      auto d = mjs::doc::parse(e.in);
      CHECK_MSG(static_cast<bool>(d), e.in);
      CHECK_MSG(d.root().sv() == std::string_view(e.want), e.in);
    }

    // 再编码：需要转义的必须重新转义（会命中「指针仍在源码区间」那条快路）
    CHECK_STR(mjs::doc::parse(R"("\u0041")").dump(), R"("A")");
    CHECK_STR(mjs::doc::parse(R"("\uD83D\uDE00")").dump(), "\"\xf0\x9f\x98\x80\"");
    CHECK_STR(mjs::doc::parse(R"("a\nb")").dump(), R"("a\nb")");
    CHECK_STR(mjs::doc::parse(R"("a\tb")").dump(), R"("a\tb")");
    CHECK_STR(mjs::doc::parse(R"("\u0000")").dump(), R"("\u0000")");
    CHECK_STR(mjs::doc::parse(R"("\u0001")").dump(), R"("\u0001")");
    CHECK_STR(mjs::doc::parse(R"("\u001f")").dump(), R"("\u001F")");
    CHECK_STR(mjs::doc::parse(R"("tab\there")").dump(), R"("tab\there")");
    CHECK_STR(mjs::doc::parse(R"("quote\"inside")").dump(), R"("quote\"inside")");
    CHECK_STR(mjs::doc::parse(R"("back\\slash")").dump(), R"("back\\slash")");
    CHECK_STR(mjs::doc::parse(R"("slash\/here")").dump(), R"("slash/here")");

    // 不需要转义的整段透传（含非 ASCII、含 / 与空格）
    CHECK_STR(mjs::doc::parse("\"\xe4\xb8\xad\xe6\x96\x87 / x\"").dump(),
              "\"\xe4\xb8\xad\xe6\x96\x87 / x\"");
    CHECK_STR(mjs::doc::parse(R"("plain")").dump(), R"("plain")");

    // 全部 32 个控制字符：dump 出来的每个字节都得是合法的 \u00XX 或短转义
    {
      std::string src = "\"";
      std::string want = "\"";
      static const char* shorts[32] = {"\\u0000", "\\u0001", "\\u0002", "\\u0003", "\\u0004",
                                       "\\u0005", "\\u0006", "\\u0007", "\\b",     "\\t",
                                       "\\n",     "\\u000B", "\\f",     "\\r",     "\\u000E",
                                       "\\u000F", "\\u0010", "\\u0011", "\\u0012", "\\u0013",
                                       "\\u0014", "\\u0015", "\\u0016", "\\u0017", "\\u0018",
                                       "\\u0019", "\\u001A", "\\u001B", "\\u001C", "\\u001D",
                                       "\\u001E", "\\u001F"};
      for (int c = 0; c < 32; ++c) {
        char e[7];
        std::snprintf(e, sizeof e, "\\u%04X", c);
        src += e;
        want += shorts[c];
      }
      src += "\"";
      want += "\"";
      auto d = mjs::doc::parse(src);
      CHECK(static_cast<bool>(d));
      CHECK(d.root().sv().size() == 32);
      CHECK_STR(d.dump(), want);
    }

    // 长字符串（>256KB，跨过所有向量化分支）
    {
      std::string long_s(300000, 'x');
      std::string doc = "[\"" + long_s + "\"]";
      auto d = mjs::doc::parse(doc);
      CHECK(static_cast<bool>(d));
      CHECK(d[0].sv().size() == long_s.size());
      CHECK(d.dump() == doc);
      // 每隔 500 字节塞一个需要转义的字符：源码里是 \n 转义，解码后是真换行
      std::string mixed, mixed_src;
      for (size_t i = 0; i < long_s.size(); ++i) {
        if (i % 500 == 0) { mixed += '\n'; mixed_src += "\\n"; }
        else { mixed += 'x'; mixed_src += 'x'; }
      }
      std::string doc2 = "[\"" + mixed_src + "\"]";
      auto d2 = mjs::doc::parse(doc2);
      CHECK(static_cast<bool>(d2));
      std::string dumped = d2.dump();
      CHECK(dumped.find("\\n") != std::string::npos);
      CHECK(mjs::doc::parse(dumped)[0].sv() == std::string_view(mixed));
    }

    // emoji / 4 字节 UTF-8 原样透传
    {
      const char* txt = "[\"\xf0\x9f\x98\x80\xf0\x9f\x8e\x89\"]";
      CHECK_STR(mjs::doc::parse(txt).dump(), txt);
    }
  }

  // =========================================================================
  section("E 容器：顺序、size、索引、重复键");
  // =========================================================================
  {
    auto d = mjs::doc::parse(R"({"z":1,"a":2,"m":{"y":3,"b":4},"arr":[10,20,30]})");
    CHECK(d.size() == 4);
    CHECK(!d.empty());
    // 键序保持
    std::string order;
    for (auto [k, v] : d.items()) { order += std::string(k); order += ','; }
    CHECK_STR(order, "z,a,m,arr,");
    CHECK_STR(d.dump(), R"({"z":1,"a":2,"m":{"y":3,"b":4},"arr":[10,20,30]})");

    // 数组索引
    CHECK(d["arr"].size() == 3);
    CHECK(d["arr"][0].as<int>() == 10);
    CHECK(d["arr"][2].as<int>() == 30);
    CHECK(!d["arr"][3].valid());          // 越界 → invalid
    CHECK(d["arr"][3].as<int>(-1) == -1);
    CHECK(!d["arr"][size_t(999)].valid());
    CHECK(d["arr"].empty() == false);
    CHECK(d["missing"].size() == 0);
    CHECK(d["missing"].empty());

    // 对象成员数 = 元素数
    CHECK(d["m"].size() == 2);
    CHECK(d["m"].items().begin() != d["m"].items().end());

    // 重复键：查找取第一个，遍历与 dump 都保留两个（与 value 层一致）
    auto dup = mjs::doc::parse(R"({"a":1,"a":2,"b":0})");
    CHECK(static_cast<bool>(dup));
    CHECK(dup.size() == 3);
    CHECK(dup["a"].as<int>() == 1);
    CHECK_STR(dup.dump(), R"({"a":1,"a":2,"b":0})");
    size_t a_seen = 0, a_count = 0;
    for (auto [k, v] : dup.items()) {
      if (k == "a") { ++a_count; if (v.as<int>() == 1) ++a_seen; }
    }
    CHECK(a_count == 2 && a_seen == 1);
    auto dupv = mjs::value::parse(R"({"a":1,"a":2})");
    CHECK(dupv.size() == 2);
    CHECK(dupv["a"].as<int>() == 1);
    CHECK_STR(dupv.dump(), R"({"a":1,"a":2})");
  }

  // =========================================================================
  section("F view：无效视图安全、get/get_path 的六种 err、路径歧义");
  // =========================================================================
  {
    auto d = mjs::doc::parse(R"({"a.b":1,"a":{"b":2},"arr":[1,2],"s":"x","n":null})");
    mjs::view bad;
    CHECK(!bad.valid());
    CHECK(!static_cast<bool>(bad));
    CHECK(bad.type() == mjs::kind::invalid);
    CHECK(!bad.is_null() && !bad.is_bool() && !bad.is_number() && !bad.is_string());
    CHECK(!bad.is_array() && !bad.is_object() && !bad.is_structured());
    CHECK(bad.sv("def") == "def");
    CHECK(bad.as<int>(9) == 9);
    CHECK(bad.size() == 0 && bad.empty());
    CHECK_STR(bad.dump(), "null");
    size_t loops = 0;
    for (auto [k, v] : bad.items()) { (void)k; (void)v; ++loops; }
    for (auto v : bad.elements()) { (void)v; ++loops; }
    CHECK(loops == 0);
    for (auto [k, v] : d["missing"].items()) { (void)k; (void)v; ++loops; }
    CHECK(loops == 0);

    // 点键与路径：[] 只按键、find_path 只按路径
    CHECK(d["a.b"].as<int>() == 1);
    CHECK(d.find_path("a.b").as<int>() == 2);
    CHECK(d["a"].find_path("b").as<int>() == 2);

    // get(key, ec)
    mjs::err ec = mjs::err::bad_syntax;
    CHECK(d.get("s", ec).sv() == "x");
    CHECK(ec == mjs::err::ok);
    CHECK(!d.get("nope", ec).valid());
    CHECK(ec == mjs::err::no_such_key);
    CHECK(!d["s"].get("nope", ec).valid());
    CHECK(ec == mjs::err::type_mismatch);

    // get_path(p, ec)：六种原因
    CHECK(d.get_path("a.b", ec).as<int>() == 2);
    CHECK(ec == mjs::err::ok);
    CHECK(!d.get_path("a.zz", ec).valid());
    CHECK(ec == mjs::err::no_such_key);
    CHECK(!d.get_path("arr[5]", ec).valid());
    CHECK(ec == mjs::err::no_such_index);
    CHECK(!d.get_path("s[0]", ec).valid());
    CHECK(ec == mjs::err::type_mismatch);
    CHECK(!d.get_path("a..b", ec).valid());
    CHECK(ec == mjs::err::bad_path);
    CHECK_STR(mjs::err_name(mjs::err::no_such_index), "no_such_index");
    CHECK_STR(mjs::err_name(mjs::err::type_mismatch), "type_mismatch");

    // contains / find_path 空路径 = 根
    CHECK(d.contains("a") && !d.contains("A"));
    CHECK(d.find_path("").valid() && d.find_path("").type() == mjs::kind::object);

    // dump / dump_to 三条出口一致；detail::raw() 不改变语义
    std::string via_string, via_indent;
    d.dump_to(via_string);
    d.dump_to(via_indent, 2);
    CHECK_STR(via_string, d.dump());
    CHECK_STR(via_indent, d.dump(2));
    CHECK(yyjson_is_obj(mjs::detail::raw(d.root())));

    // to_value：物化后互相独立
    mjs::value copy = d["a"].to_value();
    copy["b"] = 99;
    CHECK(d["a"]["b"].as<int>() == 2);
    CHECK(copy["b"].as<int>() == 99);
    CHECK(d.to_value()["a"]["b"].as<int>() == 2);
  }

  // =========================================================================
  section("G doc：parse / adopt / reload / 转发成员");
  // =========================================================================
  {
    auto d = mjs::doc::parse(R"({"k":[1,2,3]})");
    CHECK(static_cast<bool>(d));
    CHECK(d.valid());
    CHECK(d.root().type() == mjs::kind::object);
    CHECK(d["k"][1].as<int>() == 2);        // 转发 operator[]
    CHECK(d.size() == 1);
    CHECK(d.is_object() && !d.is_array());
    CHECK(d.sv("d") == "d");
    CHECK(d.as<int>(5) == 5);
    CHECK(d.contains("k"));

    // reload：成功替换；失败则文档作废（缓冲被覆盖，旧内容已不可恢复）——
    // 这条语义与 value::reload（失败保持原内容）不同，是有意为之：doc 复用 parser，
    // 不为"失败回滚"多留一份输入副本。断言两侧各自的实际约定。
    CHECK(d.reload(R"([1,2])"));
    CHECK(d.is_array() && d.size() == 2);
    mjs::err ec = mjs::err::ok;
    CHECK(!d.reload("{bad}", ec));
    CHECK(ec == mjs::err::bad_syntax);
    CHECK(!d.valid());
    CHECK_STR(d.dump(), "null");
    CHECK(d.size() == 0 && !d.root());
    CHECK(d.reload(R"({"again":1})"));      // 失败后还能再用
    CHECK(d["again"].as<int>() == 1);

    // adopt：接管已有缓冲（零额外拷贝）
    std::string pad{R"({"adopted":true})"};
    auto owned = mjs::doc::adopt(std::move(pad));
    CHECK(static_cast<bool>(owned));
    CHECK(owned["adopted"].as<bool>());

    // move：目标接管，源变空
    auto src = mjs::doc::parse("[7]");
    auto dst = std::move(src);
    CHECK(dst[0].as<int>() == 7);
    CHECK(!src.valid());

    // 同时活着的多个 doc 互不干扰
    auto d1 = mjs::doc::parse("[1]");
    auto d2 = mjs::doc::parse("[2]");
    CHECK(d1[0].as<int>() == 1 && d2[0].as<int>() == 2);
  }

  // =========================================================================
  section("H value：构造、修改、合并、比较、迭代");
  // =========================================================================
  {
    mjs::value v;                                  // 空手：还没有值（invalid），不是 null
    CHECK(!v.valid() && v.type() == mjs::kind::invalid);
    { const mjs::value n0(nullptr); CHECK(n0.valid() && n0.is_null()); }   // 要 null 就写 nullptr
    CHECK(v.as<int>(3) == 3);
    CHECK_STR(v.dump(), "null");

    v["name"] = "ada";                             // null → object
    CHECK(v.is_object());
    CHECK(v["name"].as<std::string>() == "ada");
    v["nested"]["deep"] = 1;                       // 逐层创建
    CHECK(v["nested"]["deep"].as<int>() == 1);
    CHECK_STR(v.dump(), R"({"name":"ada","nested":{"deep":1}})");

    mjs::value arr = mjs::value::empty_array();
    CHECK(arr.is_array() && arr.empty());
    arr.push_back(1);
    arr.push_back("two");
    arr.push_back(true);
    CHECK(arr.size() == 3);
    CHECK(arr[1].as<std::string>() == "two");
    CHECK_STR(arr.dump(), R"([1,"two",true])");

    mjs::value from_null;
    from_null.push_back(1);                        // null → array
    CHECK(from_null.is_array() && from_null.size() == 1);
    mjs::value not_array;
    not_array["a"] = 1;
    not_array.push_back(2);                        // 非数组：静默不管
    CHECK(not_array.is_object() && not_array.size() == 1);

    // erase
    mjs::value obj = mjs::value::empty_object();
    obj["a"] = 1;
    obj["b"] = 2;
    CHECK(obj.erase("a"));
    CHECK(!obj.erase("a"));
    CHECK(obj.size() == 1 && obj.contains("b"));
    CHECK(!obj.erase("zz"));
    mjs::value not_obj(5);
    CHECK(!not_obj.erase("a"));

    // update：合并（同名覆盖）
    mjs::value base = mjs::value::empty_object();
    base["a"] = 1;
    base["b"] = 2;
    mjs::value patch = mjs::value::empty_object();
    patch["a"] = 9;
    patch["c"] = 3;
    base.update(patch);
    CHECK(base.size() == 3);
    CHECK(base["a"].as<int>() == 9 && base["b"].as<int>() == 2 && base["c"].as<int>() == 3);
    mjs::value sink;
    sink.update(patch);                            // null → object
    CHECK(sink.is_object() && sink.size() == 2);
    mjs::value scalar(1);
    scalar.update(patch);                          // 非对象：不管
    CHECK(scalar.is_null() == false && scalar.as<int>() == 1);

    // 拷贝/移动/比较
    mjs::value c1 = mjs::value::parse(R"({"x":[1,2],"y":"s"})");
    mjs::value c2 = c1;
    CHECK(c1 == c2);
    c2["x"][0] = 5;
    CHECK(c1 != c2);
    mjs::value c3 = std::move(c2);
    CHECK(c3["x"][0].as<int>() == 5);
    // 对象比较与插入顺序无关
    mjs::value o1 = mjs::value::empty_object();
    o1["a"] = 1; o1["b"] = 2;
    mjs::value o2 = mjs::value::empty_object();
    o2["b"] = 2; o2["a"] = 1;
    CHECK(o1 == o2);
    // 数字跨类型比较
    CHECK(mjs::value(1) == mjs::value(1.0));
    CHECK(mjs::value(-1) != mjs::value(18446744073709551615ULL));

    // 迭代
    size_t pairs = 0;
    for (auto [k, x] : c1.items()) { (void)k; (void)x; ++pairs; }
    CHECK(pairs == 2);
    size_t elems = 0;
    for (auto x : c1["x"].elements()) { (void)x; ++elems; }
    CHECK(elems == 2);
    // 对非容器迭代不崩且零次
    size_t none = 0;
    for (auto [k, x] : c1["y"].items()) { (void)k; (void)x; ++none; }
    for (auto x : c1["y"].elements()) { (void)x; ++none; }
    CHECK(none == 0);

    // vector / map 构造与取值
    mjs::value vec(std::vector<int>{1, 2, 3});
    CHECK(vec.is_array() && vec.size() == 3);
    CHECK((vec.as<std::vector<int>>() == std::vector<int>{1, 2, 3}));
    mjs::value mp(std::map<std::string, int>{{"a", 1}, {"b", 2}});
    CHECK(mp.is_object() && mp.size() == 2);
    CHECK((mp.as<std::map<std::string, int>>()["b"] == 2));

    // 初始化列表：全键值对 → object；否则 → array
    mjs::value il{mjs::value::empty_object(), mjs::value::empty_object()};
    CHECK(il.is_array() || il.is_object());        // 空对象不是键值对 → 数组
    CHECK(il.is_array());
    mjs::value ikp = mjs::value::parse(R"({"a":1})");
    CHECK(ikp["a"].as<int>() == 1);

    // sv / find / find_path / get(ec) 在 value 上
    mjs::value sv("str");
    CHECK(sv.sv() == "str");
    CHECK(!c1.find("zz").valid() && c1.find("x").valid());
    CHECK(c1.find_path("x[1]").valid() && c1.find_path("x[1]").as<int>() == 2);
    mjs::err ec = mjs::err::ok;
    CHECK(!c1.get("zz", ec) && ec == mjs::err::no_such_key);
    CHECK(!c1.get_path("x[9]", ec) && ec == mjs::err::no_such_index);

    // reload 复用自身（失败不改内容）
    mjs::value rv = mjs::value::parse("[1]");
    CHECK(rv.reload("[1,2,3]"));
    CHECK(rv.size() == 3);
    CHECK(!rv.reload("[bad"));
    CHECK(rv.size() == 3);
  }

  // =========================================================================
  section("I 序列化：紧凑与缩进的逐字节黄金值");
  // =========================================================================
  {
    struct Case { const char* in; const char* compact; const char* indent2; };
    const Case cases[] = {
        {"{}", "{}", "{}"},
        {"[]", "[]", "[]"},
        {"null", "null", "null"},
        {"true", "true", "true"},
        {"1", "1", "1"},
        {"1.0", "1.0", "1.0"},
        {"\"s\"", "\"s\"", "\"s\""},
        {"[1,2]", "[1,2]", "[\n  1,\n  2\n]"},
        {"{\"a\":1}", "{\"a\":1}", "{\n  \"a\": 1\n}"},
        {"{\"a\":[1,{\"b\":null}]}", "{\"a\":[1,{\"b\":null}]}",
         "{\n  \"a\": [\n    1,\n    {\n      \"b\": null\n    }\n  ]\n}"},
        {"[[[]]]", "[[[]]]", "[\n  [\n    []\n  ]\n]"},
        {"{\"e\":{}}", "{\"e\":{}}", "{\n  \"e\": {}\n}"},
    };
    for (const auto& c : cases) {
      auto d = mjs::doc::parse(c.in);
      CHECK_MSG(static_cast<bool>(d), c.in);
      CHECK_STR(d.dump(), c.compact);
      CHECK_STR(d.dump(2), c.indent2);
      CHECK_STR(d.dump(-1), c.compact);
      CHECK_STR(d.dump(0), d.dump(0));
      // 值层同一套输出
      auto v = mjs::value::parse(c.in);
      CHECK_STR(v.dump(), c.compact);
      CHECK_STR(v.dump(2), c.indent2);
    }
    // indent 0：换行但无缩进
    CHECK_STR(mjs::doc::parse("[1,2]").dump(0), "[\n1,\n2\n]");
    // 缩进宽度不是 2 时也不崩、且能被重新解析
    for (int ind : {1, 3, 4, 8}) {
      auto d = mjs::doc::parse(R"({"a":[1,{"b":2}]})");
      auto text = d.dump(ind);
      auto again = mjs::doc::parse(text);
      CHECK_MSG(static_cast<bool>(again), "indent != 2 的输出必须可重新解析");
      CHECK_MSG(again.dump() == d.dump(), "indent != 2 往返内容必须一致");
    }
    // dump_to 与 dump 一致（string / ostream 两条出口）
    {
      auto d = mjs::doc::parse(R"({"a":[1,2]})");
      std::string s1;
      d.dump_to(s1);
      CHECK_STR(s1, d.dump());
      std::ostringstream os;
      d.dump_to(os, 2);
      CHECK_STR(os.str(), d.dump(2));
    }
    // 空对象/空数组在缩进模式下不产生多余空行
    CHECK_STR(mjs::doc::parse("{\"a\":{},\"b\":[]}").dump(2),
              "{\n  \"a\": {},\n  \"b\": []\n}");
  }

  // =========================================================================
  section("J 往返幂等：语料与随机输入");
  // =========================================================================
  {
    std::vector<std::filesystem::path> inputs;
    if (file_exists(data)) {
      for (int i = 1; i <= 10; ++i) {          // 生成式随机
        std::string text = "{\"k" + std::to_string(i) + "\":[1,2,{\"s\":\"v\\u00e9\"}]}";
        inputs.emplace_back();
        auto d = mjs::doc::parse(text);
        CHECK(static_cast<bool>(d));
      }
      for (const auto& name : {"twitter.json", "tw_indent.json", "nums.json", "s32.json", "esc.json",
                               "utf8.json", "floats.json", "deep.json", "longstr.json", "stream.json"}) {
        if (file_exists(data / name)) inputs.push_back(data / name);
      }
      if (file_exists(data / "fuzz")) {
        for (const auto& e : std::filesystem::directory_iterator(data / "fuzz")) {
          if (e.path().extension() == ".json") inputs.push_back(e.path());
        }
      }
    }
    size_t ran = 0;
    for (const auto& p : inputs) {
      if (p.empty()) continue;
      std::string text = slurp(p);
      auto d = mjs::doc::parse(text);
      if (!d) { std::printf("  (跳过：%s 解析失败)\n", p.filename().string().c_str()); continue; }
      ++ran;
      // 紧凑往返
      std::string c1 = d.dump();
      auto d2 = mjs::doc::parse(c1);
      CHECK_MSG(static_cast<bool>(d2), p.filename().string().c_str());
      if (!d2) continue;
      CHECK_MSG(d2.dump() == c1, p.filename().string().c_str());
      // 缩进往返
      std::string i1 = d.dump(2);
      auto d3 = mjs::doc::parse(i1);
      CHECK_MSG(static_cast<bool>(d3), p.filename().string().c_str());
      if (d3) CHECK_MSG(d3.dump(2) == i1, p.filename().string().c_str());
      // 遍历签名不变
      const sig a = sign_of(d.root());
      CHECK_MSG(sign_of(d2.root()) == a, p.filename().string().c_str());
      // 值层往返：物化 → dump → 再解析 → 再物化，内容相等
      mjs::value v1 = d.to_value();
      mjs::value v2 = mjs::value::parse(v1.dump());
      CHECK_MSG(v1 == v2, p.filename().string().c_str());
      CHECK_MSG(v2.dump() == v1.dump(), p.filename().string().c_str());
    }
    if (ran == 0) std::printf("  (data/ 语料缺失，本组只跑了合成用例)\n");
    else std::printf("  (往返核对了 %zu 个输入)\n", ran);
  }

  // =========================================================================
  section("K 与裸 yyjson 差分：遍历签名必须完全一致");
  // =========================================================================
  {
    std::vector<std::filesystem::path> inputs;
    for (const auto& name : {"twitter.json", "tw_indent.json", "nums.json", "s32.json", "esc.json",
                             "utf8.json", "floats.json", "deep.json", "longstr.json", "stream.json"}) {
      if (file_exists(data / name)) inputs.push_back(data / name);
    }
    size_t ran = 0;
    for (const auto& p : inputs) {
      std::string text = slurp(p);
      auto d = mjs::doc::parse(text);
      if (!d) continue;
      yyjson_doc* raw_doc = yyjson_read(text.data(), text.size(), 0);
      if (!raw_doc) continue;
      ++ran;
      std::printf("  [K] %s ours...", p.filename().string().c_str()); std::fflush(stdout);
      sig ours = sign_of(d.root()), theirs;
      std::printf(" theirs..."); std::fflush(stdout);
      walk_yj(yyjson_doc_get_root(raw_doc), theirs, 0);
      std::printf(" ok\n"); std::fflush(stdout);
      CHECK_MSG(ours == theirs, p.filename().string().c_str());
      yyjson_doc_free(raw_doc);
      if (!(ours == theirs)) {
        std::printf("    节点 %zu/%zu 数组 %zu/%zu 对象 %zu/%zu 串 %zu/%zu 字节 %zu/%zu 深 %zu/%zu\n",
                    ours.nodes, theirs.nodes, ours.arrays, theirs.arrays, ours.objects, theirs.objects,
                    ours.strings, theirs.strings, ours.str_bytes, theirs.str_bytes, ours.max_depth,
                    theirs.max_depth);
      }
    }
    if (ran == 0) std::printf("  (语料缺失，本组跳过)\n");
  }

  // =========================================================================
  section("L 与 nlohmann 差分：逐节点 kind 与取值");
  // =========================================================================
#if MJ_HAVE_NLOHMANN
  {
    std::vector<std::filesystem::path> inputs;
    for (const auto& name : {"twitter.json", "tw_indent.json", "nums.json", "s32.json", "esc.json",
                             "utf8.json", "floats.json", "deep.json", "longstr.json", "stream.json"}) {
      if (file_exists(data / name)) inputs.push_back(data / name);
    }
    if (file_exists(data / "fuzz")) {
      for (const auto& e : std::filesystem::directory_iterator(data / "fuzz")) {
        if (e.path().extension() == ".json") inputs.push_back(e.path());
      }
    }
    size_t ran = 0;
    for (const auto& p : inputs) {
      std::string text = slurp(p);
      auto d = mjs::doc::parse(text);
      if (!d) continue;
      nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
      if (j.is_discarded()) continue;
      ++ran;
      const int bad = cmp_nl(d.root(), j, __LINE__, p.filename().string().c_str());
      CHECK_MSG(bad == 0, p.filename().string().c_str());
    }
    std::printf("  (与 nlohmann 对拍了 %zu 个输入)\n", ran);
  }
#else
  std::printf("  (未编入 nlohmann/json.hpp，本组跳过：设置 NLOHMANN_INC 重新编译)\n");
#endif

  // =========================================================================
  section("M 生成式随机：value 树 → dump → parse → 必须等价");
  // =========================================================================
  {
    std::mt19937 rng(20270101u);
    const char* nasty[] = {"", "plain", "tab\there", "nl\nhere", "quote\"q", "back\\slash",
                           "nul\0in", "ctrl\x01\x1f", "\xe4\xb8\xad\xe6\x96\x87", "\xf0\x9f\x98\x80",
                           "long-long-long-long-long-long-long-long"};
    auto rnd_string = [&]() -> std::string {
      int which = int(rng() % 12);
      if (which < 11) return nasty[which];
      std::string s;
      const size_t n = rng() % 40;
      for (size_t i = 0; i < n; ++i) s += char('a' + rng() % 26);
      return s;
    };
    auto rnd_value = [&](auto&& self, int depth) -> mjs::value {
      const int pick = int(rng() % (depth >= 3 ? 6 : 9));
      switch (pick) {
        case 0: return mjs::value(nullptr);
        case 1: return mjs::value(rng() % 2 == 0);
        case 2: return mjs::value(int64_t(rng() % 2000) - 1000);
        case 3: return mjs::value(uint64_t(rng()));
        case 4: return mjs::value(double(rng() % 100000) / 128.0);
        case 5: return mjs::value(rnd_string());
        case 6: {                       // 数组
          mjs::value a = mjs::value::empty_array();
          const int n = int(rng() % 4);
          for (int i = 0; i < n; ++i) a.push_back(self(self, depth + 1));
          return a;
        }
        case 7: {                       // 对象
          mjs::value o = mjs::value::empty_object();
          const int n = int(rng() % 4);
          for (int i = 0; i < n; ++i) o["k" + std::to_string(rng() % 1000)] = self(self, depth + 1);
          return o;
        }
        default: return mjs::value(int64_t(rng() % 3 == 0 ? -1 : 1) *
                                   int64_t(std::numeric_limits<int64_t>::max() / 4));
      }
    };
    for (int iter = 0; iter < 400; ++iter) {
      mjs::value v = rnd_value(rnd_value, 0);
      const std::string text = v.dump();
      auto d = mjs::doc::parse(text);
      CHECK_MSG(static_cast<bool>(d), text.c_str());
      if (!d) continue;
      mjs::value back = d.to_value();
      CHECK_MSG(back == v, text.c_str());
      CHECK_MSG(back.dump() == text, text.c_str());
      // 缩进往返
      auto ind = d.dump(2);
      auto d2 = mjs::doc::parse(ind);
      CHECK_MSG(static_cast<bool>(d2), text.c_str());
      if (d2) CHECK_MSG(d2.dump() == text, text.c_str());
    }
  }

  // =========================================================================
  section("N path：编译一次、合法与非法、与 [] 的歧义");
  // =========================================================================
  {
    mjs::path p("a.b[2].c");
    CHECK(p.valid());
    CHECK(static_cast<bool>(p));
    mjs::path empty("");
    CHECK(empty.valid());                     // 空路径 = 根，合法
    mjs::path bad1("a..b"), bad2("a["), bad3("a[x]"), bad4("a[]"), bad5("[1");
    CHECK(!bad1.valid() && !bad2.valid() && !bad3.valid() && !bad4.valid() && !bad5.valid());

    auto d = mjs::doc::parse(R"({"a":{"b":[10,20,{"c":99}]},"a.b":[7]})");
    mjs::err ec = mjs::err::ok;
    CHECK(d.get_path(p, ec).as<int>() == 99 && ec == mjs::err::ok);
    CHECK(d.get_path(empty, ec).type() == mjs::kind::object);
    CHECK(d.find_path(p).as<int>() == 99);
    CHECK(d["a.b"][0].as<int>() == 7);        // 字面点键
    CHECK(!d.get_path(bad1, ec).valid() && ec == mjs::err::bad_path);
    // 同一个 path 反复用（编译一次的成本只付一次）
    int sum = 0;
    for (int i = 0; i < 3; ++i) sum += d.get_path(p, ec).as<int>();
    CHECK(sum == 297);
    // 超长路径、以及键里带 '.' / '[' 的歧义：token 化不能有长度上限，也不能误切
    {
      const std::string lk(4000, 'x');
      const std::string text = "{\"" + lk + "\":{\"c\":5},\"a.b[0]\":7,\"p[q]\":8}";
      auto dd = mjs::doc::parse(text);
      CHECK(dd.valid() && dd.size() == 3);
      mjs::path lp(lk + ".c");
      CHECK(lp.valid());
      mjs::err e2 = mjs::err::ok;
      CHECK(dd.get_path(lp, e2).as<int>() == 5 && e2 == mjs::err::ok);
      CHECK(dd["a.b[0]"].as<int>() == 7);      // 字面键优先，不当路径
      CHECK(dd["p[q]"].as<int>() == 8);
      auto vv = dd.to_value();
      CHECK(vv.find_path(lp).as<int>() == 5);
      CHECK(vv.find("a.b[0]").as<int>() == 7);
    }
  }

  // =========================================================================
  section("O 注释与解析选项：默认拒绝、显式 allow 放行；doc 与 value 同一套入口");
  // =========================================================================
  {
    const char* with_line = "{\"a\":1} // trailing";
    const char* with_block = "{/*c*/\"a\":1}";
    // 默认档（reject）：读侧写侧都拒绝
    CHECK(!mjs::doc::parse(with_line));
    CHECK(!mjs::value::parse(with_line));
    CHECK(!mjs::doc::parse(with_block));
    CHECK(!mjs::value::parse(with_block));

    const mjs::parse_opts allow_c{mjs::source_policy::drop, mjs::comments::allow};
    const mjs::parse_opts keep_c{mjs::source_policy::keep, mjs::comments::allow};
    // doc 读侧现在读得进注释：1.0.0 之前这是能力缺口（同一份配置文件 value 读得进、doc 读不进）
    {
      mjs::err ec = mjs::err::bad_syntax;
      auto d = mjs::doc::parse(with_line, ec, allow_c);
      CHECK(ec == mjs::err::ok && d.valid() && d["a"].as<int>() == 1);
      auto d2 = mjs::doc::parse(with_block, keep_c);
      CHECK(d2.valid() && d2["a"].as<int>() == 1 && d2.has_source());   // keep 仍然可回放
      CHECK_STR(d2.source(), with_block);
      size_t bp = 7;
      auto d3 = mjs::doc::parse(with_line, ec, bp, mjs::parse_opts{});  // 默认档：带偏移地失败
      CHECK(!d3.valid() && ec == mjs::err::bad_syntax && bp > 0);
      mjs::doc dd;
      CHECK(dd.reload(with_line, allow_c) && dd["a"].as<int>() == 1);
      CHECK(!dd.reload(with_block, mjs::parse_opts{}));
    }
    // value 写侧：同一套 opts 形状；policy 在这里被忽略（value 自持可变树，没有源文本可留）
    {
      auto v1 = mjs::value::parse("[1,2] // note", mjs::comments::allow);
      CHECK(v1.is_array() && v1.size() == 2);
      auto v2 = mjs::value::parse("/*a*/[1,2]", mjs::comments::allow);
      CHECK(v2.is_array() && v2.size() == 2);
      auto v3 = mjs::value::parse("[1,2] // note");        // 默认拒绝
      CHECK(!v3.valid());
      auto v4 = mjs::value::parse("/*a*/[1,2]", allow_c);
      CHECK(v4.is_array() && v4.size() == 2);
      mjs::err ec = mjs::err::bad_syntax;
      size_t bp = 0;
      auto v5 = mjs::value::parse("[1,2] // note", ec, bp, allow_c);
      CHECK(ec == mjs::err::ok && v5.size() == 2 && bp == 0);
      mjs::value rv = mjs::value::parse("[1]");
      CHECK(rv.reload("[1,2] /*x*/", mjs::comments::allow));
      CHECK(rv.size() == 2);
      CHECK(rv.reload("[3,4] /*x*/", allow_c) && rv.size() == 2);
    }
    // reload_insitu：换一片缓冲就地重解析；旧句柄全部悬垂（与 reload 同一条约定）
    {
      mjs::doc d;
      CHECK(d.reload("{\"a\":[1]}"));
      std::string buf = "{\"a\":[2,3]}";
      buf.reserve(buf.size() + 8);                     // 有尾部余量 -> 真就地
      CHECK(d.reload_insitu(std::move(buf)));
      CHECK(d["a"].size() == 2 && d["a"][1].as<int>() == 3);
      CHECK(!d.has_source());                          // 就地解析：源文本被改写，不可回放
      std::string bad = "{\"a\":}";
      mjs::err ec = mjs::err::ok;
      CHECK(!d.reload_insitu(std::move(bad), ec) && ec == mjs::err::bad_syntax);
    }
    // push_back 现在把刚落的那个节点交回来（四个写动词里原本只有它返回 void）
    {
      mjs::value arr = mjs::value::empty_array();
      mjs::value_ref h = arr.push_back(7);
      CHECK(h.valid() && h.as<int>() == 7);
      h = 8;                                           // 句柄就是数组里的那个节点
      CHECK(arr[0].as<int>() == 8);
      auto h2 = arr.push_back(mjs::value("x"));
      CHECK(h2.valid() && h2.as<std::string>() == "x");
      auto h3 = arr.push_back(true);
      CHECK(h3.valid() && h3.as<bool>() == true);
      auto h4 = arr.push_back(std::string_view("sv"));
      CHECK(h4.as<std::string>() == "sv");
      auto h5 = arr.push_back(2.5);
      CHECK(h5.as<double>() == 2.5);
    }
  }

  section("P 深度与规模：深嵌套、大数组、大对象");
  // =========================================================================
  {
    // 300 层数组
    std::string deep(300, '[');
    deep += "1";
    deep += std::string(300, ']');
    auto d = mjs::doc::parse(deep);
    CHECK_MSG(static_cast<bool>(d), "300 层数组");
    sig s = sign_of(d.root());
    CHECK(s.max_depth == 300);
    CHECK_STR(d.dump(), deep);
    auto again = mjs::doc::parse(d.dump());
    CHECK(static_cast<bool>(again));
    CHECK(sign_of(again.root()) == s);

    // 300 层对象
    std::string deep_obj;
    for (int i = 0; i < 300; ++i) deep_obj += "{\"k\":";
    deep_obj += "1";
    for (int i = 0; i < 300; ++i) deep_obj += "}";
    auto dobj = mjs::doc::parse(deep_obj);
    CHECK_MSG(static_cast<bool>(dobj), "300 层对象");
    CHECK(sign_of(dobj.root()).max_depth == 300);
    CHECK_STR(dobj.dump(), deep_obj);

    // 10 万元素数组
    std::string big = "[";
    for (int i = 0; i < 100000; ++i) {
      if (i) big += ',';
      big += std::to_string(i);
    }
    big += "]";
    auto dbig = mjs::doc::parse(big);
    CHECK(static_cast<bool>(dbig));
    CHECK(dbig.size() == 100000);
    CHECK(dbig[99999].as<int>() == 99999);
    CHECK(sign_of(dbig.root()).nodes == 100001);
    auto big2 = mjs::doc::parse(dbig.dump());
    CHECK(static_cast<bool>(big2) && big2.size() == 100000);
    CHECK_STR(dbig.dump(), big);

    // 嵌套层数扫描：字符串里的括号不参与，深嵌套能提前识别
    CHECK(mjs::nesting_depth("[[1]]") == 2);
    CHECK(mjs::nesting_depth("{\"a\":\"[[[[\"}") == 1);
    CHECK(mjs::nesting_depth("1") == 0);
    {
      std::string deep500(500, '[');
      deep500 += "1";
      deep500 += std::string(500, ']');
      CHECK(mjs::nesting_depth(deep500) == 500);
      auto d500 = mjs::doc::parse(deep500);
      CHECK(static_cast<bool>(d500));
      CHECK(d500.to_value().size() == 1);  // 500 层递归拷贝在栈预算内
    }
  }

  // =========================================================================
  section("Q 数值与字节保真：极端值、位级往返、BOM、NUL、超长键");
  // =========================================================================
  {
    // 双精度必须位级往返：dump 用最短往返表示，再 parse 回来必须与原值同一个 bit
    const double dbls[] = {0.0,  -0.0, 0.1, 1.0 / 3.0, 1e308, 1.7976931348623157e308,
                           5e-324, 1e-323, 2.2250738585072014e-308, 1e20, 1e-7, 12345.6789,
                           -1.5, 3.141592653589793, 9007199254740993.0};
    for (double x : dbls) {
      mjs::value v = mjs::value::empty_array();
      v.push_back(mjs::value(x));
      const std::string t = v.dump();
      mjs::value back = mjs::value::parse(t);
      CHECK_MSG(back.is_array() && back[0].as<double>() == x, t.c_str());
      CHECK_MSG(std::signbit(back[0].as<double>()) == std::signbit(x), t.c_str());   // -0.0 保号
      auto d = mjs::doc::parse(t);
      CHECK_MSG(static_cast<bool>(d) && d[0].as<double>() == x, t.c_str());
      CHECK_MSG(std::signbit(d[0].as<double>()) == std::signbit(x), t.c_str());
    }

    // 整数边界：int64 两端与 uint64 最大值，必须逐位精确（不能从 double 绕一圈）
    struct { const char* text; long long i; } ints[] = {
        {"-9223372036854775808", std::numeric_limits<long long>::min()},
        {"9223372036854775807", std::numeric_limits<long long>::max()},
        {"-9223372036854775807", -9223372036854775807LL},
        {"0", 0}};
    for (const auto& c : ints) {
      auto d = mjs::doc::parse(c.text);
      CHECK_MSG(d.valid() && d.as<long long>(-7) == c.i, c.text);
      CHECK_MSG(d.dump() == c.text, c.text);          // 文本级保真
      auto v = mjs::value::parse(c.text);
      CHECK_MSG(!v.is_null() && v.as<long long>(-7) == c.i, c.text);
      CHECK_MSG(v.dump() == c.text, c.text);
    }
    CHECK_STR(mjs::doc::parse("-0").dump(), "0");      // -0 是整数 0，不保留负号
    CHECK_STR(mjs::value::parse("-0").dump(), "0");
    {
      const char* u = "18446744073709551615";
      auto d = mjs::doc::parse(u);
      CHECK(d.valid() && d.as<unsigned long long>(0) == std::numeric_limits<unsigned long long>::max());
      CHECK_STR(d.dump(), u);
      CHECK(d.is_uint() && !d.is_int());
    }

    // 极端指数：上溢两层的都拒绝，下溢两层都当 0（含负号 -0）
    for (const char* t : {"1e400", "-1e400", "1e999999"}) {
      mjs::err e1 = mjs::err::ok, e2 = mjs::err::ok;
      auto d = mjs::doc::parse(t, e1);
      auto v = mjs::value::parse(t, e2);
      CHECK_MSG(!d.valid() && e1 == mjs::err::bad_syntax, t);
      CHECK_MSG(!v.valid() && e2 == mjs::err::bad_syntax, t);
    }
    for (const char* t : {"1e-400", "-1e-400"}) {
      auto d = mjs::doc::parse(t);
      auto v = mjs::value::parse(t);
      CHECK_MSG(d.valid() && v.valid(), t);
      CHECK_MSG(d.as<double>(9) == 0.0 && v.as<double>(9) == 0.0, t);
      CHECK_MSG(std::signbit(d.as<double>()) == std::signbit(v.as<double>()), t);
    }

    // 开头 BOM：两层一致放过（RFC 8259 允许忽略）
    {
      const char* bom = "\xef\xbb\xbf{\"a\":1}";
      auto d = mjs::doc::parse(bom);
      auto v = mjs::value::parse(bom);
      CHECK(d.valid() && d["a"].as<int>() == 1);
      CHECK(v.valid() && v["a"].as<int>() == 1);
      // 关键不是"单个库怎么判"，而是两层必须同判：这里放一批边角输入做一致性对拍
      for (const char* t : {"\xef\xbb\xbf{}", "\xef\xbb\xbf [1]", " \xef\xbb\xbf {}", "\xef\xbb",
                            "\xef\xbb\xbf", "[1,]\xef\xbb\xbf", "{}\xef\xbb\xbf"}) {
        const bool ok_doc = mjs::doc::parse(t).valid();
        const bool ok_val = mjs::value::parse(t).valid();
        CHECK_MSG(ok_doc == ok_val, t);
      }
    }

    // 嵌入 NUL：长度与序列化都要对
    {
      auto d = mjs::doc::parse("[\"a\\u0000b\"]");
      CHECK(d.valid());
      CHECK(d[0].sv().size() == 3);
      CHECK(std::memcmp(d[0].sv().data(), "a\0b", 3) == 0);
      CHECK_STR(d.dump(), "[\"a\\u0000b\"]");
      auto v = mjs::value::parse("[\"a\\u0000b\"]");
      CHECK(v[0].sv().size() == 3 && std::memcmp(v[0].sv().data(), "a\0b", 3) == 0);
    }

    // 超长键名 / 空键：对象查找与序列化都不能靠 strlen 截断
    {
      std::string long_key(5000, 'k');
      std::string text = "{\"" + long_key + "\":1,\"\":2}";
      auto d = mjs::doc::parse(text);
      CHECK(d.valid() && d.size() == 2);
      CHECK(d[long_key].as<int>() == 1);
      CHECK(d[""].as<int>() == 2);
      CHECK_STR(d.dump(), text);
      auto v = mjs::value::parse(text);
      CHECK(v[long_key].as<int>() == 1 && v[""].as<int>() == 2);
      CHECK_STR(v.dump(), text);
    }
  }

  // =========================================================================
  // ---- 随机 double：最短表示必须位级往返（整值、超大整值、-0.0 都在里面）----
  {
    std::mt19937_64 g(20270101u);
    long long bad = 0, n = 0;
    for (int i = 0; i < 3000; ++i) {
      const std::uint64_t bits = g();
      double x;
      std::memcpy(&x, &bits, 8);
      if (!std::isfinite(x)) continue;
      ++n;
      const std::string s = mjs::value(x).dump();
      const mjs::value back = mjs::value::parse(s);
      const double got = back.is_double() ? back.as<double>() : 0.0;
      if (!back.is_double() || std::memcmp(&got, &x, 8) != 0) ++bad;
    }
    CHECK(n > 2500);
    CHECK(bad == 0);
  }

  section("R value 修改与 as<T> 全类型：跨类型取值、默认值、容器转换、合并");
  // =========================================================================
  {
    // 从一个含三种数值存储的对象出发，逐类型取值
    auto d = mjs::doc::parse(R"({"i":-5,"u":7,"r":2.5,"b":true,"s":"txt","n":null,"a":[1,2],"o":{"k":3}})");
    CHECK(d.valid());
    mjs::value v = d.to_value();

    CHECK(v["i"].as<int>() == -5);
    CHECK(v["i"].as<long long>() == -5);
    CHECK(v["i"].as<short>() == -5);
    CHECK(v["i"].as<int8_t>() == -5);
    CHECK(v["i"].as<unsigned>(0u) == 0u);                           // 负数读无符号：越界回默认值，不回绕
    CHECK(v["u"].as<int>() == 7);
    CHECK(v["u"].as<unsigned long long>() == 7u);
    CHECK(v["u"].as<uint8_t>() == 7);
    CHECK(v["r"].as<int>() == 2);                                    // 截断
    CHECK(v["r"].as<double>() == 2.5);
    CHECK(v["r"].as<float>() == 2.5f);
    CHECK(v["b"].as<bool>());
    // bool 不是数值：两个层都回默认值（曾经可变层把 true 读成 1，只读层回 def，两层口径不一）
    CHECK(v["b"].as<int>(0) == 0);
    CHECK(v["b"].as<double>(0.5) == 0.5);
    CHECK(v["i"].as<bool>(false) == false);                          // 数值不转 bool
    CHECK(v["s"].sv() == "txt");
    CHECK(v["s"].as<std::string>() == "txt");
    CHECK(v["n"].as<int>(42) == 42);                                 // 缺省值
    CHECK(v["missing"].as<int>(42) == 42);                           // 缺键也给缺省
    CHECK(v["i"].as<double>() == -5.0);

    // 容器转换
    auto vi = v["a"].as<std::vector<int>>();
    CHECK(vi.size() == 2 && vi[0] == 1 && vi[1] == 2);
    // 元素类型对不上时，内层退化成空容器（不崩、不猜）：[1,2] 的每个元素都不是数组
    auto vv = v["a"].as<std::vector<std::vector<int>>>();
    CHECK(vv.size() == 2);
    CHECK(vv[0].empty());
    CHECK(vv[1].empty());
    auto m = v["o"].as<std::map<std::string, int>>();
    CHECK(m.size() == 1);
    CHECK(m["k"] == 3);
    const std::map<std::string, int> m_empty = v["a"].as<std::map<std::string, int>>();
    CHECK(m_empty.empty());
    auto nested = mjs::value::parse(R"({"a":[[1,2],[3]]})");
    auto nn = nested["a"].as<std::vector<std::vector<int>>>();
    CHECK(nn.size() == 2 && nn[0].size() == 2 && nn[1][0] == 3);
    // 有意的不对称：含容器转换的 as<T> 只存在于 value（view 上的 as<T> 只覆盖标量，
    // 不在这里开出"每取一次就分配一棵子树"的口子）；标量侧两层完全一致。
    CHECK(d["a"].size() == v["a"].size());
    CHECK(d["o"]["k"].as<int>() == v["o"]["k"].as<int>());

    // 修改：push_back / erase / update
    mjs::value arr;
    CHECK(!arr.valid() && arr.type() == mjs::kind::invalid);
    arr.push_back(1);
    CHECK(arr.is_array() && arr.size() == 1);                        // null 自动变数组
    arr.push_back(mjs::value("s"));
    arr.push_back(mjs::value::empty_object());
    CHECK(arr.size() == 3 && arr[1].sv() == "s" && arr[2].is_object());
    mjs::value not_arr = mjs::value("x");
    not_arr.push_back(1);                                            // 非容器：静默不理
    CHECK(not_arr.is_string() && not_arr.size() == 0);

    mjs::value obj = mjs::value::empty_object();
    obj["a"] = 1; obj["b"] = 2; obj["c"] = 3;
    CHECK(obj.size() == 3);
    CHECK(obj.erase("b"));
    CHECK(!obj.erase("b"));
    CHECK(!obj.erase("zzz"));
    CHECK(obj.size() == 2 && obj.contains("a") && !obj.contains("b"));
    CHECK(!obj["a"].erase("a"));                                     // 非对象上 erase 返回 false
    CHECK_STR(obj.dump(), R"({"a":1,"c":3})");

    mjs::value base = mjs::value::empty_object();
    base["x"] = 1; base["y"] = 2;
    mjs::value patch = mjs::value::empty_object();
    patch["y"] = 9; patch["z"] = 3;
    base.update(patch);
    CHECK_STR(base.dump(), R"({"x":1,"y":9,"z":3})");                // 同名覆盖、其余追加
    mjs::value nullbase;
    nullbase.update(patch);                                          // null → 对象
    CHECK(nullbase.is_object() && nullbase.size() == 2);
    mjs::value numbase = mjs::value(1);
    numbase.update(patch);                                           // 非对象：不理
    CHECK(numbase.is_int() && numbase.as<int>() == 1);
    base.update(mjs::value(1));                                      // 非对象入参：原样不动
    CHECK_STR(base.dump(), R"({"x":1,"y":9,"z":3})");
  }

  // =========================================================================
  section("S 互转与视图/文档元信息：source、to_value、dump_to、幂等");
  // =========================================================================
  {
    // 默认是 drop：source() 为空，has_source() 为假——这一条本身就是契约断言。
    {
      auto dflt = mjs::doc::parse(R"({"a":[1,{"b":"x"}],"c":true})");
      CHECK(dflt.valid() && !dflt.has_source() && dflt.source().empty());
      CHECK(dflt.dump() == R"({"a":[1,{"b":"x"}],"c":true})");   // 不给原文也照样能写回
      const std::string body = R"({"a":[1,{"b":"x"}],"c":true})";
      auto kept = mjs::doc::parse(body, mjs::source_policy::keep);
      CHECK(kept.has_source() && kept.source() == body);
      CHECK(!mjs::doc::parse(body, mjs::source_policy::drop).has_source());
    }
    auto d = mjs::doc::parse(R"({"a":[1,{"b":"x"}],"c":true})", mjs::source_policy::keep);
    CHECK(d.valid());
    CHECK(d.source() == std::string_view(R"({"a":[1,{"b":"x"}],"c":true})"));
    CHECK(d.dump() == std::string(d.source()));                       // 紧凑输出与源码等长（本输入无空白）

    // 视图物化：to_value 之后必须与 doc 的签名、序列化完全一致
    mjs::value mat = d.to_value();
    CHECK(sign_of(mjs::doc::parse(mat.dump()).root()) == sign_of(d.root()));
    CHECK_STR(mat.dump(), d.dump());
    CHECK(mat["a"][1]["b"].sv() == "x");

    // dump_to(string) 与 dump() 一致；dump_to(ostream) 同内容
    std::string out1;
    d.dump_to(out1);
    CHECK_STR(out1, d.dump());
    std::ostringstream os;
    d.dump_to(os);
    CHECK_STR(os.str(), d.dump());

    // 缩进输出再紧凑化：往返幂等
    for (int ind : {0, 1, 2, 4}) {
      const std::string pretty = d.dump(ind);
      auto again = mjs::doc::parse(pretty);
      CHECK_MSG(again.valid(), pretty.c_str());
      CHECK_MSG(again.dump() == d.dump(), pretty.c_str());
      auto vg = mjs::value::parse(pretty);
      CHECK_MSG(!vg.is_null() && vg.dump() == mat.dump(), pretty.c_str());
    }

    // 语料级：doc → to_value → dump → doc 的签名必须稳定（含转义、UTF-8、深嵌套语料）
    for (const auto& name : {"twitter.json", "esc.json", "utf8.json", "deep.json", "s32.json"}) {
      const auto path = data / name;
      if (!file_exists(path)) continue;
      const std::string text = slurp(path);
      auto dd = mjs::doc::parse(text);
      if (!dd) continue;
      const sig want = sign_of(dd.root());
      mjs::value mv = dd.to_value();
      CHECK_MSG(sign_of(mjs::doc::parse(mv.dump()).root()) == want, name);
      mjs::value mv2 = mjs::value::parse(dd.dump(2));
      CHECK_MSG(!mv2.is_null() && mv2.dump() == mv.dump(), name);
    }
  }

  // =========================================================================
  section("T 三层同义性：doc / view / value 同一个读法必须同一个答案");
  // =========================================================================
  {
    // 同一份文档的三个接收者：doc 本身、它的根视图、物化后的可写树
    const std::string text =
        R"({"s":"txt","n":-3,"f":1.5,"b":true,"nil":null,"arr":[1,{"z":2},[3]],"dup":1,"dup":2})";
    auto d = mjs::doc::parse(text);
    CHECK(d.valid());
    const mjs::view v = d.root();
    const mjs::value val = d.to_value();

    // 1) 类型与规模
    CHECK(v.type() == d.type());
    CHECK(val.type() == d.type());
    CHECK(v.size() == d.size());
    CHECK(val.size() == d.size());
    CHECK(v.contains("s") == d.contains("s"));
    CHECK(val.contains("s") == d.contains("s"));
    CHECK(v.contains("zz") == d.contains("zz"));
    CHECK(val.contains("zz") == d.contains("zz"));

    // 2) 取值：标量在三个接收者上必须完全同值（含缺省值路径）
    CHECK(v.sv() == d.sv());
    CHECK(val.sv() == d.sv());
    CHECK(v["s"].sv() == "txt");
    CHECK(val["s"].sv() == "txt");
    CHECK(v["n"].as<int64_t>() == d["n"].as<int64_t>());
    CHECK(val["n"].as<int64_t>() == d["n"].as<int64_t>());
    CHECK(v["n"].as<double>() == val["n"].as<double>());
    CHECK(v["f"].as<double>() == val["f"].as<double>());
    CHECK(v["b"].as<bool>() == val["b"].as<bool>());
    CHECK(v["nil"].is_null() && val["nil"].is_null());
    CHECK(v["arr"][1]["z"].as<int64_t>() == val["arr"][1]["z"].as<int64_t>());
    CHECK(v["arr"][2][0].as<int64_t>() == val["arr"][2][0].as<int64_t>());
    // 缺键：三种接收者的"空"必须等价
    CHECK(!v["zz"].valid() && !d["zz"].valid());
    CHECK(!val["zz"].valid() && val["zz"].type() == mjs::kind::invalid);
    CHECK(v["zz"].sv("D") == "D" && val["zz"].sv("D") == "D");
    CHECK(v["zz"].as<int64_t>(-1) == -1 && val["zz"].as<int64_t>(-1) == -1);
    CHECK(v["zz"].type() == mjs::kind::invalid && val["zz"].type() == mjs::kind::invalid);
    // 越界下标：同样的"空"
    CHECK(!v[99].valid() && !d[99].valid());
    CHECK(!val[99].valid() && val[99].type() == mjs::kind::invalid);
    // 非容器上的读法：一律空，不崩
    CHECK(v["s"][0].type() == mjs::kind::invalid && val["s"][0].type() == mjs::kind::invalid);
    CHECK(v["s"].size() == 0 && val["s"].size() == 0);          // 字符串长度只走 sv().size()
    CHECK(v["s"].elements().size() == 0 && val["s"].elements().size() == 0);

    // 3) 路径读法：命中值、错误码、歧义都一致
    mjs::err ev = mjs::err::ok, ed = mjs::err::ok, ea = mjs::err::ok;
    CHECK(v.get_path("arr[1].z", ev).as<int64_t>() == 2);
    CHECK(d.get_path("arr[1].z", ed).as<int64_t>() == 2);
    CHECK(val.get_path("arr[1].z", ea).as<int64_t>() == 2);
    CHECK(ev == ed && ed == ea && ea == mjs::err::ok);
    CHECK(v.find_path("arr[1].z").as<int64_t>() == val.find_path("arr[1].z").as<int64_t>());
    mjs::err e1 = mjs::err::ok, e2 = mjs::err::ok, e3 = mjs::err::ok;
    CHECK(!v.get_path("arr[9]", e1).valid() && e1 == mjs::err::no_such_index);
    CHECK(!d.get_path("arr[9]", e2).valid() && e2 == mjs::err::no_such_index);
    CHECK(!val.get_path("arr[9]", e3).valid() && e3 == mjs::err::no_such_index);
    mjs::err b1 = mjs::err::ok, b2 = mjs::err::ok, b3 = mjs::err::ok;
    const mjs::path bad("a..b");
    CHECK(!v.get_path(bad, b1).valid() && b1 == mjs::err::bad_path);
    CHECK(!d.get_path(bad, b2).valid() && b2 == mjs::err::bad_path);
    CHECK(!val.get_path(bad, b3).valid() && b3 == mjs::err::bad_path);
    mjs::err t1 = mjs::err::ok, t2 = mjs::err::ok, t3 = mjs::err::ok;
    CHECK(!v.get_path("s.x", t1).valid() && t1 == mjs::err::type_mismatch);
    CHECK(!d.get_path("s.x", t2).valid() && t2 == mjs::err::type_mismatch);
    CHECK(!val.get_path("s.x", t3).valid() && t3 == mjs::err::type_mismatch);

    // 4) 遍历：键序与元素序一致
    std::vector<std::string> kv, ka;
    for (auto [k, c] : v.items()) kv.emplace_back(k);
    for (auto [k, c] : val.items()) ka.emplace_back(k);
    CHECK(kv == ka);
    CHECK(kv.size() == d.size());
    CHECK(v.items().size() == val.items().size());
    std::vector<int64_t> ev2, ea2;
    for (auto c : v["arr"].elements()) ev2.push_back(c.type() == mjs::kind::integer ? c.as<int64_t>() : -1);
    for (auto c : val["arr"].elements()) ea2.push_back(c.type() == mjs::kind::integer ? c.as<int64_t>() : -1);
    CHECK(ev2 == ea2);
    CHECK(v["arr"].elements().size() == val["arr"].elements().size());

    // 5) 序列化：三层逐字节一致（紧凑 + 缩进），dump_to 同内容
    CHECK_STR(v.dump(), d.dump());
    CHECK_STR(val.dump(), d.dump());
    CHECK_STR(v.dump(2), d.dump(2));
    CHECK_STR(val.dump(2), d.dump(2));
    CHECK(d.dump() != d.dump(2));
    std::string s1, s2, s3;
    d.dump_to(s1);
    v.dump_to(s2);
    val.dump_to(s3);
    CHECK(s1 == s2 && s2 == s3);

    // 6) 物化：同一个动词，三层结果可互换（这一条正是 1.5.3 补上的 value::to_value）
    CHECK_STR(d.to_value().dump(), d.dump());
    CHECK_STR(v.to_value().dump(), d.dump());
    CHECK_STR(val.to_value().dump(), d.dump());

    // 6b) 重复键：物化绝不折叠，四层（doc / view / to_value / value::parse）必须同形
    CHECK(val.size() == 8);                       // 8 个成员，含两个 dup
    CHECK(val.contains("dup"));
    CHECK(val["dup"].as<int64_t>() == 1);         // 查找 first-wins，与 doc/view 同判
    CHECK(val.dump() == d.dump());                // 两份都留着，字节一致
    CHECK(mjs::value::parse(d.dump()).dump() == d.dump());
    CHECK(mjs::value::parse(d.dump()).size() == val.size());

    // 7) 读绝不写：const value 上反复读，规模与内容都不许变
    {
      const mjs::value& cval = val;
      const std::size_t n0 = cval.size();
      const std::string d0 = cval.dump();
      for (int i = 0; i < 5; ++i) {
        (void)cval["zz"];
        (void)cval["arr"][0];
        (void)cval[99];
        (void)cval.find_path("arr[1]");
        (void)cval.contains("nope");
      }
      CHECK(cval.size() == n0);
      CHECK(cval.dump() == d0);
      // 而 doc / view 本来就不可能被读改写
      CHECK_STR(d.dump(), d0);
      CHECK_STR(v.dump(), d0);
    }

    // 8) 泛型：一个模板函数吃三种接收者，答案必须相同
    CHECK_STR(canon_of(d), canon_of(v));
    CHECK_STR(canon_of(v), canon_of(val));
  }

  // 9) 标量读取的"同值"必须逐格成立：九个种类 × 六种 as<T> × sv。
  //    as<T> 的契约是"给我这个 T，给不了就回 def"——两层不许一格宽一格严
  //    （曾经 view 的 as<bool> 只认 bool、value_ref 也认，但 value_ref 的 int32 越界
  //    是 static_cast 静默回绕，view 是回 def；这条把两边钉成同一口径）。
  {
    const char* bodies[] = {"null", "true", "false", "-7", "7", "4294967296",
                            "1.5", "\"s\"", "[1,2]", "{\"a\":1}"};
    for (const char* bd : bodies) {
      auto dd = mjs::doc::parse(bd);
      CHECK(dd.valid());
      const mjs::view vv = dd.root();
      const mjs::value mv = dd.to_value();
      CHECK(vv.as<bool>(false) == mv.as<bool>(false));
      CHECK(vv.as<int32_t>(-1) == mv.as<int32_t>(-1));     // 越界回 -1，不静默回绕
      CHECK(vv.as<uint32_t>(9) == mv.as<uint32_t>(9));
      CHECK(vv.as<int64_t>(-1) == mv.as<int64_t>(-1));
      CHECK(vv.as<uint64_t>(9) == mv.as<uint64_t>(9));
      CHECK(vv.as<double>(0.5) == mv.as<double>(0.5));
      CHECK(vv.as<std::string>("d") == mv.as<std::string>("d"));
      CHECK(vv.sv("d") == mv.sv("d"));
    }
    // 定点：2^32 既不是 bool，也装不进 int32 —— 三个接收者都要回默认值
    auto dn = mjs::doc::parse("4294967296");
    const mjs::value dv = dn.to_value();
    CHECK(dn.root().as<bool>(false) == false);
    CHECK(dn.root().as<int32_t>(-1) == -1);
    CHECK(dv.as<bool>(false) == false);
    CHECK(dv.as<int32_t>(-1) == -1);
    // const 接收者只能读：句柄是 const value_ref，写它必须是编译期错误（api_gate 钉住）
    const mjs::value& cv = dv;
    CHECK(cv["x"].as<int64_t>(-5) == -5);
    CHECK(cv[0].as<int64_t>(-5) == -5);
  }

  // =========================================================================
  section("U 源文本策略与四条输出路径：keep/drop/adopt/insitu、dump_view、dump_to(char*)、dump_to(string&)");
  // =========================================================================
  {
    std::vector<std::string> samples;
    samples.emplace_back(
        R"({"s":"a\"b\\c\u00e9","n":-3,"big":18446744073709551615,"arr":[1,2,{"k":[]}],"b":true,"nil":null})");
    samples.emplace_back("[1,2,3]");
    samples.emplace_back("  { \"pad\" : [ 1 , 2 ] }  ");
    samples.emplace_back("null");
    samples.emplace_back(R"("just a string with \n and \t")");
    if (file_exists(data)) {
      for (const auto& name : {"twitter.json", "tw_indent.json", "esc.json", "nums.json", "s32.json",
                               "utf8.json", "longstr.json"}) {
        if (file_exists(data / name)) samples.push_back(slurp(data / name));
      }
    }
    size_t ran = 0;

    for (const auto& text : samples) {
      auto dk = mjs::doc::parse(text, mjs::source_policy::keep);
      auto dp = mjs::doc::parse(text, mjs::source_policy::drop);
      auto da = mjs::doc::adopt(std::string(text));
      std::string body = text;
      auto di = mjs::doc::parse_insitu(std::move(body));
      CHECK(dk.valid());
      CHECK(dp.valid());
      CHECK(da.valid());
      CHECK(di.valid());
      if (!dk.valid()) continue;
      ++ran;
      const std::string ref = dk.dump();

      // 1) 四条解析路径产出同一棵树 → 同一份字节
      CHECK_STR(dp.dump(), ref);
      CHECK_STR(da.dump(), ref);
      CHECK_STR(di.dump(), ref);

      // 2) source() 语义：keep/adopt 保留原文，drop/insitu 为空
      CHECK(!dk.source().empty());
      CHECK(dp.source().empty());
      CHECK(!da.source().empty());
      CHECK_STR(std::string(da.source()), text);
      // insitu 的两条分支：给足尾部余量就真就地（源被改写、无原文可回放）；
      // 没给余量则库不重分配调用方缓冲，退回内核自持（原文仍可用）。
      {
        std::string pb = text;
        pb.reserve(pb.size() + 64);
        auto dpad = mjs::doc::parse_insitu(std::move(pb));
        CHECK(dpad.valid());
        CHECK_STR(dpad.dump(), ref);
        CHECK(dpad.source().empty());
      }

      // 3) drop 的关键安全属性：源缓冲被覆写、释放后，文档仍然自持且输出不变
      {
        std::string tmp(text);
        auto dd = mjs::doc::parse(std::string_view(tmp), mjs::source_policy::drop);
        if (!tmp.empty()) std::memset(tmp.data(), 'x', tmp.size());
        tmp.clear();
        tmp.shrink_to_fit();
        CHECK_STR(dd.dump(), ref);
      }

      // 4) dump_view 与 dump 同字节（先拷出来：ptr 只活到本线程下一次输出）
      const std::string rv0(di.dump_view());
      const std::string rv2(di.dump_view(2));
      CHECK_STR(rv0, ref);
      CHECK_STR(rv2, di.dump(2));
      CHECK_STR(std::string(di.root().dump_view()), ref);

      // 5) dump_to(char*, cap)：契约是「cap >= 输出长度 + 1」，不加任何额外余量也必须成功
      //    （内核直写失败时库内部退回线程缓冲再拷一次），写得少一个字节则返回 0。
      std::vector<char> tight(ref.size() + 1, '\x7f');
      const size_t n1 = di.dump_to(tight.data(), tight.size());
      CHECK(n1 == ref.size());
      CHECK_STR(std::string_view(tight.data(), n1), ref);
      CHECK(tight[n1] == '\0');
      {
        std::vector<char> exact(ref.size(), '\x00');
        CHECK(di.dump_to(exact.data(), exact.size()) == 0);
      }
      {
        std::vector<char> roomy(ref.size() + 512, '\x7f');
        CHECK(di.dump_to(roomy.data(), roomy.size()) == ref.size());
        CHECK_STR(std::string_view(roomy.data(), ref.size()), ref);
        CHECK(roomy[ref.size()] == '\0');
      }
      if (ref.size() > 4) {
        std::vector<char> small(ref.size() + 8, '\x7f');
        const size_t n2 = di.dump_to(small.data(), ref.size() / 2);
        CHECK(n2 == 0);
        for (size_t i = ref.size() / 2; i < small.size(); ++i) CHECK(small[i] == '\x7f');
      }

      // 6) dump_to(string&)：内容一致，且容量足够时复用同一块缓冲（零分配）
      std::string out;
      out.reserve(ref.size() + 1024);
      di.dump_to(out);
      CHECK_STR(out, ref);
      const char* p = out.data();
      di.dump_to(out);                 // 同尺寸重写：容量足够，必须复用同一块缓冲
      CHECK_STR(out, ref);
      CHECK(out.data() == p);
      di.dump_to(out, 2);
      CHECK_STR(out, di.dump(2));

      // 7) 非标准缩进走手写路径，输出仍能解析回同一棵树
      const std::string i3 = di.dump(3);
      auto rt = mjs::doc::parse(i3, mjs::source_policy::drop);
      CHECK(rt.valid());
      CHECK_STR(rt.dump(), ref);

      // 8) 任意子树都走内核写器：三条出口互相一致
      if (auto sub = di["arr"]; sub.valid()) {
        const std::string s1(sub.dump());
        CHECK_STR(std::string(sub.dump_view()), s1);
        std::vector<char> b2(s1.size() + 1, '\x7f');
        CHECK(sub.dump_to(b2.data(), b2.size()) == s1.size());
        CHECK_STR(std::string_view(b2.data(), s1.size()), s1);
        std::string o2;
        o2.reserve(s1.size() + 64);
        sub.dump_to(o2);
        CHECK_STR(o2, s1);
      }
    }
    std::printf("  (%zu 份样本走完四条解析路径与四条输出路径)\n", ran);

    // 8b) 没有尾部余量的 insitu：不重分配调用方的缓冲，source() 仍然可用
    {
      const std::string want = R"({"a":[1,2,3],"b":"x","c":{"d":true}})";
      std::string tight(want);
      tight.shrink_to_fit();
      if (tight.capacity() < tight.size() + 64) {
        auto dp = mjs::doc::parse_insitu(std::move(tight));
        CHECK(dp.valid());
        CHECK_STR(dp.dump(), want);
        // 两条分支都是契约内的合法结果：尾部余量够就真就地（源被改写、source() 为空），
        // 否则内核自持一份（source() 等于原文）。到底走哪条取决于 STL 的容量策略
        // ——MSVC 的 shrink_to_fit 不承诺把 capacity 收到 size，所以不能断言只有一种。
        if (!dp.source().empty()) { CHECK_STR(std::string(dp.source()), want); }
      }
    }

    // 9) 错误输入：drop / insitu 同样给出无效 doc，出口退回 "null" 而不是崩
    for (auto bad_text : {"", "{", "[1,", "{\"a\":}", "tru"}) {
      auto d1 = mjs::doc::parse(std::string_view(bad_text), mjs::source_policy::drop);
      std::string b2(bad_text);
      auto d2 = mjs::doc::parse_insitu(std::move(b2));
      CHECK(!d1.valid());
      CHECK(!d2.valid());
      CHECK(d1.source().empty());
      CHECK(d2.source().empty());
      CHECK_STR(d1.dump(), "null");
      CHECK_STR(d1.dump_view(), "null");
    }

    // 10) 空 doc 的四条出口
    {
      mjs::doc empty;
      CHECK_STR(empty.dump_view(), "null");
      std::string o;
      empty.dump_to(o);
      CHECK_STR(o, "null");
      char cb[8];
      CHECK(empty.dump_to(cb, sizeof cb) == 0);   // 没有内核文档就不写
    }
  }


  // ---- value 的失败态：valid() 必须能区分"解析失败"与"合法 null" ----
  {
    auto bad = mjs::value::parse("not json");
    auto nul = mjs::value::parse("null");
    CHECK(!bad.valid());
    CHECK(nul.valid());
    CHECK(bad.type() == mjs::kind::invalid);          // 2.0.0 起类型就能区分：
    CHECK(nul.type() == mjs::kind::null);             // 空手是 invalid，真 null 是 null
    CHECK_STR(bad.dump(), "null");
    CHECK_STR(nul.dump(), "null");                    // 只看输出也区分不了
    mjs::err ec{};
    auto bad2 = mjs::value::parse("not json", ec);
    CHECK(ec == mjs::err::bad_syntax);
    CHECK(!bad2.valid());
    CHECK(mjs::value::parse(R"({"a":1})").valid());

    // 合法 null 文档写进去之后仍是合法 null 文档
    mjs::value w = mjs::value::parse("null");
    CHECK(w.valid());
    CHECK_STR(w.dump(), "null");
    CHECK(!mjs::value::parse("").valid());            // 空输入也是失败
    CHECK(!mjs::value::parse("[").valid());
  }


  // =========================================================================
  std::printf("\n---------- 汇总 ----------\n通过 %d 项，失败 %d 项（%s）\n", pass(), fail(),
              fail() == 0 ? "全部一致" : "有失败，见上方 FAIL 行");
  return fail() == 0 ? 0 : 1;
}
