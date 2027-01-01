// fuzz_diff —— 两段随机一致性检查（确定性种子，可复现）
//
//  A. 结构生成：随机造合法 JSON，要求三方逐字节一致
//     mjs::doc::dump(-1) == 裸 yyjson 写器输出 == mjs::value::dump(-1)
//     并且 value 的 indent 2 输出能原样解析回同一串（往返稳定）。
//  B. 字节变异：拿几份基准文档随机改字节，要求
//     解析失败 → 干净返回；解析成功 → dump 之后必须还能解析回来，且字节稳定。
//     这一段专门撞状态机（字符串未闭合、转义截断、UTF-8 半截、数字指数缺尾…）。
//
// 用法：fuzz_diff [生成份数=150] [变异次数=400]
// 退出码非 0 表示发现不一致。
#include "minijson.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed ? seed : 0x9e3779b97f4a7c15ull) {}
  uint64_t next() {
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s;
  }
  uint32_t below(uint32_t n) { return n ? static_cast<uint32_t>(next() % n) : 0; }
  bool pct(uint32_t p) { return below(100) < p; }
};

const char* const kNumbers[] = {
    "0", "1", "-1", "0.0", "-0.0", "1e308", "5e-324", "9007199254740993",
    "18446744073709551615", "-9223372036854775808", "12345678901234567890",
    "3.141592653589793", "-2.5e-10", "1E+2", "1e-323", "9223372036854775807"};

// 只产出语法合法的片段：转义全部手写，UTF-8 直接进（内核接受合法 UTF-8）
void gen_string(std::string& o, Rng& r) {
  o += '"';
  const int n = r.pct(20) ? 200 + static_cast<int>(r.below(4000)) : static_cast<int>(r.below(8));
  for (int i = 0; i < n; ++i) {
    switch (r.below(12)) {
      case 0: o += "\\\""; break;
      case 1: o += "\\\\"; break;
      case 2: o += "\\n"; break;
      case 3: o += "\\t"; break;
      case 4: o += "\\u00e9"; break;
      case 5: o += "\\u001f"; break;
      case 6: o += "\\/"; break;
      case 7: o += "中"; break;
      case 8: o += "🚀"; break;
      case 9: o += ' '; break;
      default: o += static_cast<char>('a' + r.below(26)); break;
    }
  }
  o += '"';
}

void gen_value(std::string& o, Rng& r, int depth, int maxd);

void gen_object(std::string& o, Rng& r, int depth, int maxd) {
  o += '{';
  const uint32_t n = r.below(5);
  for (uint32_t i = 0; i < n; ++i) {
    if (i) o += ',';
    gen_string(o, r);
    o += ':';
    gen_value(o, r, depth + 1, maxd);
  }
  o += '}';
}

void gen_array(std::string& o, Rng& r, int depth, int maxd) {
  o += '[';
  const uint32_t n = r.below(6);
  for (uint32_t i = 0; i < n; ++i) {
    if (i) o += ',';
    gen_value(o, r, depth + 1, maxd);
  }
  o += ']';
}

void gen_value(std::string& o, Rng& r, int depth, int maxd) {
  const uint32_t pick = r.below(depth >= maxd ? 5 : 8);
  switch (pick) {
    case 0: o += "null"; break;
    case 1: o += "true"; break;
    case 2: o += "false"; break;
    case 3: gen_string(o, r); break;
    case 4: o += kNumbers[r.below(sizeof kNumbers / sizeof kNumbers[0])]; break;
    case 5: gen_object(o, r, depth, maxd); break;
    case 6: gen_array(o, r, depth, maxd); break;
    default: o += kNumbers[r.below(sizeof kNumbers / sizeof kNumbers[0])]; break;
  }
}

// 三方一致：doc 的 dump、裸内核写器、value 的 dump 必须字节相同
bool same_bytes_doc_vs_kernel(const std::string& src, std::string& why) {
  mjs::doc d = mjs::doc::parse(src, mjs::source_policy::drop);
  if (!d.valid()) { why = "doc 解析失败"; return false; }
  // yyjson_read 不要求消费全部输入（"-9223F..." 会以前缀 -9223 成功返回），
  // 所以这里必须核对 read_len，否则"合法性"口径比我们松。
  yyjson_doc* raw = yyjson_read(src.data(), src.size(), 0);
  if (!raw) { why = "内核解析失败"; return false; }
  if (yyjson_doc_get_read_size(raw) != src.size()) {
    yyjson_doc_free(raw); why = "内核只吃掉前缀"; return false;
  }
  size_t len = 0;
  char* buf = yyjson_val_write(yyjson_doc_get_root(raw), YYJSON_WRITE_NOFLAG, &len);
  const std::string kernel(buf, len);
  free(buf);
  yyjson_doc_free(raw);
  const std::string ours = d.dump(-1);
  if (ours != kernel) {
    why = "doc dump 与内核写器不同：" + ours.substr(0, 80) + " vs " + kernel.substr(0, 80);
    return false;
  }
  return true;
}

