// 并发契约回归（由 dev/gate.sh 第 11 项以 -fsanitize=thread 编译运行）：
//   1. 同一个 doc 被两个线程同时 dump(...) —— 之前这里是 data race（no_esc 缓存），已改为原子；
//   2. 每个线程各自从 doc 派生 view 再 dump —— 本来就是各自对象，应当干净。
// 两者都必须与单线程结果逐字节一致，且 TSan 不得报任何 race。
#include "minijson.h"

#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

int main() {
  const std::string src =
      R"({"a":1,"b":[1,2,3],"c":"x\ty","d":{"e":true},"f":1.5,"g":null,"h":"q\"r"})";
  mjs::doc d = mjs::doc::parse(src);
  if (!d) { std::printf("parse failed\n"); return 1; }
  const std::string ref_c = d.dump();
  const std::string ref_i = d.dump(2);

  std::atomic<int> bad{0};
  std::vector<std::thread> ts;
  for (int t = 0; t < 2; ++t) {
    ts.emplace_back([&] {
      int local = 0;
      for (int i = 0; i < 4000; ++i) {
        if (d.dump() != ref_c) ++local;          // 共享 doc，const dump
        if (d.dump(2) != ref_i) ++local;
        mjs::view v = d.root();                  // 每线程自己的 view
        if (v.dump() != ref_c) ++local;
        if (v.to_value().dump() != ref_c) ++local;
      }
      if (local) bad.fetch_add(1);
    });
  }
  for (auto& t : ts) t.join();

  std::printf("shared doc dump + per-thread view dump: %s\n", bad.load() ? "MISMATCH" : "consistent");
  return bad.load() ? 1 : 0;
}
