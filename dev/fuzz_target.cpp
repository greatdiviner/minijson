// 覆盖引导模糊测试目标（libFuzzer）。
//
// 用法（需要 clang，本机没有，CI 上跑）：
//   clang -O1 -g -fsanitize=fuzzer-no-link,address -c third_party/yyjson/yyjson.c -o yyjson_fz.o
//   clang++ -std=c++20 -O1 -g -fsanitize=fuzzer,address -I. -Ithird_party/yyjson \
//       dev/fuzz_target.cpp yyjson_fz.o -o fuzz_target
//   ./fuzz_target -max_total_time=90 -max_len=4096 -rss_limit_mb=2048
//
// 它守的不变量（任何一条破了就是真 bug，直接 trap 让 libFuzzer 报最小输入）：
//   1. 拒绝要干净：doc 拒的输入，insitu 路径与 value 必须也拒
//   2. 接受要可往返：doc dump 出来的字节必须还能解析，且再 dump 完全不变
//   3. 三路同字节：合法输入经 doc 与 value 写出必须逐字节相同（浮点格式已统一到内核）
//   4. 读操作不许崩：view 的 size/type/取值、路径查询在任意树上都要安全
#include "minijson.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace {

// 只在真出问题时才落这里：trap 会被 libFuzzer 记成 crash 并留下最小输入
[[noreturn]] void boom() {
#if defined(__GNUC__) || defined(__clang__)
  __builtin_trap();
#else
  std::abort();
#endif
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 64 * 1024) return 0;
  const std::string_view s(reinterpret_cast<const char*>(data), size);

  mjs::doc d = mjs::doc::parse(s);
  if (!d.valid()) {
    // 1) 同一份字节换一条解析路径也必须拒
    std::string copy(s);
    if (mjs::doc::parse_insitu(std::move(copy)).valid()) boom();
    mjs::err ec = mjs::err::ok;
    if (mjs::value::parse(s, ec), ec == mjs::err::ok && mjs::nesting_depth(s) <= 512) boom();
    return 0;
  }

  // 2) 合法输入：dump 必须能再解析回来，且字节稳定
  const std::string c = d.dump();
  mjs::doc again = mjs::doc::parse(c, mjs::source_policy::drop);
  if (!again.valid()) boom();
  if (again.dump() != c) boom();
  const std::string i2 = again.dump(2);
  mjs::doc again2 = mjs::doc::parse(i2, mjs::source_policy::drop);
  if (!again2.valid() || again2.dump() != c) boom();

  // 3) 三路同字节（value 有 512 层构建上限，超深合法文档跳过）
  if (mjs::nesting_depth(s) <= 512) {
    mjs::err ec = mjs::err::ok;
    mjs::value v = mjs::value::parse(s, ec);
    if (ec != mjs::err::ok) boom();
    if (v.dump() != c) boom();
    if (v.dump(2) != i2) boom();
  }

  // 4) 读操作安全：对任意树扫一遍尺寸、类型、路径
  std::size_t acc = d.size();
  const mjs::view root = d.root();
  if (root.is_array())
    for (const mjs::view e : root.elements()) acc += e.size() + (e.is_object() ? e.size() : 0);
  if (root.is_object())
    for (const auto kv : root.items()) acc += kv.first.size() + kv.second.size();
  mjs::err ec = mjs::err::ok;
  (void)d.get_path("a.b[0].c", ec);          // 缺路径必须给 err，不许崩
  (void)d.get_path("", ec);                  // 根
  (void)d.find_path(mjs::path("x"));
  if (acc == 0xDEADBEEFCAFEBABEull) boom();  // 让 acc 不被优化掉
  return 0;
}
