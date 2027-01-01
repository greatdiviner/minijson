// 易用性逐行对照的编译探针：README 里 S1..S6 的每一侧都在这里原样保留一份。
// 目的：README 声称"两侧代码都能编译、行数就是这么多"，这句必须可核验 ——
// 任何一侧写错、或库的 API 改了而文档没跟，编译期就会失败。
// nlohmann 一侧由 -DMJ_HAVE_NLOHMANN 打开（CI 若无 nlohmann 头，则只编译本库一侧）。
#include "minijson.h"

#include <cstdint>
#include <string>
#include <string_view>

#if defined(MJ_HAVE_NLOHMANN)
#include <nlohmann/json.hpp>
#endif

static int bad_request() { return 400; }
static int bad_request(std::string_view) { return 400; }

int main() {
  const std::string body =
      R"({"user":{"name":"ada"},"items":[1,2,3],"next":"/p2","n":7,"s":"x",)"
      R"("tags":{"a":1,"b":2},"nums":[1,2,3],"order":{"items":[{"price":1},)"
      R"({"price":2},{"price":3}]},"counter":1,"tmp":true})";

  // ---------------- S1 解析 + 嵌套读 + 默认值 + 查键 ----------------
#if defined(MJ_HAVE_NLOHMANN)
  {
    auto j = nlohmann::json::parse(body);
    std::string name = j["user"]["name"].get<std::string>();
    int64_t count = j["items"].size();
    std::string next = j.value("next", "");
    (void)name; (void)count; (void)next;
  }
#endif
  {
    auto d = mjs::doc::parse(body);                     // 默认：不复制源文本
    std::string_view name = d["user"]["name"].sv();     // 不分配、不拷贝
    int64_t count = d["items"].size();
    std::string_view next = d["next"].sv("");           // 默认值搭在取值器上
    (void)name; (void)count; (void)next;
  }

  // ---------------- S2 零拷贝读 + 类型判定 ----------------
#if defined(MJ_HAVE_NLOHMANN)
  {
    auto j = nlohmann::json::parse(body);
    bool is_num = j["n"].is_number_integer();
    const std::string& s = j["s"].get_ref<const std::string&>();
    (void)is_num; (void)s;
  }
#endif
  {
    auto d = mjs::doc::parse(body);
    bool is_num = d["n"].is_int();
    std::string_view s = d["s"].sv();
    (void)is_num; (void)s;
  }

  // ---------------- S3 沿路径读 + 不用异常报错 ----------------
#if defined(MJ_HAVE_NLOHMANN)
  {
    auto j = nlohmann::json::parse(body, nullptr, false);
    if (j.is_discarded()) return bad_request();
    double price = j.at("order").at("items").at(2).at("price").get<double>();
    (void)price;
  }
#endif
  {
    mjs::err ec{};
    auto d = mjs::doc::parse(body, ec);
    if (ec != mjs::err::ok) return bad_request(mjs::err_name(ec));
    double price = d.find_path("order.items[2].price").as<double>(-1.0);
    (void)price;
  }

  // ---------------- S4 遍历对象与数组 ----------------
#if defined(MJ_HAVE_NLOHMANN)
  {
    auto j = nlohmann::json::parse(body);
    for (auto& kv : j["tags"].items()) { (void)kv.key(); (void)kv.value(); }
    int64_t sum = 0;
    for (auto& v : j["nums"]) sum += v.get<int64_t>();
    (void)sum;
  }
#endif
  {
    auto d = mjs::doc::parse(body);
    for (auto kv : d["tags"].items()) { (void)kv.first; (void)kv.second; }
    int64_t sum = 0;
    for (auto e : d["nums"].elements()) sum += e.as<int64_t>(0);
    (void)sum;
  }

  // ---------------- S5 构建 + 不分配地写出 ----------------
#if defined(MJ_HAVE_NLOHMANN)
  {
    nlohmann::json j;
    j["id"] = 7;
    j["tags"] = {"a", "b"};
    std::string out = j.dump(2);
    (void)out;
  }
#endif
  {
    mjs::value v;
    v["id"] = 7;
    v["tags"] = mjs::value{"a", "b"};
    static thread_local std::string out;
    v.dump_to(out, 2);
    (void)out;
  }

  // ---------------- S6 就地修改 ----------------
#if defined(MJ_HAVE_NLOHMANN)
  {
    auto j = nlohmann::json::parse(body);
    j["counter"] = j["counter"].get<int64_t>() + 1;
    j.erase("tmp");
    (void)j;
  }
#endif
  {
    mjs::value m = mjs::value::parse(body);
    m["counter"] = m["counter"].as<int64_t>(0) + 1;
    m.erase("tmp");
    (void)m;
  }

  return 0;
}
