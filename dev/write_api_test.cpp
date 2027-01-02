// 写口门禁：就地赋值 / 追加 / 插入 / 删除 / 清空 / RFC 7396 merge_patch /
//           MJS_FIELDS 结构体映射 / dump_view 与自定义 sink / 流解析与错误位置 /
//           引用遍历（for (auto& [k,v] : items())）/ 路径四种写法。
// 与 api_gate.cpp 的分工：那边管"名字该不该存在"，这边管"存在的东西行为对不对"。
#include "../minijson.h"

#include <cstdint>
#include <cstdio>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace mjs;

static int bad = 0;
static void ck(bool c, const char* what) {
  if (!c) { std::printf("FAIL %s\n", what); ++bad; }
}
static bool eq(const std::string& a, const char* b) { return a == b; }

// 结构体映射（12 个字段上限内）
struct Tag {
  std::string name;
  int weight = 0;
  MJS_FIELDS(name, weight)
};
struct Person {
  std::string name;
  int age = 0;
  double score = 0.0;
  bool active = false;
  std::vector<int> nums;
  std::vector<Tag> tags;
  Tag main_tag;
  std::map<std::string, int> counters;
  MJS_FIELDS(name, age, score, active, nums, tags, main_tag, counters)
};

// 自定义 sink：只有 write(buf,n) 一个方法
struct MySink {
  std::string out;
  void write(const char* p, size_t n) { out.append(p, n); }
};

