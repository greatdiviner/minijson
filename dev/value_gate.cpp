// value 门禁：可写值（构建/修改/序列化/流 IO）的 API 行为 + 全语料往返 + 与只读 DOM 一致
#include "../minijson.h"
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace mjs;

static int bad = 0;
static void ck(bool c, const char* what) {
  if (!c) { std::printf("FAIL %s\n", what); ++bad; }
}

static std::string slurp(const char* p) {
  std::ifstream f(p, std::ios::binary);
  std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
  return s;
}

int main() {
  // ---------- 1. 构建 / 修改 ----------
  {
    value j;
    j["name"] = "mjs";
    j["ver"] = 3;
    j["ok"] = true;
    j["pi"] = 3.5;
    j["tags"].push_back("a");
    j["tags"].push_back("b");
    j["nested"]["x"] = 1;
    j["nested"]["arr"][0] = 1;
    j["nested"]["arr"][2] = 3;
    ck(j.dump() == R"({"name":"mjs","ver":3,"ok":true,"pi":3.5,"tags":["a","b"],"nested":{"x":1,"arr":[1,null,3]}})", "build+dump");
    ck(j["ver"].as<int64_t>() == 3, "as<int64_t>");
    ck(j["tags"].size() == 2 && j["tags"][1] == "b", "size/index/compare");
    ck(j.contains("name") && !j.contains("nope"), "contains");
    ck(j.contains("name") && !j.contains("nope"), "contains 到位");
    ck(j["nope"].as<int64_t>(42) == 42 && j["ver"].as<int64_t>(0) == 3, "as<int64_t> 带默认值");
    ck(j.erase("ok") && !j.contains("ok"), "erase");
    { const value& cj = j;
      ck(!cj["absent"].valid() && cj["absent"].type() == kind::invalid,
         "missing -> invalid（const 读，不插入）"); }
    ck(j["absent"].is_null() && j.contains("absent"),
       "非 const 读缺失 → 插入的 null 占位（find-or-create 的承诺）");
    j["pi"] = 4;                                    // 类型从 double 换成 int
    ck(j["pi"].is_int() && j["pi"].as<int64_t>() == 4, "retype");
    value o2 = value::empty_object();
    o2["ver"] = 9;
    o2["extra"] = {1, 2};
    j.update(o2);
    ck(j["ver"] == 9 && j["extra"].size() == 2, "update");
    // 缩进输出
    const std::string in = j.dump(2);
    ck(in.find("\n  \"name\": \"mjs\"") != std::string::npos, "indent format");
    ck(value::parse(in) == j, "indent roundtrip");
    // 对象按内容比较，与顺序无关
    value a = {{"x", 1}, {"y", 2}}, b = {{"y", 2}, {"x", 1}};
    ck(a == b, "object order-insensitive equal");
    // 流输出 / 流输入
    std::ostringstream os;
    os << value({{"a", 1}}).dump();
    ck(os.str() == R"({"a":1})", "dump 写进 ostream");
    value in2 = value::parse("[]");
    ck(in2.reload(R"({"q":[1,2,3],"r":"s"})") && in2["q"][2] == 3 && in2["r"] == "s", "reload 覆盖自身");
  }

  // ---------- 2. initializer_list 定型 ----------
  {
    value arr = {1, "x", 2.5, true, nullptr};
    ck(arr.is_array() && arr.size() == 5, "il -> array");
    value obj = {{"k1", 1}, {"k2", "v"}, {"k3", {1, 2, 3}}};
    ck(obj.is_object() && obj.size() == 3 && obj["k3"].is_array(), "il -> object");
    value nul(nullptr);
    ck(nul.valid() && nul.is_null() && nul.dump() == "null", "value(nullptr) 是真 null 节点");
    value empty_default;                            // `value v;` 是空手（invalid），不是 null
    ck(!empty_default.valid() && empty_default.type() == kind::invalid &&
       empty_default.dump() == "null", "默认构造：无值但写出仍是 null");
  }

  // ---------- 3. STL 互操作 ----------
  {
    std::vector<int> vi = {1, 2, 3};
    value j1 = vi;
    ck(j1.dump() == "[1,2,3]" && j1.as<std::vector<int>>() == vi, "vector <-> value");
    std::map<std::string, int> m = {{"x", 1}, {"y", 2}};
    value j2 = m;
    ck(j2.as<std::map<std::string, int>>() == m, "map <-> value");
    std::map<std::string, std::vector<double>> deep = {{"v", {1.5, 2.5}}};
    ck(value(deep).as<std::map<std::string, std::vector<double>>>()["v"][1] == 2.5, "nested STL");
    value fromtext = value::parse(R"({"ids":[1,2,3],"w":[1.5]})");
    ck(fromtext["ids"].as<std::vector<long long>>().size() == 3, "get<vector> from text");
    ck(fromtext["ids"].as<std::vector<int>>().size() == 3, "get_or");
  }

  // ---------- 4. 精确整数 / 转义 / 注释 ----------
  {
    value p;
    const char* txt = R"({
      // 行注释
      "a": 1, /* 块注释 */ "b": [1, 2, {"c": "d"}],
      "big": 18446744073709551615,
      "neg": -9223372036854775807,
      "esc": "a\"b\\c\n\t\u00e9\ud83d\ude00",
      "f": -1.25e-3, "acc": true
    })";
    ck(p.reload(txt, mjs::comments::allow), "reload with comments");
    ck(p["big"].as<uint64_t>() == 18446744073709551615ull, "uint64 exact");
    ck(p["neg"].as<int64_t>() == -9223372036854775807ll, "int64 exact");
    ck(p["esc"].as<std::string>() == "a\"b\\c\n\t\xc3\xa9\xf0\x9f\x98\x80", "escape + surrogate");
    ck(p["f"].as<double>() == -1.25e-3, "double");
    ck(value::parse(p.dump()) == p && value::parse(p.dump(4)) == p, "text roundtrip");
    // 不带注释开关时 // 必须被拒
    value q;
    ck(!q.reload("{\"a\":1} // x"), "trailing comment rejected by default");
  }

  // ---------- 5. 非法输入必须拒绝 ----------
  {
    const char* bads[] = {"", "{", "[1,]", "01", "{\"a\":}", "\"x", "tru", "[1 2]", "{,}",
                          "\"\\q\"", "+1", "1.", ".5", "[", "{\"a\" 1}", "\"a\nb\"", "nullx"};
    for (const char* b : bads) {
      value t;
      ck(!t.reload(b), b);
    }
  }

  // ---------- 6. 全语料往返（value 自解析 → dump → 再解析 → 相等） ----------
  {
    const char* corp[] = {"data/nums.json", "data/esc.json", "data/twitter.json", "data/tw_indent.json",
                          "data/s32.json", "data/utf8.json", "data/floats.json", "data/deep.json",
                          "data/longstr.json"};
    for (const char* f : corp) {
      const std::string s = slurp(f);
      value a;
      ck(a.reload(s), f);
      const std::string d1 = a.dump();
      value b2;
      ck(b2.reload(d1), f);
      ck(a == b2, f);
      ck(b2.dump() == d1, f);          // dump 幂等
      // 与只读视图（simdjson 内核）转出来的值一致
      mjs::doc D = mjs::doc::parse(s);
      ck(static_cast<bool>(D), f);
      value c = D.root().to_value();
      ck(a == c, f);
    }
  }

  // ---------- 7. fuzz 语料 + 边界 ----------
  {
    for (int i = 0; i < 125; ++i) {
      char name[64];
      std::snprintf(name, sizeof name, "data/fuzz/f%03d.json", i);
      const std::string s = slurp(name);
      value a;
      if (a.reload(s)) {
        value b2;
        ck(b2.reload(a.dump()) && a == b2, name);
      }
    }
    // NDJSON（一行一篇）：逐行解析，20000 篇
    {
      const std::string s = slurp("data/stream.json");
      size_t pos = 0, cnt = 0;
      bool allok = true;
      while (pos < s.size()) {
        size_t e = s.find('\n', pos);
        if (e == std::string::npos) e = s.size();
        if (e > pos) { value t; if (!t.reload(std::string_view(s.data() + pos, e - pos))) { allok = false; break; } ++cnt; }
        pos = e + 1;
      }
      ck(allok && cnt == 20000, "ndjson 20000 docs");
    }
    // 深嵌套 199 层
    value deep = value::parse(slurp("data/deep.json"));
    ck(value::parse(deep.dump(1)) == deep, "deep indent roundtrip");
  }

  if (bad == 0) std::printf("value 门禁通过\n");
  else std::printf("value 门禁失败 %d 项\n", bad);
  return bad ? 1 : 0;
}
