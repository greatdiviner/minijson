// 真实报文对拍门禁：拿真实协议形状的报文（不是随机树）逐份过同一条不变量链。
//
//   dev/gen_realworld.py 生成 data/realworld/*.json；也可以给一个抓来的真实流量目录：
//     MJS_CORPUS_DIR=/path/to/captured/json dev/realworld_gate data/realworld
//   目录下所有 *.json 都会被跑一遍，MJS_CORPUS_MAX 限制份数（默认全部）。
//
// 每份文件都要同时满足：
//   A 解析：doc::parse 接受；view 根可读
//   B 序列化一致：本库三种出口（view/value/doc）与裸内核逐字节相同，紧凑与缩进 2 都查
//   C 可变文档：value::parse 的结果与 doc 同字节；就地改一处后往返仍然稳定
//   D 三种输入形态同一结果：string / 流 / insitu（带 padding）互相对齐；keep 的 source() 等于原文
//   E 出口契约：dump_to(char*, cap) 在 cap=输出+1 与 cap=输出*2 下都等于 dump()，cap 少 1 字节返回 0
//   F 与 nlohmann 逐节点一致（设置 NLOHMANN_INC 时）：种类、数值、字符串字节、对象键集合
//   G 路径抽样：从树上自动生成 200 条路径，find_path 的结果必须与直接遍历取到的节点逐字节相同
//   H 规模：nesting_depth(s) 与遍历算出的最大嵌套深度相等
//
// 失败时打印文件名 + 哪条不变量 + 首个差异位置，并以非零码退出。
#include "minijson.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>
#include <sstream>
#include <algorithm>
#include <filesystem>
#if defined(MJ_HAVE_NLOHMANN)
#include <nlohmann/json.hpp>
#endif