int main() {
  // ---------- A. 就地赋值：地址不变、类型可换、句柄仍有效 ----------
  {
    value v;
    v["a"] = 1;
    value_ref h = v["a"];
    yyjson_mut_val* addr0 = detail::raw(h);
    h = 2;
    ck(h.as<int64_t>() == 2, "A1 句柄写后续读");
    ck(v["a"].as<int64_t>() == 2, "A2 父容器看到新值");
    ck(detail::raw(v["a"]) == addr0, "A3 就地写不换节点地址");
    h = nullptr;
    ck(v["a"].is_null(), "A4 =nullptr");
    h = true;
    ck(v["a"].is_bool() && v["a"].as<bool>(), "A5 =bool");
    h = "str";
    ck(v["a"].is_string() && v["a"].sv() == "str", "A6 =const char*");
    h = std::string("s2");
    ck(v["a"].sv() == "s2", "A7 =std::string");
    h = 3.5;
    ck(v["a"].is_double() && v["a"].as<double>() == 3.5, "A8 =double");
    h = int64_t(-7);
    ck(v["a"].is_int() && v["a"].as<int64_t>() == -7, "A9 =int64");
    h = uint64_t(1) << 63;
    ck(v["a"].is_uint() && v["a"].as<uint64_t>() == (uint64_t(1) << 63), "A10 =uint64");
    // 同一种手写在"深一层"的句柄上也要生效
    v["b"]["c"]["d"] = 1;
    value_ref deep = v["b"]["c"]["d"];
    deep = "x";
    ck(v["b"]["c"]["d"].sv() == "x", "A11 深层句柄就地写");
    // null 占位 -> 容器的两条老坑：tag 换了但 uni 残留旧指针
    v["s"] = "a fairly long string that stays in the pool";
    v["s"] = nullptr;
    v["s"]["k"] = 1;
    ck(v["s"].dump_view() == R"({"k":1})", "A12 null->obj 不留旧指针");
    v["t"] = "another fairly long string in the pool";
    v["t"] = nullptr;
    v["t"].push_back(1);
    ck(v["t"].dump_view() == "[1]", "A13 null->arr 不留旧指针");
  }

  // ---------- B. push_back 接受一切"能变成值"的东西 ----------
  {
    value v;
    v["arr"].push_back(1);
    v["arr"].push_back(2.5);
    v["arr"].push_back(true);
    v["arr"].push_back("lit");
    v["arr"].push_back(std::string("s"));
    v["arr"].push_back(std::string_view("sv"));
    v["arr"].push_back(value(7));
    value_ref tmp = v["arr"];
    v["arr"].push_back(tmp);

    std::vector<int> vi{9, 8};
    v["arr"].push_back(vi);
    std::map<std::string, int> m{{"k", 1}};
    v["arr"].push_back(m);
    Person p;
    p.name = "bob";
    p.age = 30;
    v["arr"].push_back(p);

    ck(eq(v["arr"].dump(),
          R"([1,2.5,true,"lit","s","sv",7,[1,2.5,true,"lit","s","sv",7],[9,8],{"k":1},{"name":"bob","age":30,"score":0.0,"active":false,"nums":[],"tags":[],"main_tag":{"name":"","weight":0},"counters":{}}])"),
       "B1 push_back 全类型");
    ck(v["arr"].size() == 11, "B2 push_back 计数");

    // B3：push_back 把刚落的节点交回来，句柄就是数组里的那一个（对它写等于改数组）
    value arr = value::empty_array();
    value_ref h = arr.push_back(42);
    ck(h.valid() && h.as<int>() == 42, "B3 push_back 返回有效句柄");
    h = 43;
    ck(arr[0].as<int>() == 43, "B4 句柄与数组元素同址（写句柄即写元素）");
    value_ref h2 = arr.push_back(value(1));
    ck(h2.as<int>() == 1, "B5 push_back(value) 也返回句柄");
    value_ref h3 = arr.push_back(true);
    ck(h3.as<bool>() == true, "B6 push_back(bool) 句柄");
    value_ref h4 = arr.push_back(std::string_view("sv"));
    ck(h4.as<std::string>() == "sv", "B7 push_back(string_view) 句柄");
    value_ref h5 = arr.push_back(2.5);
    ck(h5.as<double>() == 2.5, "B8 push_back(real) 句柄");
    value_ref h6 = arr.push_back(std::vector<int>{1, 2});
    ck(h6.is_array() && h6.size() == 2, "B9 push_back(vector) 句柄");
    ck(arr.size() == 6, "B10 push_back 累计计数");
    // 非数组上的 push_back：静默无效（返回无效句柄），不抛不错
    value scalar = 1;
    ck(!scalar.push_back(2).valid() && scalar.as<int>() == 1, "B11 非数组 push_back 无效");
  }

  // ---------- C. emplace_back：先长空位再就地填 ----------
  {
    value v;
    for (int i = 0; i < 3; ++i) {
      value_ref e = v["list"].emplace_back();
      e["id"] = i;
      e["name"] = "n";
    }
    ck(v["list"].dump_view() == R"([{"id":0,"name":"n"},{"id":1,"name":"n"},{"id":2,"name":"n"}])",
       "C1 emplace_back 建对象数组");
    value_ref none;
    ck(!none.emplace_back().valid(), "C2 空句柄 emplace_back 不炸");
  }

  // ---------- D. add：O(1) 追加、不查重 ----------
  {
    value v;
    for (int i = 0; i < 100; ++i) v.add("k" + std::to_string(i), i);
    ck(v.size() == 100, "D1 add 建 100 键");
    ck(v["k99"].as<int64_t>() == 99, "D2 add 后可读");
    v.add("dup", 1);
    v.add("dup", 2);
    ck(v.size() == 102, "D3 add 不查重，重复键各占一条");
    ck(v["dup"].as<int64_t>() == 1, "D4 重复键读到第一条");
    value w;
    w["x"] = 1;
    ck(!w["x"].add("y", 2).valid() && w["x"].is_number(), "D5 add 到非空非对象：拒绝且不改原值");
    ck(w.add("y", 2).as<int64_t>() == 2 && w.size() == 2, "D6 add 返回新节点句柄");
  }

  // ---------- E. insert(index, x) ----------
  {
    value v;
    v["a"].push_back(1);
    v["a"].push_back(3);
    v["a"].insert(1, 2);
    ck(v["a"].dump_view() == "[1,2,3]", "E1 insert 中间");
    v["a"].insert(0, 0);
    ck(v["a"].dump_view() == "[0,1,2,3]", "E2 insert 头部");
    v["a"].insert(999, 4);
    ck(v["a"].dump_view() == "[0,1,2,3,4]", "E3 insert 越界=追加");
  }

  // ---------- F. erase / clear ----------
  {
    value v = value::parse(R"({"a":1,"b":2,"arr":[1,2,3],"s":"x"})");
    ck(v.erase("a") && !v.contains("a"), "F1 erase(key)");
    ck(!v.erase("nope"), "F2 erase 不存在的键返回 false");
    ck(v["arr"].erase(size_t(1)) && v["arr"].dump_view() == "[1,3]", "F3 erase(index)");
    value_ref arr = v["arr"];
    arr.clear();
    ck(arr.is_array() && arr.size() == 0, "F4 clear 数组后仍是数组");
    value o = value::parse(R"({"inner":{"a":1},"s":"text"})");
    value_ref inner = o["inner"];
    inner.clear();
    ck(inner.is_object() && inner.size() == 0, "F5 clear 对象");
    value_ref sr = o["s"];
    sr.clear();
    ck(sr.is_string() && sr.sv() == "text", "F6 clear 对标量不动");
  }

  // ---------- G. RFC 7396 merge_patch 全表 ----------
  {
    struct Case { const char* target; const char* patch; const char* want; };
    const Case cases[] = {
        {R"({"a":"b"})", R"({"a":"c"})", R"({"a":"c"})"},
        {R"({"a":"b"})", R"({"b":"c"})", R"({"a":"b","b":"c"})"},
        {R"({"a":"b"})", R"({"a":null})", R"({})"},
        {R"({"a":"b","b":"c"})", R"({"a":null})", R"({"b":"c"})"},
        {R"({"a":["b"]})", R"({"a":"c"})", R"({"a":"c"})"},
        {R"({"a":"c"})", R"({"a":["b"]})", R"({"a":["b"]})"},
        {R"({"a":{"b":"c"}})", R"({"a":{"b":"d","c":null}})", R"({"a":{"b":"d"}})"},
        {R"({"a":[{"b":"c"}]})", R"({"a":[1]})", R"({"a":[1]})"},
        {R"(["a","b"])", R"(["c","d"])", R"(["c","d"])"},
        {R"({"a":"b"})", R"(["c"])", R"(["c"])"},
        {R"({"a":"foo"})", R"(null)", R"(null)"},
        {R"({"a":"foo"})", R"("bar")", R"("bar")"},
        {R"({"e":null})", R"({"a":1})", R"({"e":null,"a":1})"},
        {R"([1,2])", R"({"a":"b","c":null})", R"({"a":"b"})"},
        {R"({})", R"({"a":{"bb":{"ccc":null}}})", R"({"a":{"bb":{}}})"},
        {R"({"a":"b"})", R"({"a":{"b":"c"}})", R"({"a":{"b":"c"}})"},
    };
    for (const auto& c : cases) {
      value t = value::parse(c.target);
      value p = value::parse(c.patch);
      t.merge_patch(p);
      if (!eq(t.dump(), c.want))
        std::printf("  merge: %s + %s = %s (want %s)\n", c.target, c.patch, t.dump().c_str(), c.want);
      ck(eq(t.dump(), c.want), "G merge_patch 逐例");
    }
  }

  // ---------- H. MJS_FIELDS 结构体映射 ----------
  {
    Person p;
    p.name = "alice";
    p.age = 31;
    p.score = 9.5;
    p.active = true;
    p.nums = {1, 2, 3};
    p.tags.push_back(Tag{"t1", 5});
    p.main_tag = Tag{"m", 7};
    p.counters["c"] = 2;

    value v(p);                     // 结构体 -> value
    ck(v["name"].sv() == "alice", "H1 字段写入");
    ck(v["tags"][0]["weight"].as<int64_t>() == 5, "H2 嵌套结构体数组");
    ck(v["main_tag"]["name"].sv() == "m", "H3 嵌套结构体");
    ck(v["counters"]["c"].as<int64_t>() == 2, "H4 map 字段");

    Person q = v.as<Person>();      // value -> 结构体
    ck(q.name == "alice" && q.age == 31 && q.score == 9.5 && q.active, "H5 回读标量");
    ck(q.nums.size() == 3 && q.nums[2] == 3, "H6 回读 vector<int>");
    ck(q.tags.size() == 1 && q.tags[0].name == "t1" && q.tags[0].weight == 5, "H7 回读 vector<Tag>");
    ck(q.main_tag.name == "m" && q.main_tag.weight == 7, "H8 回读嵌套结构体");
    ck(q.counters.at("c") == 2, "H9 回读 map");

    Person r = value::parse(R"({"name":"z"})").as<Person>();  // 缺字段用默认值
    ck(r.name == "z" && r.age == 0 && r.nums.empty(), "H10 缺字段取默认值");
    Person s2 = value::parse(R"({"name":"z","extra":1})").as<Person>();  // 多字段忽略
    ck(s2.name == "z", "H11 多字段忽略");
    // 只读侧也要能映射
    doc d = doc::parse(R"({"name":"ro","age":5})");
    Person ro = d.root().as<Person>();
    ck(ro.name == "ro" && ro.age == 5, "H12 view::as<结构体>");
    // 赋值进已有节点
    value w;
    w["p"] = p;
    w["p2"] = q;
    ck(w["p"]["name"].sv() == "alice" && w["p2"]["age"].as<int64_t>() == 31, "H13 operator= 结构体");
    ck(w["p"].dump() == v.dump(), "H14 结构体两次构造结果一致");
  }

  // ---------- I. dump_view 四层一致 + 自定义 sink ----------
  {
    const char* txt = R"({"a":[1,2,{"b":null}],"s":"x"})";
    doc d = doc::parse(txt);
    value v = value::parse(txt);
    ck(std::string(d.root().dump_view()) == txt, "I1 view::dump_view");
    ck(std::string(d.dump_view()) == txt, "I2 doc::dump_view");
    ck(std::string(v.dump_view()) == txt, "I3 value::dump_view");
    ck(std::string(v["a"].dump_view()) == R"([1,2,{"b":null}])", "I4 value_ref::dump_view");
    MySink sink;
    v.dump_to(sink);
    ck(sink.out == txt, "I5 dump_to(自定义 sink)");
    MySink sink2;
    d.dump_to(sink2);
    ck(sink2.out == txt, "I6 doc dump_to(自定义 sink)");
    std::ostringstream os;
    v.dump_to(os);
    ck(os.str() == txt, "I7 dump_to(ostream)");
    std::ostringstream os2;
    v.dump_to(os2, 2);
    ck(os2.str() == v.dump(2), "I8 dump_to(ostream, indent)");
    // 缩进只有三档语义：<0/0 紧凑、2、4；其它正值一律按 2（不能静默降级成紧凑）
    ck(v.dump(3) != v.dump(2) && v.dump(3).find("\n   \"a\"") != std::string::npos, "I9 任意正整数缩进都按原样");
    // indent == 0 是"只换行不缩进"的窄格式，负数才是紧凑（与内核及既有黄金值一致）
    ck(v.dump(0) != v.dump() && v.dump(0).find("\n\"a\"") != std::string::npos, "I10 indent 0 = 只换行不缩进");
    ck(v.dump(-5) == v.dump(), "I10b 负数都是紧凑");
    ck(v.dump(4) != v.dump(2) && v.dump(2).find("\n  \"a\"") != std::string::npos, "I11 2/4 两档真的不同");
  }

  // ---------- J. 流解析 + 错误位置 ----------
  {
    std::istringstream is(R"({"a":1,"b":[2,3]})");
    doc d = doc::parse(is);
    ck(d.valid() && d.root()["b"][1].as<int64_t>() == 3, "J1 doc::parse(istream)");
    std::istringstream is2("[1,2,3]");
    value v = value::parse(is2);
    ck(v.valid() && v.size() == 3, "J2 value::parse(istream)");
    // 空流
    std::istringstream empty("");
    doc d2 = doc::parse(empty);
    ck(!d2.valid(), "J3 空流解析失败而不是崩");

    err ec = err::ok;
    size_t pos = 999;
    value bad1 = value::parse(std::string_view(R"({"a":1,})"), ec, pos);
    ck(!bad1.valid() && ec != err::ok, "J4 语法错返回 err");
    ck(pos < 10, "J5 错误位置在合理范围");
    ck(bad1.valid() == false && bad1.dump() == "null", "J6 失败态 dump 成 null");
    value ok1 = value::parse(std::string_view(R"({"a":1})"), ec, pos);
    ck(ok1.valid() && ec == err::ok && pos == 0, "J7 成功时 err=ok、pos 不动");
    size_t pos2 = 999;
    err ec2 = err::ok;
    doc bad2 = doc::parse(std::string_view("[1,2"), ec2, pos2);
    ck(!bad2.valid() && ec2 != err::ok && pos2 < 6, "J8 doc::parse 带 bad_pos");
    ck(!value().reload(std::string_view("{"), ec2, pos2), "J9 reload 带 bad_pos");
  }

  // ---------- K. 引用遍历：拿到的就是容器里的节点 ----------
  {
    value v = value::parse(R"({"a":1,"b":2,"c":3,"arr":[10,20]})");
    for (auto& kv : v.items()) kv.second = int64_t(9);       // 逐个改写
    ck(v.dump_view() == R"({"a":9,"b":9,"c":9,"arr":9})", "K1 items() 引用改写");
    value v2 = value::parse(R"({"arr":[10,20]})");
    for (auto& e : v2["arr"].elements()) e = int64_t(0);
    ck(v2.dump_view() == R"({"arr":[0,0]})", "K2 elements() 引用改写");
    // 只读侧：const 遍历也能用同样的写法（auto& 绑到包装对象）
    const value& cv = v2;
    int64_t sum = 0;
    for (const auto& e : cv["arr"].elements()) sum += e.as<int64_t>();
    ck(sum == 0, "K3 const elements()");
    size_t n = 0;
    for (auto [k, val] : cv.items()) { (void)k; (void)val; ++n; }
    ck(n == 1, "K4 items() 结构化绑定（值拷贝语义也能用）");
    // 遍历中 add/erase 不崩（不强保证，只要不炸）
    value v3 = value::parse(R"({"a":1})");
    v3.add("b", 2);
    ck(v3.size() == 2, "K5 遍历外改造");
  }

  // ---------- L. 路径四种写法 + 预编译 + 非法 ----------
  {
    const char* txt = R"({"a":{"b":[{"c":1},{"c":2},{"c":3}]},"a b":[9],"$x":{"y":7}})";
    value v = value::parse(txt);
    ck(v.find_path("a.b[2].c").as<int64_t>() == 3, "L1 点+下标");
    ck(v.find_path("$.a.b[0].c").as<int64_t>() == 1, "L2 $ 开头");
    ck(v.find_path("$['a b'][0]").as<int64_t>() == 9, "L3 引号键空格");
    ck(v.find_path("$['$x'].y").as<int64_t>() == 7, "L4 引号键特殊字符");
    ck(v.find_path("[0]").valid() == false, "L5 根不是数组时下标取不到");
    path p("a.b[1].c");
    ck(p.valid() && v.find_path(p).as<int64_t>() == 2, "L6 预编译路径");
    err ec = err::ok;
    ck(!v.get_path("a..b", ec).valid() && ec == err::bad_path, "L7 空段报 bad_path");
    ck(!v.get_path("a[", ec).valid() && ec == err::bad_path, "L8 不闭合下标报 bad_path");
    value_ref none = v.find_path("a.b[9].c");
    ck(!none.valid(), "L9 越界返回无效句柄");
    value w;
    w["x"]["y"] = 1;
    ck(w.find_path("x.y").as<int64_t>() == 1, "L10 写出来的也能按路径读");
  }

  // ---- M：四层的 dump_to(char*, cap) 与 dump() 必须逐字节相同，且 cap 契约是"长度+1" ----
  {
    value v;
    v["k"] = 7; v["s"] = "h\u00e9llo"; v["arr"].push_back(1.5); v["arr"].push_back(nullptr);
    const std::string want = v.dump();
    char small[8];
    ck(v.dump_to(small, sizeof small) == 0, "M1 缓冲不够时返回 0 而不是截断");
    std::vector<char> buf(want.size() + 1);
    ck(v.dump_to(buf.data(), buf.size()) == want.size() &&
       std::string(buf.data()) == want, "M2 value: cap=len+1 恰好够");
    const std::string want2 = v.dump(2);
    std::vector<char> buf2(want2.size() + 1);
    ck(v.dump_to(buf2.data(), buf2.size(), 2) == want2.size() &&
       std::string(buf2.data()) == want2, "M3 value 缩进 2 走同一出口");
    value_ref r = v["arr"];
    std::vector<char> buf3(want.size() + 1);
    const std::string_view sv = v.dump_view();
    ck(r.dump_to(buf3.data(), buf3.size()) > 0, "M4 value_ref 也有该出口");
    std::vector<char> buf4(sv.size() + 1);
    ck(v.dump_to(buf4.data(), buf4.size()) == sv.size() &&
       std::string_view(buf4.data()) == sv, "M5 与 dump_view 一致");
    mjs::doc du = mjs::doc::parse(want);
    std::vector<char> buf5(sv.size() + 1);
    ck(du.dump_to(buf5.data(), buf5.size()) == sv.size(), "M6 doc 同一契约");
    value_ref fresh = v.find_path("s");
    std::vector<char> buf6(16);
    ck(fresh.dump_to(buf6.data(), buf6.size()) == 8 && std::string(buf6.data()) == "\"h\u00e9llo\"",
       "M7 子树上也一致");
  }


  // ---- N 非标准缩进只加空白：字符串外的空白去掉后，必须与内核紧凑输出逐字节相同
  // （这条钉住"0/1/3/5 档不是第二套写器"：一旦转义或数字格式与内核对不上就红）
  {
    auto strip_ws = [](const std::string& in) {
      std::string o;
      o.reserve(in.size());
      bool in_str = false, esc = false;
      for (char c : in) {
        if (in_str) {
          o.push_back(c);
          if (esc) esc = false;
          else if (c == '\\') esc = true;
          else if (c == '"') in_str = false;
          continue;
        }
        if (c == '"') { in_str = true; o.push_back(c); continue; }
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') continue;
        o.push_back(c);
      }
      return o;
    };
    const char* docs[] = {
        "{\"a\":[1,2,3],\"b\":{\"c\":\"x\\ty\",\"d\":[]},\"e\":{},\"f\":true,\"g\":null}",
        "[{\"n\":-0.0},{\"n\":1e308},{\"n\":123456789012345678},{\"s\":\"\\u00e9\\\"q\\\\\"}]",
        "{\"deep\":{\"a\":{\"b\":{\"c\":{\"d\":[1,[2,[3,[4]]]]}}}}}",
        "{\"esc\":\"tab\\there\\nnew \\u0001ctl \\\\ \\\" done\",\"k\":\"\"}",
        "[]", "{}", "[[],{},[{},[]]]",
    };
    for (const char* t : docs) {
      const doc du = doc::parse(t);
      const std::string flat = du.dump();
      const std::string flat_ref = strip_ws(flat);
      for (int ind : {0, 1, 2, 3, 5}) {
        const std::string s = du.dump(ind);
        ck(strip_ws(s) == flat_ref, "N1 缩进档只加空白，字节与内核紧凑输出一致");
        ck(doc::parse(s).valid(), "N2 缩进输出可回读");
      }
      value vv = value::parse(t);
      const std::string mflat = strip_ws(vv.dump());
      for (int ind : {0, 1, 3}) {
        ck(strip_ws(vv.dump(ind)) == mflat, "N3 可变树同一条规则");
      }
    }
  }

  if (bad == 0) std::printf("写口门禁通过\n");
  else std::printf("写口门禁失败 %d 项\n", bad);
  return bad ? 1 : 0;
}