bool value_roundtrip(const std::string& src, std::string& why) {
  mjs::err ec = mjs::err::ok;
  mjs::value v = mjs::value::parse(src, ec);
  if (ec != mjs::err::ok) {
    // 两份实现必须同时拒绝：doc 也拒绝说明源本来就不是合法 JSON（变异段大量如此）。
    // value 另有 512 层构建上限，超深的合法文档在这里被拒是契约内的。
    mjs::doc d0 = mjs::doc::parse(src);
    if (!d0.valid()) return true;
    if (mjs::nesting_depth(src) > 512) return true;
    why = "value 解析失败但 doc 解析成功";
    return false;
  }
  const std::string compact = v.dump(-1);
  const std::string pretty = v.dump(2);
  mjs::value back = mjs::value::parse(compact);
  if (!back.dump(-1).empty() && back.dump(-1) != compact) {
    why = "value 紧凑往返不稳定";
    return false;
  }
  mjs::value pretty_back = mjs::value::parse(pretty);
  if (pretty_back.dump(-1) != compact) {
    why = "value 缩进往返不稳定";
    return false;
  }
  // 与 doc 侧同字节
  mjs::doc d = mjs::doc::parse(src, mjs::source_policy::drop);
  if (d.valid() && d.dump(-1) != compact) {
    why = "value 与 doc 的 dump 不同";
    return false;
  }
  return true;
}

bool survive_parse(const std::string& src, std::string& why) {
  mjs::doc d = mjs::doc::parse(src);
  if (!d.valid()) return true;   // 变异成非法文档：干净拒绝，正确
  const std::string first = d.dump(-1);
  mjs::doc again = mjs::doc::parse(first);
  if (!again.valid()) { why = "dump 之后无法解析"; return false; }
  if (again.dump(-1) != first) { why = "dump 往返不稳定"; return false; }
  return true;
}

const char* const kSeeds[] = {
    R"({"a":1,"b":[true,null,"x"],"c":{"d":-0.0,"e":1e308}})",
    R"([{"id":1,"name":"中文","tags":["a","b"]},{"id":2,"name":"\u00e9","tags":[]}])",
    R"({"nested":{"nested":{"nested":[1,2,3,{"k":"v"}]}},"dup":1,"dup":2})",
    R"([0,1,-1,0.0,-0.0,1e308,5e-324,9007199254740993,18446744073709551615,-9223372036854775808])",
    R"({"long":"a\"b\\c\nd\te","empty":"","ctrl":"\u001f"})",
};

}  // namespace

int main(int argc, char** argv) {
  const int n_gen = argc > 1 ? std::atoi(argv[1]) : 150;
  const int n_mut = argc > 2 ? std::atoi(argv[2]) : 400;
  int fails = 0;
  Rng r(0xC0FFEEu);

  // A. 结构生成，三方逐字节一致
  for (int i = 0; i < n_gen; ++i) {
    std::string doc;
    gen_value(doc, r, 0, 6);
    std::string why;
    if (!same_bytes_doc_vs_kernel(doc, why) || !value_roundtrip(doc, why)) {
      if (fails < 5) std::printf("FAIL [gen %d] %s\n  src=%s\n", i, why.c_str(), doc.c_str());
      ++fails;
    }
  }

  // B. 字节变异，撞状态机
  for (int i = 0; i < n_mut; ++i) {
    std::string s = kSeeds[r.below(sizeof kSeeds / sizeof kSeeds[0])];
    const int changes = 1 + static_cast<int>(r.below(3));
    for (int c = 0; c < changes && !s.empty(); ++c) {
      const size_t p = r.below(static_cast<uint32_t>(s.size()));
      s[p] = static_cast<char>(r.below(256));
    }
    std::string why;
    if (!survive_parse(s, why) || !value_roundtrip(s, why)) {
      if (fails < 5) std::printf("FAIL [mut %d] %s\n  src=%s\n", i, why.c_str(), s.c_str());
      ++fails;
    }
  }

  std::printf("fuzz_diff: %d 生成 + %d 变异，失败 %d\n", n_gen, n_mut, fails);
  return fails ? 1 : 0;
}