namespace {

int g_fail = 0;
int g_files = 0;
long long g_nodes = 0;
long long g_paths = 0;

void fail(const char* file, const char* inv, const std::string& why) {
  std::printf("FAIL %s [%s] %s\n", file, inv, why.c_str());
  ++g_fail;
}

bool read_file(const std::string& path, std::string& out) {
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  std::fseek(f, 0, SEEK_END);
  const long n = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  out.resize(static_cast<size_t>(n > 0 ? n : 0));
  const size_t got = out.empty() ? 0 : std::fread(&out[0], 1, out.size(), f);
  std::fclose(f);
  return got == out.size();
}

// 首个差异位置的简短说明：只报偏移与两侧片段，便于直接跳到语料那一行
std::string diff_msg(std::string_view a, std::string_view b) {
  size_t i = 0;
  const size_t n = a.size() < b.size() ? a.size() : b.size();
  while (i < n && a[i] == b[i]) ++i;
  if (i == n && a.size() == b.size()) return "相等";
  auto ctx = [](std::string_view s, size_t at) {
    const size_t lo = at > 24 ? at - 24 : 0;
    const size_t hi = at + 24 < s.size() ? at + 24 : s.size();
    return std::string(s.substr(lo, hi - lo));
  };
  char buf[64];
  std::snprintf(buf, sizeof buf, "偏移 %zu (a=%zu b=%zu) a[..]=\"", i, a.size(), b.size());
  return std::string(buf) + ctx(a, i) + "\" b[..]=\"" + ctx(b, i) + "\"";
}

// ---- 遍历工具 ----
bool simple_key(std::string_view k) {
  if (k.empty()) return false;
  for (char c : k)
    if (c == '.' || c == '[' || c == ']' || c == '\'') return false;  // 语法里没有转义，只能退化成跳过
  return true;
}

std::string join_key(const std::string& parent, std::string_view k) {
  if (!simple_key(k)) return parent;  // 不可表达 → 调用方跳过
  return parent.empty() ? std::string(k) : parent + "." + std::string(k);
}

struct walk_stats {
  long long nodes = 0;
  int depth = 0;
};

// 层数口径与 mjs::nesting_depth 对齐：根容器算 1 层（`{}` 是 1，`[[1]]` 是 2）。
void walk(mjs::view v, int depth_of_parent_container, walk_stats& st) {
  ++st.nodes;
  if (!v.is_structured()) return;
  const int d = depth_of_parent_container + 1;
  if (d > st.depth) st.depth = d;
  if (v.is_array()) {
    for (auto e : v.elements()) walk(e, d, st);
  } else {
    for (auto kv : v.items()) walk(kv.second, d, st);
  }
}

// 从树上均匀抽样路径：每个叶子都登记，最后按步长取 200 条
void collect_paths(mjs::view v, const std::string& p, std::vector<std::string>& out, size_t limit) {
  const bool leaf = !v.is_array() && !v.is_object();
  if (leaf && !p.empty()) {
    out.push_back(p);
    return;
  }
  if (v.is_array()) {
    size_t i = 0;
    for (auto e : v.elements()) {
      if (out.size() >= limit * 40) return;  // 上限保护：超大语料也只抽这么多候选
      collect_paths(e, p + "[" + std::to_string(i++) + "]", out, limit);
    }
  } else if (v.is_object()) {
    for (auto kv : v.items()) {
      const std::string k(kv.first);
      if (!simple_key(k)) continue;
      if (out.size() >= limit * 40) return;
      collect_paths(kv.second, join_key(p, kv.first), out, limit);
    }
  }
}

#if defined(MJ_HAVE_NLOHMANN)
using nljson = nlohmann::json;

// F：逐节点比对（对象按键查，不比插入顺序——nlohmann 默认是 std::map，键有序）
bool cmp_nl(const char* file, mjs::view v, const nljson& j, std::string path) {
  if (path.empty()) path = "$";
  auto bad = [&](const std::string& why) {
    fail(file, "F/nlohmann", path + ": " + why);
    return false;
  };
  switch (j.type()) {
    case nljson::value_t::null: return v.is_null() ? true : bad("本库不是 null");
    case nljson::value_t::boolean:
      if (!v.is_bool()) return bad("本库不是 bool");
      if (v.as<bool>(false) != j.get<bool>()) return bad("bool 值不同");
      return true;
    case nljson::value_t::number_integer:
      if (!v.is_int()) return bad("本库不是 int（种类不同）");
      if (v.as<int64_t>(0) != j.get<int64_t>()) return bad("int 值不同");
      return true;
    case nljson::value_t::number_unsigned: {
      // 语义差异是**已知且有意的**：nlohmann 把非负整数当 unsigned（type 6），并且
      // is_number_integer() 对它也为真；本库把"装得进 int64"的非负整数报 integer，
      // 只有装不下的才报 uinteger。所以这里按数值比，不按种类比。
      if (!v.is_int() && !v.is_uint()) return bad("本库不是整数（种类不同）");
      const uint64_t want = j.get<uint64_t>();
      const uint64_t got = v.is_uint() ? v.as<uint64_t>(0) : static_cast<uint64_t>(v.as<int64_t>(0));
      if (got != want) return bad("无符号整数数值不同");
      return true;
    }
    case nljson::value_t::number_float: {
      if (!v.is_double()) return bad("本库不是 double（种类不同）");
      // 两边都用正确舍入的 strtod 家族；逐位比较，不做容差（有容差就盖住了精度丢失）
      const double a = v.as<double>(0.0), b = j.get<double>();
      if (std::memcmp(&a, &b, sizeof a) != 0) {
        char buf[96];
        std::snprintf(buf, sizeof buf, "double 位不同 %.17g vs %.17g", a, b);
        return bad(buf);
      }
      return true;
    }
    case nljson::value_t::string: {
      if (!v.is_string()) return bad("本库不是 string");
      const std::string_view a = v.sv();
      const std::string& b = j.get_ref<const std::string&>();
      if (a.size() != b.size() || std::memcmp(a.data(), b.data(), a.size()) != 0)
        return bad("字符串字节不同（" + diff_msg(a, b) + "）");
      return true;
    }
    case nljson::value_t::array: {
      if (!v.is_array()) return bad("本库不是 array");
      if (v.size() != j.size()) return bad("数组长度不同");
      size_t i = 0;
      for (auto e : v.elements()) {
        if (!cmp_nl(file, e, j[i], path + "[" + std::to_string(i) + "]")) return false;
        ++i;
      }
      return true;
    }
    case nljson::value_t::object: {
      if (!v.is_object()) return bad("本库不是 object");
      if (v.size() != j.size()) return bad("对象成员数不同");
      for (auto kv : v.items()) {
        const std::string k(kv.first);
        auto it = j.find(k);
        if (it == j.end()) return bad("nlohmann 缺键 \"" + k + "\"");
        if (!cmp_nl(file, kv.second, *it, path + "." + k)) return false;
      }
      return true;
    }
    default: return bad("nlohmann 出现未知类型");
  }
}
#endif  // MJ_HAVE_NLOHMANN

// 内核自己的写器（只读文档 -> 字符串），用来做 B 的基准
std::string kernel_write(mjs::doc& d, int indent) {
  yyjson_write_flag flg = 0;
  if (indent == 2) flg = YYJSON_WRITE_PRETTY_TWO_SPACES;
  else if (indent == 4) flg = YYJSON_WRITE_PRETTY;
  size_t len = 0;
  char* p = yyjson_val_write_opts(mjs::detail::raw(d.root()), flg, nullptr, &len, nullptr);
  std::string out(p ? p : "", p ? len : 0);
  std::free(p);
  return out;
}

void check_file(const std::string& path) {
  const char* file = path.c_str();
  std::string text;
  if (!read_file(path, text)) { fail(file, "读", "打不开"); return; }
  ++g_files;

  // 去掉 BOM：真实抓包里有，内核也吃，但 source() 的契约是"去掉 BOM 之后的原文"
  std::string_view body(text);
  if (body.size() >= 3 && static_cast<unsigned char>(body[0]) == 0xEF &&
      static_cast<unsigned char>(body[1]) == 0xBB && static_cast<unsigned char>(body[2]) == 0xBF)
    body.remove_prefix(3);

  // ---- A 解析 ----
  mjs::err ec{};
  size_t bad_pos = 0;
  mjs::doc d = mjs::doc::parse(body, ec, bad_pos);
  if (ec != mjs::err::ok) {
    fail(file, "A/parse", std::string("拒绝于偏移 ") + std::to_string(bad_pos));
    return;
  }
  if (!d) { fail(file, "A/parse", "valid() 为假"); return; }
  if (d.has_source()) fail(file, "A/source", "默认 drop 却保留了源文本");

  // ---- B 三种出口 vs 裸内核（紧凑 + 缩进 2）----
  for (int ind : {-1, 2}) {
    const std::string kern = kernel_write(d, ind == -1 ? 0 : ind);
    const std::string got_doc = d.dump(ind);
    const std::string got_root = d.root().dump(ind);
    if (got_doc != kern) fail(file, "B/doc", "indent " + std::to_string(ind) + " " + diff_msg(got_doc, kern));
    if (got_root != kern) fail(file, "B/view", "indent " + std::to_string(ind) + " " + diff_msg(got_root, kern));
  }

  // ---- C 可变文档 ----
  {
    mjs::value v = mjs::value::parse(body);
    if (!v.valid()) { fail(file, "C/value", "parse 失败"); return; }
    if (v.dump() != d.dump()) fail(file, "C/value", "与 doc 不同 " + diff_msg(v.dump(), d.dump()));
    // 就地改一处再往返：改的是"最后一个成员/元素"，对空文档则跳过
    if (v.is_object()) {
      v.add("__probe__", 1);
      if (v.size() != d.root().size() + 1) fail(file, "C/mutate", "add 之后成员数不对");
      v.erase("__probe__");
    } else if (v.is_array()) {
      v.push_back(std::string_view("probe"));
      v.erase(v.size() - 1);
    }
    if (v.dump() != d.dump()) fail(file, "C/mutate", "改回之后字节不再一致 " + diff_msg(v.dump(), d.dump()));
    const std::string again = v.dump();
    mjs::value v2 = mjs::value::parse(again);
    if (!v2.valid() || v2.dump() != again) fail(file, "C/roundtrip", "value 往返不稳定");
  }

  // ---- D 三种输入形态 ----
  {
    std::string copy(body);
    std::string padded = copy;
    padded.reserve(copy.size() + 8);  // insitu 需要末尾 8 字节可写
    mjs::doc di = mjs::doc::parse_insitu(std::move(padded));
    if (!di || di.dump() != d.dump()) fail(file, "D/insitu", di ? "字节不同" : "解析失败");
    if (di.has_source()) fail(file, "D/insitu", "insitu 不该再有源文本");

    mjs::doc dk = mjs::doc::parse(body, mjs::source_policy::keep);
    if (!dk || !dk.has_source()) fail(file, "D/keep", "keep 却没留下源文本");
    else if (dk.source() != body) fail(file, "D/keep", "source 与原文不同");

    std::istringstream is{std::string(body)};
    mjs::doc ds = mjs::doc::parse(is);
    if (!ds || ds.dump() != d.dump()) fail(file, "D/stream", "流解析结果不同");
  }

  // ---- E 出口契约 ----
  {
    const std::string want = d.dump();
    std::vector<char> tight(want.size() + 1);
    const size_t n1 = d.dump_to(tight.data(), tight.size());
    if (n1 != want.size() || std::string(tight.data()) != want)
      fail(file, "E/dump_to", "cap=输出+1 不一致");
    std::vector<char> roomy(want.size() * 2 + 64);
    const size_t n2 = d.dump_to(roomy.data(), roomy.size());
    if (n2 != want.size() || std::string(roomy.data()) != want)
      fail(file, "E/dump_to", "cap=输出*2 不一致");
    if (!want.empty()) {
      std::vector<char> small(want.size());  // 少一个字节
      if (d.dump_to(small.data(), small.size()) != 0) fail(file, "E/dump_to", "容量不足却没有返回 0");
    }
    mjs::value v = mjs::value::parse(body);
    std::vector<char> mb(want.size() * 2 + 64);
    if (v.dump_to(mb.data(), mb.size()) != want.size() || std::string(mb.data()) != want)
      fail(file, "E/dump_to", "value 层不一致");
    if (v.dump_view() != want) fail(file, "E/dump_view", "与 dump() 不同");
  }

  // ---- F 与 nlohmann 一致 ----
#if defined(MJ_HAVE_NLOHMANN)
  {
    nljson j = nljson::parse(body, nullptr, false);
    if (j.is_discarded()) fail(file, "F/nlohmann", "nlohmann 拒绝，但本库接受");
    else cmp_nl(file, d.root(), j, "");
  }
#endif

  // ---- G 路径抽样 ----
  {
    std::vector<std::string> paths;
    collect_paths(d.root(), "", paths, 200);
    if (paths.size() > 200) {
      std::vector<std::string> sampled;
      const size_t step = paths.size() / 200;
      for (size_t i = 0; i < paths.size() && sampled.size() < 200; i += step) sampled.push_back(paths[i]);
      paths.swap(sampled);
    }
    for (const std::string& p : paths) {
      const mjs::view got = d.find_path(p);
      if (!got) { fail(file, "G/path", "找不到 " + p); continue; }
      // 与"逐段手工走一遍"对照：这里用路径末段的直接访问重建同一个节点
      const std::string a = got.dump();
      mjs::view cur = d.root();
      size_t i = 0;
      bool ok = true;
      while (ok && i < p.size()) {
        if (p[i] == '[') {
          size_t j = i + 1, idx = 0;
          while (j < p.size() && p[j] != ']') idx = idx * 10 + static_cast<size_t>(p[j++] - '0');
          if (j >= p.size()) { ok = false; break; }
          cur = cur[idx];
          i = j + 1;
          if (i < p.size() && p[i] == '.') ++i;   // "[12].Size" 里的点

        } else {
          size_t j = i;
          while (j < p.size() && p[j] != '.' && p[j] != '[') ++j;
          cur = cur[std::string_view(p.data() + i, j - i)];
          i = j == p.size() ? j : (p[j] == '.' ? j + 1 : j);
        }
        if (!cur) { ok = false; }
      }
      if (!ok || cur.dump() != a) fail(file, "G/path", "路径 " + p + " 与直接遍历不一致");
      ++g_paths;
    }
  }

  // ---- H 规模 ----
  {
    walk_stats st;
    walk(d.root(), 0, st);
    g_nodes += st.nodes;
    const size_t nd = mjs::nesting_depth(body);
    if (static_cast<int>(nd) != st.depth)
      fail(file, "H/depth", "nesting_depth=" + std::to_string(nd) + " 遍历=" + std::to_string(st.depth));
    std::printf("  %-24s %7zu B  %6lld 节点  深 %d\n", path.substr(path.find_last_of('/') + 1).c_str(),
                text.size(), st.nodes, st.depth);
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> files;
  for (int i = 1; i < argc; ++i) {
    // 目录展开由 shell 的 *.json 完成（CI 与 gate 都这么调），这里只处理文件名
    files.push_back(argv[i]);
  }
  // 抓来的真实流量目录：std::filesystem 而不是 popen —— Windows 上没有 popen，
  // 而这一项也要能在本机 Windows/CI 上直接跑。
  const char* extra = std::getenv("MJS_CORPUS_DIR");
  if (extra && *extra) {
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(extra, ec);
         !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
      if (!it->is_regular_file(ec)) continue;
      if (it->path().extension() == ".json") files.push_back(it->path().string());
    }
    if (ec) std::printf("警告：列目录 %s 失败：%s\n", extra, ec.message().c_str());
  }
  if (files.empty()) {
    std::printf("用法: realworld_gate <file.json>... 或设置 MJS_CORPUS_DIR=<目录>\n");
    return 2;
  }
  const char* maxs = std::getenv("MJS_CORPUS_MAX");
  if (maxs && *maxs) {
    const size_t m = static_cast<size_t>(std::strtoul(maxs, nullptr, 10));
    if (m && files.size() > m) files.resize(m);
  }
  std::sort(files.begin(), files.end());

  std::printf("== 真实报文对拍：%zu 份 ==\n", files.size());
  for (const std::string& f : files) check_file(f);
  std::printf("-- %d 份 / %lld 节点 / %lld 条路径 / 失败 %d --\n", g_files, g_nodes, g_paths, g_fail);
  if (g_fail) { std::printf("真实报文对拍失败\n"); return 1; }
  std::printf("真实报文对拍通过\n");
  return 0;
}
