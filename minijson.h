// minijson.h —— 单头 JSON 库
//
// 两层能力，一个头文件：
//   1) 只读视图 doc/view/path —— 解析与遍历全部交给内置的 yyjson 内核，
//      本层只做接口转换：所有转发 inline、无虚函数、不抛异常、不额外构造
//      std::string；根序列化直接调内核写器，因此与裸 yyjson 等价。
//   2) 可写值 value —— 内置可变 JSON 树，构造、修改、序列化、流式 IO。
//      只在需要改动时才把视图转成 value（to_value()），读多写少时不必付费。
//
// 语义分工（这是本库与「单一值语义库」最大的不同）：
//   view 是视图：字符串是 string_view 指进 doc 的缓冲，零拷贝，但 doc 必须活得比
//   view 长。要自持、可改写的值请用 value。两者用 to_value() 显式连接，不隐式互转。
//
// 相对 nlohmann/json 更宽松的地方：
//   - 读不存在的键返回无效视图，读它得到默认值：不抛、不创建 null、不污染数据；
//   - 需要区分「缺失」与「null」时用 contains() / get(key, ec)；要"缺了就无效"用 operator[]，
//     value 上则是 find()（视图本来就不插入，所以视图侧没有 find）；
//   - 路径 a.b[2].c 可编译成 path 复用，一律走 find_path() / get_path(p, ec)，绝不嗅探：
//     键名里带点（"a.b"、"example.com"）太常见，靠嗅探决定语义会静默取到别的值。
//
// 依赖 yyjson（MIT）。yyjson.c 必须与本头一起编译。
#ifndef MINIJSON_H
#define MINIJSON_H

#define MINIJSON_VERSION_MAJOR 2
#define MINIJSON_VERSION_MINOR 0
#define MINIJSON_VERSION_PATCH 0
#define MINIJSON_DETAIL_STRINGIFY_HELPER(x) #x
#define MINIJSON_DETAIL_STRINGIFY(x) MINIJSON_DETAIL_STRINGIFY_HELPER(x)
#define MINIJSON_VERSION_STRING                                   \
  MINIJSON_DETAIL_STRINGIFY(MINIJSON_VERSION_MAJOR) "."          \
  MINIJSON_DETAIL_STRINGIFY(MINIJSON_VERSION_MINOR) "."          \
  MINIJSON_DETAIL_STRINGIFY(MINIJSON_VERSION_PATCH)

#include <atomic>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <ostream>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(__SSE2__)
#include <immintrin.h>
#endif

#include "yyjson.h"

// ---- 编译器适配：只在这里出现编译器名字，其余代码不认编译器 ----
// MSVC 没有 __attribute__ / __builtin_ctz，这两处是它唯一编不过的原因。
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define MJ_NOINLINE __declspec(noinline)
#define MJ_ALWAYS_INLINE __forceinline
#else
#define MJ_NOINLINE __attribute__((noinline))
#define MJ_ALWAYS_INLINE inline __attribute__((always_inline))
#endif

namespace mjs {
namespace detail {
#if defined(_MSC_VER) && !defined(__clang__)
inline unsigned ctz32(unsigned v) { unsigned long r = 0; _BitScanForward(&r, v); return static_cast<unsigned>(r); }
inline unsigned ctz64(unsigned long long v) { unsigned long r = 0; _BitScanForward64(&r, v); return static_cast<unsigned>(r); }
#else
inline unsigned ctz32(unsigned v) { return static_cast<unsigned>(__builtin_ctz(v)); }
inline unsigned ctz64(unsigned long long v) { return static_cast<unsigned>(__builtin_ctzll(v)); }
#endif
}  // namespace detail
}  // namespace mjs

namespace mjs {

// ============================================================================
//  错误码
// ============================================================================
// 错误码：缺失用名词族（no_such_*），语法错用 bad_*，类型不符用 *_mismatch —— 三族三种后缀，
// 不再出现 bad/wrong 两个同义形容词。每一个值都能被真实 API 产出（api_gate 逐个断言）。
enum class err : uint8_t {
  ok = 0,
  no_such_key,
  no_such_index,
  type_mismatch,
  bad_path,
  bad_syntax
};

// 注释开关。parse(s, comments::allow) 在调用点自解释，parse(s, true) 不自解释。
enum class comments : uint8_t { reject = 0, allow = 1 };

// 一遍扫描求最大嵌套层数：只数 { 与 [ ，字符串内容与转义不参与。
// 用途是决定「要不要对不可信输入调用 to_value()」：内核解析用显式栈、不递归，
// 任意深度都安全；而 to_value() 是递归深拷贝，约 2 万层会耗尽调用栈。
inline size_t nesting_depth(std::string_view s) noexcept {
  size_t depth = 0, max = 0;
  bool in_str = false, esc = false;
  for (const char c : s) {
    if (in_str) {
      if (esc) esc = false;
      else if (c == '\\') esc = true;
      else if (c == '"') in_str = false;
      continue;
    }
    if (c == '"') in_str = true;
    else if (c == '{' || c == '[') { ++depth; if (depth > max) max = depth; }
    else if ((c == '}' || c == ']') && depth) --depth;
  }
  return max;
}

inline const char* err_name(err e) {
  switch (e) {
    case err::ok: return "ok";
    case err::no_such_key: return "no_such_key";
    case err::no_such_index: return "no_such_index";
    case err::type_mismatch: return "type_mismatch";
    case err::bad_path: return "bad_path";
    case err::bad_syntax: return "bad_syntax";
  }
  return "?";
}

class view;
class doc;
class value;

// ============================================================================
//  detail：实现细节。公开面只留 view/doc/value/path/kind/err/comments 与少数自由函数，
//  其余一律收在这里，免得 IDE 补全和文档被 outbuf / put_* / hex_digits 这类名字占满。
// ============================================================================
namespace detail {

// 序列化统一入口（实现见文件后半段）：源码区间用于判定"这个串需不需要转义"
// 整篇交给内核写器（定义见文件后半段）：内核一次分配出完整输出
inline std::string write_root(yyjson_doc* d, yyjson_write_flag flags);

// ---- 零分配输出路径 ----
// 内核的 yyjson_val_write_buf() 直接写进调用方缓冲、自身不做任何分配，而且接受
// 任意子树（不只是整篇根）。所以本库所有 dump 都可以走它：
//   dump_to(char*, cap) -> 0 分配、0 拷贝（比内核自己的 yyjson_write 还省一次 malloc）
//   dump_view()         -> 0 分配、0 拷贝，返回指向线程私有缓冲的 string_view
//   dump(std::string&)  -> 复用 out 已有容量，容量够时 0 分配
// 内核只表达 0 / 2 / 4 三档缩进，其余缩进仍由本库写器负责。
inline bool kernel_indent(int indent) {
  return indent == -1 || indent == 2 || indent == 4;
}

inline yyjson_write_flag flag_for(int indent) {
  if (indent == 2) return YYJSON_WRITE_PRETTY_TWO_SPACES;
  if (indent == 4) return YYJSON_WRITE_PRETTY;
  return YYJSON_WRITE_NOFLAG;
}

// 输出容量估计：紧凑约等于源长度，缩进按档位放大。估计不准也没关系，
// 调用方会在失败时倍增重试，稳态下（复用缓冲）不再重试也不重新分配。
// 紧凑输出通常与源等长，但数字重排/转义会让它略长；留 12.5% + 256B 余量，
// 否则「估计恰好差几百字节」会让每轮都先失败一次再重试，等于白写一遍。
inline size_t est_out(size_t in_len, int indent) {
  const size_t base = in_len ? in_len : 4096;
  const size_t slack = base / 8 + 256;
  if (indent < 0) return base + slack;
  if (indent == 2) return base * 2 + slack * 2;
  if (indent == 4) return base * 3 + slack * 4;
  return base * 4 + slack * 4;
}

// 线程私有输出缓冲。dump_view() 的返回值指向它，下一次本线程调用即失效。
// 用 thread_local 而不是 doc 的成员，是为了让 const 的 dump_view() 不写 doc ——
// 多个线程读同一个 doc 才不会产生数据竞争（并发契约不变）。
inline char* tl_out(size_t need) {
  static thread_local std::unique_ptr<char[]> buf;
  static thread_local size_t cap = 0;
  if (need > cap) {
    buf.reset(new (std::nothrow) char[need]);
    cap = buf ? need : 0;
  }
  return buf.get();
}

// 写任意子树进调用方缓冲；容量不足返回 0（内核要求缓冲略大于输出）。
inline size_t write_val(char* buf, size_t cap, yyjson_val* v, int indent) {
  if (!buf || !cap || !v) return 0;
  yyjson_write_err e{};
  return yyjson_val_write_buf(buf, cap, v, flag_for(indent), &e);
}

// 估计容量 -> 写 -> 失败倍增，最多 4 轮；成功返回字节数（缓冲由 tl_out 持有）
inline size_t write_val_grow(yyjson_val* v, int indent, size_t in_len) {
  size_t need = est_out(in_len, indent);
  for (int i = 0; i < 6; ++i) {
    char* b = tl_out(need);
    if (!b) return 0;
    const size_t n = write_val(b, need, v, indent);
    if (n) return n;
    need *= 2;
  }
  return 0;
}

// 写进调用方缓冲的统一步骤。先试零拷贝直写；但内核的空间预估偏保守 ——
// 实测需要输出之外再加 40~225 字节（终止符与少量预留），调用方按输出长度
// 给缓冲就会失败。此时不再要求调用方猜更大的容量：退回线程缓冲再拷一次，
// 只要 cap 装得下输出加终止符就成功。于是契约变成稳定的「cap >= 输出长度+1」，
// 而容量真的够时仍然一个字节都不多搬。
inline size_t write_to_caller(char* buf, size_t cap, yyjson_val* v, int indent, size_t in_len) {
  if (!buf || !cap) return 0;
  const size_t direct = write_val(buf, cap, v, indent);
  if (direct) return direct;
  const size_t n = write_val_grow(v, indent, in_len);
  if (!n || n + 1 > cap) return 0;
  std::memcpy(buf, tl_out(n), n);
  buf[n] = '\0';
  return n;
}

// 冷路径（非标准缩进）：把本库写器的结果搬进同一个线程缓冲，语义与内核路径统一
inline std::string_view to_tl(const std::string& s) {
  char* b = tl_out(s.size() + 1);
  if (!b) return {};
  if (!s.empty()) std::memcpy(b, s.data(), s.size());
  return std::string_view(b, s.size());
}

// 序列化：字符串转义（批量拷贝不需转义的整段，只对真正要转义的字节做单字节处理）
// 逐字节分类表：1 = 需要转义（'"'、'\\'、<0x20）。标量兜底路径一次表查顶掉三次比较，
// 转义密集语料里这段标量走位是主要成本（esc：−5%）。
struct spec_tab {
  uint8_t t[256];
  constexpr spec_tab() : t{} {
    t[static_cast<uint8_t>('"')] = 1;
    t[static_cast<uint8_t>('\\')] = 1;
    for (int i = 0; i < 0x20; ++i) t[i] = 1;
  }
  constexpr uint8_t operator[](unsigned char c) const { return t[c]; }
};
inline constexpr spec_tab k_spec{};

MJ_NOINLINE void dump_string(std::string& o, std::string_view s) {
  const char* p = s.data();
  const size_t len = s.size();
  o.push_back('"');
  size_t k = 0;
#if defined(__SSE2__)
  const __m128i v_q = _mm_set1_epi8('"'), v_b = _mm_set1_epi8('\\'), v_lim = _mm_set1_epi8(0x1F);
#endif
  while (k < len) {
    size_t j = k;
#if defined(__SSE2__) && defined(__AVX2__)
    while (len - j >= 32) {
      const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + j));
      const __m256i low = _mm256_cmpeq_epi8(_mm256_subs_epu8(v, _mm256_set1_epi8(0x1F)), _mm256_setzero_si256());
      const __m256i hit = _mm256_or_si256(low, _mm256_or_si256(_mm256_cmpeq_epi8(v, _mm256_set1_epi8('"')),
                                                           _mm256_cmpeq_epi8(v, _mm256_set1_epi8('\\'))));
      if (!_mm256_movemask_epi8(hit)) { j += 32; continue; }
      j += static_cast<size_t>(detail::ctz32(static_cast<unsigned>(_mm256_movemask_epi8(hit))));
      goto found;
    }
#endif
#if defined(__SSE2__)
    while (len - j >= 16) {
      const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + j));
      const __m128i low = _mm_cmpeq_epi8(_mm_subs_epu8(v, v_lim), _mm_setzero_si128());
      const __m128i hit = _mm_or_si128(low, _mm_or_si128(_mm_cmpeq_epi8(v, v_q), _mm_cmpeq_epi8(v, v_b)));
      if (!_mm_movemask_epi8(hit)) { j += 16; continue; }
      j += static_cast<size_t>(detail::ctz32(static_cast<unsigned>(_mm_movemask_epi8(hit))));
      goto found;
    }
#endif
    while (j < len && !k_spec[static_cast<unsigned char>(p[j])]) ++j;
  found:
    if (j > k) o.append(p + k, j - k);
    if (j >= len) break;
    {
      const unsigned char u = static_cast<unsigned char>(p[j]);
      if (u == '"') o.append("\\\"", 2);
      else if (u == '\\') o.append("\\\\", 2);
      else if (u == '\n') o.append("\\n", 2);
      else if (u == '\t') o.append("\\t", 2);
      else if (u == '\r') o.append("\\r", 2);
      else if (u == '\b') o.append("\\b", 2);
      else if (u == '\f') o.append("\\f", 2);
      else {
        static const char* hex = "0123456789abcdef";
        const char e[6] = {'\\', 'u', '0', '0', hex[u >> 4], hex[u & 0xF]};
        o.append(e, 6);
      }
    }
    k = j + 1;
  }
  o.push_back('"');
}

// 浮点输出：to_chars 对整值 double 会输出 "1"、对负零输出 "-0"，
// 重新解析就变成整数并丢掉负零符号。补上小数位，保证往返仍是 double。
inline void dump_double(std::string& o, double v) {
  char tmp[32];
  const auto r = std::to_chars(tmp, tmp + sizeof tmp, v);
  const size_t n = static_cast<size_t>(r.ptr - tmp);
  bool typed = false;
  for (size_t i = 0; i < n; ++i) {
    const char c = tmp[i];
    if (c == '.' || c == 'e' || c == 'E' || c == 'n' || c == 'i') { typed = true; break; }
  }
  o.append(tmp, n);
  if (!typed) o += ".0";
}


// ---------------------------------------------------------------- 输出缓冲
// 序列化的真实成本不在转义，而在逐片 append 的容量检查与小段拷贝：
// 预分配一段缓冲、按指针推进，最后一次性裁剪，可把这项成本压到接近纯拷贝。
inline const char k2[] =
    "00010203040506070809""10111213141516171819""20212223242526272829""30313233343536373839"
    "40414243444546474849""50515253545556575859""60616263646566676869""70717273747576777879"
    "80818283848586878889""90919293949596979899";

// 小段拷贝（长度是编译期常量，内联成定长装载）。outbuf::put 与域名写出共用。
inline void copy_bytes_inline(char* dst, const char* src, size_t n) {
  if (n >= 16) { std::memcpy(dst, src, 16); std::memcpy(dst + n - 16, src + n - 16, 16); return; }
  if (n >= 8) { std::memcpy(dst, src, 8); std::memcpy(dst + n - 8, src + n - 8, 8); return; }
  if (n >= 4) { std::memcpy(dst, src, 4); std::memcpy(dst + n - 4, src + n - 4, 4); return; }
  if (n) {
    dst[0] = src[0];
    if (n >= 2) dst[1] = src[1];
    if (n >= 3) dst[2] = src[2];
  }
}

class outbuf {
 public:
  outbuf(std::string& s, size_t extra) : s_(s) {
    const size_t base = s_.size();
    s_.resize(base + extra);
    p_ = s_.data() + base;
    end_ = s_.data() + s_.size();
  }
  void reserve_more(size_t need) {
    const size_t used = static_cast<size_t>(p_ - s_.data());
    size_t cap = s_.size() * 2;
    while (cap - used < need) cap *= 2;
    s_.resize(cap);
    p_ = s_.data() + used;
    end_ = s_.data() + cap;
  }
  void put(char c) {
    if (p_ == end_) reserve_more(1);
    *p_++ = c;
  }
  void put(const char* d, size_t n) {
    if (static_cast<size_t>(end_ - p_) < n) reserve_more(n);
    // 转义密集的文档每命中一次只写出 2~6 字节；可变长 memcpy 每次都走 libc 调用
    // （~3-5ns），实测这是转义侧的主要成本。定长装载能内联成 1~2 条指令。
    if (n <= 16) copy_bytes_inline(p_, d, n);
    else std::memcpy(p_, d, n);
    p_ += n;
  }
  // 0..99：一位数单字节、两位数一次两字节写（表按 2*v 取，末字节即个位）
  void put2(unsigned v) {
    if (end_ - p_ < 2) reserve_more(2);
    if (v < 10) { *p_++ = static_cast<char>('0' + v); return; }
    std::memcpy(p_, k2 + 2 * v, 2);
    p_ += 2;
  }
  void put_repeat(char c, size_t n) {
    if (static_cast<size_t>(end_ - p_) < n) reserve_more(n);
    std::memset(p_, c, n);
    p_ += n;
  }
  void finish() { s_.resize(static_cast<size_t>(p_ - s_.data())); }
  bool full() const { return p_ == end_; }
  void maybe_grow(size_t need) {
    if (static_cast<size_t>(end_ - p_) < need) reserve_more(need);
  }
  char* cur() { return p_; }
  char* lim() { maybe_grow(64); return end_; }
  void advance(size_t n) { p_ += n; }

 private:
  std::string& s_;
  char* p_;
  char* end_;
};


// 小段拷贝：键名与短串绝大多数在 16 字节以内，走 libc memcpy 要吃调度开销；
// 定长装载用重叠读写，读只在串内部重叠（安全），写靠 maybe_grow 预留的余量。
inline void copy_bytes(char* dst, const char* src, size_t n) {
  if (n >= 32) { std::memcpy(dst, src, n); return; }
  if (n >= 16) { std::memcpy(dst, src, 16); std::memcpy(dst + n - 16, src + n - 16, 16); return; }
  if (n >= 8) { std::memcpy(dst, src, 8); std::memcpy(dst + n - 8, src + n - 8, 8); return; }
  if (n >= 4) { std::memcpy(dst, src, 4); std::memcpy(dst + n - 4, src + n - 4, 4); return; }
  if (n) {
    dst[0] = src[0];
    if (n >= 2) dst[1] = src[1];
    if (n >= 3) dst[2] = src[2];
  }
}

// 对象成员一次写出："key":  或 "key":"value"（两边都不用转义时）。
// 逐段写要 3~5 次容量检查 + 5 次 store，合并后一次检查、一次连续 store —
// yyjson 写对象用的就是这个形状的常量串。
inline void put_key_verbatim(outbuf& o, const char* d, size_t n) {
  o.maybe_grow(n + 4);
  char* p = o.cur();
  p[0] = '"';
  copy_bytes(p + 1, d, n);
  p[n + 1] = '"';
  p[n + 2] = ':';
  o.advance(n + 3);
}
inline void put_pair_verbatim(outbuf& o, const char* k, size_t kn, const char* v, size_t vn) {
  o.maybe_grow(kn + vn + 6);
  char* p = o.cur();
  p[0] = '"';
  copy_bytes(p + 1, k, kn);
  p[kn + 1] = '"';
  p[kn + 2] = ':';
  p[kn + 3] = '"';
  copy_bytes(p + kn + 4, v, vn);
  p[kn + 4 + vn] = '"';
  o.advance(kn + vn + 5);
}

inline void put_verbatim(outbuf& o, const char* d, size_t n) {
  o.maybe_grow(n + 2);
  char* p = o.cur();
  p[0] = '"';
  copy_bytes(p + 1, d, n);
  p[n + 1] = '"';
  o.advance(n + 2);
}

// 与内核写器逐字节对齐：它输出大写十六进制（\u001F），本库跟随，
// 否则同一篇文档经 doc 与 value 两条写路径会得到不同字节。
inline constexpr char k_hexd[] = "0123456789ABCDEF";
inline const char* hex_digits() { return k_hexd; }

// 8 字节 SWAR：一次判 8 个字节里有没有 '"'、'\\'、<0x20。
// 短串（多数键名、标签）占字符串的大头，而 SSE/AVX 定长装载在 <32 字节时取不到收益，
// 逐字节 switch 又要 ~3 cycles/char；SWAR 用 3 条整数指令覆盖 8 字节，实测短串快一倍。
inline uint64_t swar_zero(uint64_t v) {
  return (v - 0x0101010101010101ull) & ~v & 0x8080808080808080ull;
}
inline uint64_t swar_special(uint64_t v) {
  return swar_zero(v ^ 0x2222222222222222ull)      // '"'
       | swar_zero(v ^ 0x5C5C5C5C5C5C5C5Cull)      // '\\'
       | ((v - 0x2020202020202020ull) & ~v & 0x8080808080808080ull);   // < 0x20
}
MJ_ALWAYS_INLINE void put_escaped_byte(outbuf& o, unsigned char u) {
  switch (u) {
    case '"':  o.put("\\\"", 2); break;
    case '\\': o.put("\\\\", 2); break;
    case '\n': o.put("\\n", 2); break;
    case '\t': o.put("\\t", 2); break;
    case '\r': o.put("\\r", 2); break;
    case '\b': o.put("\\b", 2); break;
    case '\f': o.put("\\f", 2); break;
    default: {
      const char* hx = hex_digits();
      const char e[6] = {'\\', 'u', '0', '0', hx[u >> 4], hx[u & 0xF]};
      o.put(e, 6);
    }
  }
}
inline void put_string(outbuf& o, std::string_view s) {
  const char* p = s.data();
  const size_t len = s.size();
#if defined(__SSE2__)
  // 判定用的常量集中构造一次：短串分支与主循环共用，避免每串重复生成。
  const __m128i v_q16 = _mm_set1_epi8('"'), v_b16 = _mm_set1_epi8('\\'), v_ctl16 = _mm_set1_epi8(0x1F);
#endif
  if (len == 0) { put_verbatim(o, p, 0); return; }
#if defined(__SSE2__)
  // 短串（键名、枚举值、短文本占字符串的绝大多数）先做一次 16 字节定长判定：
  // 整串没有待转义字节就一次定长拷贝走人，省掉逐字节查表（实测这是短串的大头）。
  // 不能假设源串尾部有 padding：内核把短字符串紧贴内存池块尾存放，读满 16 字节就是
  // 越界读（ASan 抓到的实测案例：7 字节字符串落在 7 字节块尾）。先落到本地 16 字节
  // 再判定 —— 编译期就一两条 mov，短串本来就小，这点代价远低于越界的风险。
  if (len <= 16) {
    alignas(16) char tmp[16];
    std::memcpy(tmp, p, len);
    const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(tmp));
    const __m128i low = _mm_cmpeq_epi8(_mm_subs_epu8(v, v_ctl16), _mm_setzero_si128());
    const __m128i hit = _mm_or_si128(low, _mm_or_si128(_mm_cmpeq_epi8(v, v_q16), _mm_cmpeq_epi8(v, v_b16)));
    const unsigned m = static_cast<unsigned>(_mm_movemask_epi8(hit)) & ((1u << len) - 1u);
    if (!m) { put_verbatim(o, p, len); return; }
  }
#endif
  o.put('"');
  size_t k = 0;
  size_t scalar_until = 0;   // 上一次命中后先走一段标量，避免转义密集串里 SWAR 白扫
  size_t hits = 0;           // 累计命中次数：密集转义串直接改标量走到底
#if defined(__AVX2__)
  const __m256i v_q32 = _mm256_set1_epi8('"'), v_b32 = _mm256_set1_epi8('\\');
  const __m256i v_ctl32 = _mm256_set1_epi8(0x1F), v_zero32 = _mm256_setzero_si256();
#endif
  while (k < len) {
    size_t j = k;
#if defined(__AVX2__)
    while (len - j >= 32) {
      const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + j));
      const __m256i low = _mm256_cmpeq_epi8(_mm256_subs_epu8(v, v_ctl32), v_zero32);
      const __m256i hit = _mm256_or_si256(low, _mm256_or_si256(_mm256_cmpeq_epi8(v, v_q32),
                                                              _mm256_cmpeq_epi8(v, v_b32)));
      if (!_mm256_movemask_epi8(hit)) { j += 32; continue; }
      j += static_cast<size_t>(detail::ctz32(static_cast<unsigned>(_mm256_movemask_epi8(hit))));
      goto esc;
    }
#endif
#if defined(__SSE2__)
    if (len - j >= 16) {
      while (len - j >= 16) {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + j));
        const __m128i low = _mm_cmpeq_epi8(_mm_subs_epu8(v, v_ctl16), _mm_setzero_si128());
        const __m128i hit = _mm_or_si128(low, _mm_or_si128(_mm_cmpeq_epi8(v, v_q16), _mm_cmpeq_epi8(v, v_b16)));
        if (!_mm_movemask_epi8(hit)) { j += 16; continue; }
        j += static_cast<size_t>(detail::ctz32(static_cast<unsigned>(_mm_movemask_epi8(hit))));
        goto esc;
      }
    }
#endif
    // 短串 / 尾巴：8 字节 SWAR 一带而过；刚命中过的 8 字节内改走标量
    while (len - j >= 8 && j >= scalar_until) {
      uint64_t v;
      std::memcpy(&v, p + j, 8);
      const uint64_t hit = swar_special(v);
      if (!hit) { j += 8; continue; }
      j += static_cast<size_t>(detail::ctz64(hit) >> 3);
      goto esc;
    }
    while (j < len && !k_spec[static_cast<unsigned char>(p[j])]) ++j;
  esc:
    if (j >= len) { if (j > k) o.put(p + k, j - k); break; }
    {
      const unsigned char u = static_cast<unsigned char>(p[j]);
      const size_t seg = j - k;
      // 一段原文 + 至多 6 字节转义，一次余量检查、连续写；
      // 逐段各查一次余量在转义密集串上要付两倍的分支与调用。
      o.maybe_grow(seg + 24);
      char* q = o.cur();
      char* const q0 = q;
      if (seg) {
        if (seg <= 16) copy_bytes_inline(q, p + k, seg);
        else std::memcpy(q, p + k, seg);
        q += seg;
      }
      if (u == '"') { *q++ = '\\'; *q++ = '"'; }
      else if (u == '\\') { *q++ = '\\'; *q++ = '\\'; }
      else if (u >= 0x20) { *q++ = p[j]; }          // SWAR 误报：当普通字节搬走
      else {
        char e2 = 0;
        switch (u) {
          case '\n': e2 = 'n'; break;
          case '\t': e2 = 't'; break;
          case '\r': e2 = 'r'; break;
          case '\b': e2 = 'b'; break;
          case '\f': e2 = 'f'; break;
          default: break;
        }
        if (e2) { *q++ = '\\'; *q++ = e2; }
        else { q[0] = '\\'; q[1] = 'u'; q[2] = '0'; q[3] = '0'; q[4] = k_hexd[u >> 4]; q[5] = k_hexd[u & 0xF]; q += 6; }
      }
      o.advance(static_cast<size_t>(q - q0));
      k = j + 1;
      // 每 8 字节一次命中时，SIMD/SWAR 的装载与掩码全白付；连续命中 3 次就
      // 认定这是转义密集串，剩余部分用查表逐字节走完（实测比反复重扫快）。
      scalar_until = (++hits >= 3) ? len : j + 8;
    }
  }
  o.put('"');
}

// 慢路径（非整值、超大整值、NaN/Inf）：不在热路径里，单独一个函数，
// 免得主路径被它撑大后丢掉内联与寄存器分配。
MJ_NOINLINE void put_double_slow(outbuf& o, double v) {
  char tmp[32];
  const auto r = std::to_chars(tmp, tmp + sizeof tmp, v);
  size_t n = static_cast<size_t>(r.ptr - tmp);
  // 整值但超出整数快路径（>=9e15）：最短表示可能是纯整数（-4234297123347926016）
  // 也可能带指数（1e+16），按形状决定补不补 ".0"，否则往返会退化成整数。
  if (std::isfinite(v) && v == std::trunc(v)) {
    bool typed = false;
    for (size_t i = 0; i < n; ++i) {
      const char c = tmp[i];
      if (c == '.' || c == 'e' || c == 'E') { typed = true; break; }
    }
    if (!typed && n + 2 <= sizeof tmp) { tmp[n] = '.'; tmp[n + 1] = '0'; n += 2; }
  }
  // 非整值：to_chars 的输出必然带 '.' 或 'e'，不用扫
  o.put(tmp, n);
}

inline void put_double(outbuf& o, double v) {
  // 整值 double（计数、坐标、金额、下标里最常见的一类）走整数输出 + ".0"。
  // 判定不用 trunc()：那是一次 libm/roundsd 调用，用 cvttsd2si + 回比较更便宜，
  // 而这一步对随机小数也要付一次。|v|>=9e15 交给慢路径。
  if (v == 0.0) {                                   // 含 -0.0：符号必须保留
    if (std::signbit(v)) o.put("-0.0", 4); else o.put("0.0", 3);
    return;
  }
  if (std::fabs(v) < 9e15) {
    const long long iv = static_cast<long long>(v);
    if (static_cast<double>(iv) == v) {
      char t[24];
      const auto r = std::to_chars(t, t + sizeof t, iv);
      const size_t n = static_cast<size_t>(r.ptr - t);
      o.maybe_grow(n + 3);
      char* q = o.cur();
      std::memcpy(q, t, n);
      q[n] = '.'; q[n + 1] = '0';
      o.advance(n + 2);
      return;
    }
    char tmp[32];
    const auto r = std::to_chars(tmp, tmp + sizeof tmp, v);
    o.put(tmp, static_cast<size_t>(r.ptr - tmp));
    return;
  }
  put_double_slow(o, v);
}

}  // namespace detail

// ============================================================================
//  路径：a.b[2].c 编译成 token 序列，重复查询不再切分
// ============================================================================
class path {
 private:
  // 一个 token：要么是对象键，要么是数组下标。整个结构内部化 —— 公开面只有
  // "构造 + valid()"，没有 size()/operator[]/token 这些只为内部遍历而存在的名字，
  // 也就没有"is_index 时 index 才有意义"这种要读注释才知道的条件有效性。
  struct token {
    std::string key;            // is_index 时为空
    size_t index = 0;           // 仅 is_index 时有效
    bool is_index = false;
  };
  friend class view;
  friend class value;

  size_t size() const { return toks_.size(); }
  const token& operator[](size_t i) const { return toks_[i]; }
  // 只认 a.b[2].c 这一种写法：'$' 与紧随的首个 '.' 可省，不支持 $['a'][0] 引号形式。
  // 唯一入口是构造函数 —— 不存在"构造完再调 compile 改一遍"的第二条路。
  bool compile(std::string_view text) {
    ok_ = true;
    toks_.clear();
    size_t i = 0;
    if (i < text.size() && text[i] == '$') ++i;
    if (i < text.size() && text[i] == '.') ++i;
    while (i < text.size()) {
      if (text[i] == '[') {
        ++i;
        size_t idx = 0;
        const size_t st = i;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
          idx = idx * 10u + static_cast<size_t>(text[i] - '0');
          ++i;
        }
        if (i == st || i >= text.size() || text[i] != ']') { ok_ = false; return false; }
        ++i;
        token t;
        t.index = idx;
        t.is_index = true;
        toks_.push_back(std::move(t));
        if (i < text.size() && text[i] == '.') ++i;
        continue;
      }
      const size_t st = i;
      while (i < text.size() && text[i] != '.' && text[i] != '[') ++i;
      if (i == st) { ok_ = false; return false; }
      token t;
      t.key.assign(text.data() + st, i - st);
      toks_.push_back(std::move(t));
      if (i < text.size() && text[i] == '.') ++i;
    }
    return ok_;
  }

  std::vector<token> toks_;
  bool ok_ = true;   // 默认构造 = 空路径 = 根；只有从写错的源码编译出来才会 false

 public:
  path() = default;
  explicit path(std::string_view text) { ok_ = compile(text); }

  // 唯一的问题："这份源码编译成 token 了吗"。没有 empty()：无效与空是两件事，
  // 空路径合法且表示根（默认构造的就是它），再给一个 empty() 只会让人把它当 valid() 用。
  bool valid() const { return ok_; }
  explicit operator bool() const { return ok_; }
};

// ============================================================================
//  只读视图
// ============================================================================
// 节点种类。遍历热路径上用它做一次 switch，避免 is_xxx 链反复读 tape。
enum class kind : unsigned char {
  invalid = 0,
  array = '[',
  object = '{',
  string = '"',
  boolean = 't',
  integer = 'l',
  uinteger = 'u',
  real = 'd',
  null = 'n'
};

static_assert(static_cast<unsigned char>(kind::array) == static_cast<unsigned char>(kind::array), "kind out of sync");
static_assert(static_cast<unsigned char>(kind::object) == static_cast<unsigned char>(kind::object), "kind out of sync");
static_assert(static_cast<unsigned char>(kind::string) == static_cast<unsigned char>(kind::string), "kind out of sync");
static_assert(static_cast<unsigned char>(kind::boolean) == static_cast<unsigned char>(kind::boolean), "kind out of sync");
static_assert(static_cast<unsigned char>(kind::integer) == static_cast<unsigned char>(kind::integer), "kind out of sync");
static_assert(static_cast<unsigned char>(kind::uinteger) == static_cast<unsigned char>(kind::uinteger), "kind out of sync");
static_assert(static_cast<unsigned char>(kind::real) == static_cast<unsigned char>(kind::real), "kind out of sync");
static_assert(static_cast<unsigned char>(kind::null) == static_cast<unsigned char>(kind::null), "kind out of sync");

inline const char* kind_name(kind k) {
  switch (k) {
    case kind::null: return "null";
    case kind::boolean: return "boolean";
    case kind::integer: return "integer";
    case kind::uinteger: return "uinteger";
    case kind::real: return "real";
    case kind::string: return "string";
    case kind::array: return "array";
    case kind::object: return "object";
    default: return "invalid";
  }
}


class view {
 private:
  // 遍历范围的四个类型一律内部化：外部只需要 range-for，用 auto 接住即可。
  // 数组迭代按下标走（yyjson 的元素是指针数组，取第 i 个是 O(1)，不做线性查找）。
  // 数组遍历必须走内核的迭代器（指针步进），不能按下标反复取：
  // 内核的 yyjson_arr_get() 是从头走的线性查找，按下标遍历整棵树会退成 O(n²)
  // ——在 nums 上实测 890ms vs 2.6ms，差三个数量级。下标访问仍留给 operator[](i)。
  struct elements_t {
    struct it {
      yyjson_arr_iter iter_{};
      yyjson_val* cur_ = nullptr;
      yyjson_doc* d_ = nullptr;
      view operator*() const { return view(cur_, d_); }
      it& operator++() { cur_ = yyjson_arr_iter_next(&iter_); return *this; }
      bool operator!=(const it& o) const { return (cur_ != nullptr) != (o.cur_ != nullptr); }
    };
    it begin() const {
      if (!ok_) return it{};
      it r;
      r.iter_ = yyjson_arr_iter_with(a_);
      r.d_ = d_;
      r.cur_ = yyjson_arr_iter_next(&r.iter_);
      return r;
    }
    it end() const { return it{}; }
    bool valid() const { return ok_; }
    size_t size() const { return n_; }
    bool empty() const { return n_ == 0; }
    yyjson_val* a_ = nullptr;
    size_t n_ = 0;
    yyjson_doc* d_ = nullptr;
    bool ok_ = false;
  };
  struct items_t {
    // 对象在 yyjson 里是 [key, value, key, value, ...] 连续存放，next() 返回 key，
    // value 用 yyjson_obj_iter_get_val() 取（不自己做 key+1 的指针算术）。
    struct it {
      yyjson_obj_iter iter_{};
      yyjson_val* key_ = nullptr;
      yyjson_doc* d_ = nullptr;
      std::pair<std::string_view, view> operator*() const {
        return {std::string_view(yyjson_get_str(key_), yyjson_get_len(key_)),
                view(yyjson_obj_iter_get_val(key_), d_)};
      }
      it& operator++() { key_ = yyjson_obj_iter_next(&iter_); return *this; }
      bool operator!=(const it& o) const { return (key_ != nullptr) != (o.key_ != nullptr); }
    };
    it begin() const {
      if (!ok_) return it{};
      it r;
      r.iter_ = yyjson_obj_iter_with(o_);
      r.d_ = d_;
      r.key_ = yyjson_obj_iter_next(&r.iter_);
      return r;
    }
    it end() const { return it{}; }
    bool valid() const { return ok_; }
    size_t size() const { return n_; }
    bool empty() const { return n_ == 0; }
    yyjson_val* o_ = nullptr;
    size_t n_ = 0;
    yyjson_doc* d_ = nullptr;
    bool ok_ = false;
  };

 public:
  view() = default;
  // 两个指针：值本身 + 它所属的文档。文档指针只用于两件事——判断"这是不是根"
  // （根可以整篇交给内核自己的写器），以及把子视图继续传出去。
  view(yyjson_val* v, yyjson_doc* d) : v_(v), d_(d) {}

  bool valid() const { return v_ != nullptr; }
  explicit operator bool() const { return valid(); }

  // ---- 类型 ----
  // 内核用 tag 的 3 个低位区分 null / bool / num / str / arr / obj，num 再按 subtype
  // 分有符号 / 无符号 / 浮点 —— 正好对上本库的 kind，一次 switch 到底。
  kind type() const {
    if (!v_) return kind::invalid;
    switch (yyjson_get_type(v_)) {
      case YYJSON_TYPE_NULL: return kind::null;
      case YYJSON_TYPE_BOOL: return kind::boolean;
      case YYJSON_TYPE_NUM:
        switch (yyjson_get_subtype(v_)) {
          // 内核把非负整数一律存成 UINT；本库的 kind 沿用 1.x 的语义——装得进 int64
          // 的报 integer，装不下的才报 uinteger。否则 3 与 -3 会落到两个不同的 kind 上，
          // 且 value 层（自有解析器）与 doc/view 层会对同一个数字给出不同答案。
          case YYJSON_SUBTYPE_UINT:
            return yyjson_get_uint(v_) <= static_cast<uint64_t>(INT64_MAX) ? kind::integer
                                                                         : kind::uinteger;
          case YYJSON_SUBTYPE_SINT: return kind::integer;
          default: return kind::real;
        }
      case YYJSON_TYPE_STR: return kind::string;
      case YYJSON_TYPE_ARR: return kind::array;
      case YYJSON_TYPE_OBJ: return kind::object;
      default: return kind::invalid;   // raw（非标准数字如 NaN）：本库不表示
    }
  }
  bool is_null() const { return valid() && type() == kind::null; }
  bool is_bool() const { return valid() && type() == kind::boolean; }
  bool is_number() const {
    if (!valid()) return false;
    const auto t = type();
    return t == kind::integer || t == kind::uinteger || t == kind::real;
  }
  bool is_int() const { return valid() && type() == kind::integer; }
  bool is_uint() const { return valid() && type() == kind::uinteger; }
  bool is_double() const { return valid() && type() == kind::real; }
  bool is_string() const { return valid() && type() == kind::string; }
  bool is_array() const { return valid() && type() == kind::array; }
  bool is_object() const { return valid() && type() == kind::object; }
  bool is_structured() const { return is_array() || is_object(); }

  // ---- 访问（缺失 -> 无效视图，不抛、不创建） ----
  view operator[](std::string_view key) const {
    if (!v_) return view{};
    return view(yyjson_obj_getn(v_, key.data(), key.size()), d_);
  }
  view operator[](size_t i) const {
    if (!v_) return view{};
    return view(yyjson_arr_get(v_, i), d_);
  }
  view get(std::string_view key, err& ec) const {
    if (!is_object()) { ec = err::type_mismatch; return view{}; }
    yyjson_val* r = yyjson_obj_getn(v_, key.data(), key.size());
    if (!r) { ec = err::no_such_key; return view{}; }
    ec = err::ok;
    return view(r, d_);
  }
  // size() 只对 array/object 有意义，字符串一律 0（长度走 sv().size()）。
  size_t size() const {
    if (!v_) return 0;
    switch (yyjson_get_type(v_)) {
      case YYJSON_TYPE_ARR: return yyjson_arr_size(v_);
      case YYJSON_TYPE_OBJ: return yyjson_obj_size(v_);
      default: return 0;
    }
  }
  bool empty() const { return size() == 0; }
  bool contains(std::string_view key) const {
    if (!v_) return false;
    return yyjson_obj_getn(v_, key.data(), key.size()) != nullptr;
  }

  // ---- 取值：只有两条路，按"借 / 造"分，不按类型分 ----
  std::string_view sv(std::string_view def = {}) const {
    if (type() != kind::string) return def;
    return std::string_view(yyjson_get_str(v_), yyjson_get_len(v_));
  }
  template <class T>
  T as(T def = T{}) const {
    if constexpr (std::is_same_v<T, std::string>) return std::string(sv(def));
    else if constexpr (std::is_same_v<T, std::string_view>) {
      static_assert(!sizeof(T), "string_view 请用 sv(def)：它是零拷贝借用，不是转换");
    }
    else if constexpr (std::is_same_v<T, const char*>) {
      static_assert(!sizeof(T), "const char* 请用 sv() 或 as<std::string>()：生命周期无法由一个指针表达");
    }
    else if constexpr (std::is_same_v<T, bool>) return bl(def);
    else if constexpr (std::is_floating_point_v<T>) return static_cast<T>(dbl(double(def)));
    else if constexpr (std::is_integral_v<T>) {
      if constexpr (std::is_signed_v<T>) return static_cast<T>(i64(int64_t(def)));
      else return static_cast<T>(u64(uint64_t(def)));
    }
    else {
      static_assert(!sizeof(T),
                    "as<T> 只覆盖标量；容器转换先 to_value()，或遍历 elements() / items()");
    }
  }

  // ---- 路径 ----
  view find_path(std::string_view p) const {
    if (!valid()) return view{};
    const path pp(p);
    return pp.valid() ? find_path(pp) : view{};
  }
  view find_path(const path& p) const {
    if (!p.valid()) return view{};
    view cur = *this;
    for (size_t i = 0; i < p.size() && cur.valid(); ++i) {
      const path::token& t = p[i];
      cur = t.is_index ? cur[t.index] : cur[t.key];
    }
    return cur;
  }
  view get_path(std::string_view p, err& ec) const {
    if (!valid()) { ec = err::type_mismatch; return view{}; }
    const path pp(p);
    if (!pp.valid()) { ec = err::bad_path; return view{}; }
    return get_path(pp, ec);
  }
  view get_path(const path& p, err& ec) const {
    if (!p.valid()) { ec = err::bad_path; return view{}; }
    view cur = *this;
    for (size_t i = 0; i < p.size(); ++i) {
      const path::token& t = p[i];
      if (t.is_index) {
        if (!cur.is_array()) { ec = err::type_mismatch; return view{}; }
        if (t.index >= cur.size()) { ec = err::no_such_index; return view{}; }
        cur = cur[t.index];
      } else {
        if (!cur.is_object()) { ec = err::type_mismatch; return view{}; }
        cur = cur[t.key];
        if (!cur.valid()) { ec = err::no_such_key; return view{}; }
      }
    }
    ec = err::ok;
    return cur;
  }

  // ---- 迭代 ----
  auto elements() const {
    elements_t r;
    if (!v_ || yyjson_get_type(v_) != YYJSON_TYPE_ARR) return r;
    r.a_ = v_;
    r.n_ = yyjson_arr_size(v_);
    r.d_ = d_;
    r.ok_ = true;
    return r;
  }
  auto items() const {
    items_t r;
    if (!v_ || yyjson_get_type(v_) != YYJSON_TYPE_OBJ) return r;
    r.o_ = v_;
    r.n_ = yyjson_obj_size(v_);
    r.d_ = d_;
    r.ok_ = true;
    return r;
  }

  // ---- 序列化 ----
  std::string dump(int indent = -1) const { return dump_reserve(indent, 8192, false); }
  // 零拷贝：指向本线程复用缓冲，下一次本线程 dump 后失效
  std::string_view dump_view(int indent = -1) const;
  // 零分配：写进调用方缓冲，容量不足返回 0
  size_t dump_to(char* buf, size_t cap, int indent = -1) const;
  // 复用 out 已有容量：容量够时零分配
  void dump_to(std::string& out, int indent = -1) const;
  void dump_to(std::ostream& os, int indent = -1) const { os << dump(indent); }

  // 与内核的唯一接口：热扫描时拿到底层值自己递归。
  yyjson_val* raw() const { return v_; }

  value to_value() const;

 private:
  std::string dump_reserve(int indent, size_t reserve, bool no_esc = false) const;
  friend class doc;

  // 输出容量估计的输入长度：内核把「解析时读了多少字节」记在 doc 上，
  // 用它比调用点传的常数准得多（子视图也能拿到整篇的量级）。
  size_t hint_len(size_t fallback) const { return d_ && d_->dat_read ? d_->dat_read : fallback; }

  int64_t i64(int64_t def) const {
    switch (type()) {
      case kind::integer: return yyjson_get_sint(v_);
      case kind::uinteger: return static_cast<int64_t>(yyjson_get_uint(v_));
      case kind::real: return static_cast<int64_t>(yyjson_get_real(v_));
      default: return def;
    }
  }
  uint64_t u64(uint64_t def) const {
    switch (type()) {
      case kind::uinteger: return yyjson_get_uint(v_);
      case kind::integer: return static_cast<uint64_t>(yyjson_get_sint(v_));
      default: return def;
    }
  }
  double dbl(double def) const {
    switch (type()) {
      case kind::real: return yyjson_get_real(v_);
      case kind::integer: return static_cast<double>(yyjson_get_sint(v_));
      case kind::uinteger: return static_cast<double>(yyjson_get_uint(v_));
      default: return def;
    }
  }
  bool bl(bool def) const {
    return type() == kind::boolean ? yyjson_get_bool(v_) : def;
  }

  yyjson_val* v_ = nullptr;
  yyjson_doc* d_ = nullptr;
};


// 跳过开头的 UTF-8 BOM：RFC 8259 允许忽略它，value 层一直是这么做的，
// doc 层如果交给内核原样拒绝，同一个输入换掉接收者就会判成两种结果。
inline bool skip_bom(const char*& p, size_t& n) {
  if (n >= 3 && static_cast<unsigned char>(p[0]) == 0xEF &&
      static_cast<unsigned char>(p[1]) == 0xBB && static_cast<unsigned char>(p[2]) == 0xBF) {
    p += 3;
    n -= 3;
    return true;
  }
  return false;
}

// 可写缓冲版本（insitu 解析要用 char*）
inline bool skip_bom(char*& p, size_t& n) {
  const char* q = p;
  size_t m = n;
  const bool r = skip_bom(q, m);
  p = const_cast<char*>(q);
  n = m;
  return r;
}

// ============================================================================
//  文档：持有输入缓冲与解析结果
// ============================================================================
enum class source_policy {
  keep,  // 留一份源文本，source() 可回放；每个文档多一次拷贝
  drop   // 不留源文本，source() 为空；分配次数与裸内核一致
};

class doc {
 public:
  doc() = default;
  // 移动 = 搬 doc 指针 + 搬源缓冲。yyjson 的解析结果自带分配、与调用栈无关，
  // 所以这里可以真正零成本移动（不再需要"搬完再解析一次"）。
  doc(doc&& o) noexcept
      : d_(o.d_), src_(std::move(o.src_)), in_len_(o.in_len_), src_ok_(o.src_ok_) {
    o.d_ = nullptr;
  }
  doc& operator=(doc&& o) noexcept {
    if (this != &o) {
      yyjson_doc_free(d_);
      d_ = o.d_;
      src_ = std::move(o.src_);
      in_len_ = o.in_len_;
      src_ok_ = o.src_ok_;
      o.d_ = nullptr;
    }
    return *this;
  }
  doc(const doc&) = delete;
  doc& operator=(const doc&) = delete;
  ~doc() { yyjson_doc_free(d_); }

  // ---- 解析 ----
  // keep（默认）：留一份源文本，source() 可回放输入。代价是每个文档多一次
  //   输入长度大小的拷贝（小文档上是多一次 malloc）。
  // drop：不留源文本，source() 返回空。内核在非 insitu 模式下会把整篇拷进它
  //   自己的内存池（已实测：输入释放后字符仍然可读），所以丢掉源缓冲是安全的，
  //   这条路径与裸内核的分配次数完全相同 —— REST 这类小文档高频场景用它。
  static doc parse(std::string_view s) { return parse(s, source_policy::keep); }

  static doc parse(std::string_view s, source_policy sp) {
    doc dd;
    dd.in_len_ = s.size();
    if (sp == source_policy::keep) {
      dd.src_.assign(s);
      const char* p = dd.src_.data();
      size_t n = dd.src_.size();
      skip_bom(p, n);
      dd.d_ = yyjson_read(p, n, 0);
    } else {
      dd.src_ok_ = false;
      const char* p = s.data();
      size_t n = s.size();
      skip_bom(p, n);
      dd.d_ = yyjson_read(p, n, 0);
    }
    return dd;
  }

  // 接管一块已经建好的缓冲（所有权转移，零额外拷贝）
  static doc adopt(std::string&& s) {
    doc dd;
    dd.in_len_ = s.size();
    dd.src_ = std::move(s);
    const char* p = dd.src_.data();
    size_t n = dd.src_.size();
    skip_bom(p, n);
    dd.d_ = yyjson_read(p, n, 0);
    return dd;
  }

  // 就地解析：接管输入的写权限，内核直接在输入缓冲上解码（不再拷一份）。
  // 代价是输入会被改写（转义就地解开），因此 source() 不再提供原文。
  static doc parse_insitu(std::string&& s) {
    doc dd;
    const size_t n0 = s.size();
    dd.in_len_ = n0;
    dd.src_ = std::move(s);
    char* p = dd.src_.data();
    size_t n = n0;
    skip_bom(p, n);
    // 内核的 INSITU 模式要求输入末尾至少有 YYJSON_PADDING_SIZE 字节**可写**，
    // 它会往里写（含 memset）。std::string 的 capacity 通常恰好等于 size，
    // 直接交出去就是越界写（ASan 实测抓到的堆破坏）。所以分两种情况：
    const bool room = dd.src_.capacity() >= n0 + YYJSON_PADDING_SIZE;
    if (room) {
      // 有尾部余量：真就地解析，源被改写，source() 不再提供原文（零拷贝）
      dd.src_.resize(n0 + YYJSON_PADDING_SIZE);
      dd.src_ok_ = false;
      dd.d_ = yyjson_read_opts(p, n, YYJSON_READ_INSITU, nullptr, nullptr);
    } else {
      // 没有尾部余量：不为了 padding 去重分配调用方的缓冲（那等于又拷一遍，
      // 实测比让内核自持一份更贵），直接走内核自持拷贝 —— 比 keep 少一次接口层拷贝，
      // 且 source() 仍然可用。想要真就地解析，调用方 body.reserve(size + 64) 即可。
      dd.src_ok_ = true;
      dd.d_ = yyjson_read(p, n, 0);
    }
    return dd;
  }

  static doc parse(std::string_view s, err& ec) { return parse(s, ec, source_policy::keep); }

  static doc parse(std::string_view s, err& ec, source_policy sp) {
    doc d = parse(s, sp);
    ec = d.ok() ? err::ok : err::bad_syntax;
    return d;
  }

  static doc parse_insitu(std::string&& s, err& ec) {
    doc d = parse_insitu(std::move(s));
    ec = d.ok() ? err::ok : err::bad_syntax;
    return d;
  }

  bool reload(std::string_view s) { return reload(s, source_policy::keep); }

  bool reload(std::string_view s, source_policy sp) {
    yyjson_doc_free(d_);
    d_ = nullptr;
    in_len_ = s.size();
    if (sp == source_policy::keep) {
      src_.assign(s);
      src_ok_ = true;
      const char* p = src_.data();
      size_t n = src_.size();
      skip_bom(p, n);
      d_ = yyjson_read(p, n, 0);
    } else {
      src_.clear();
      src_ok_ = false;
      const char* p = s.data();
      size_t n = s.size();
      skip_bom(p, n);
      d_ = yyjson_read(p, n, 0);
    }
    return d_ != nullptr;
  }

  bool reload(std::string_view s, err& ec) { return reload(s, ec, source_policy::keep); }

  bool reload(std::string_view s, err& ec, source_policy sp) {
    const bool r = reload(s, sp);
    ec = r ? err::ok : err::bad_syntax;
    return r;
  }

  bool valid() const { return d_ != nullptr; }
  bool ok() const { return d_ != nullptr; }
  explicit operator bool() const { return d_ != nullptr; }

  // ---- 根视图转发 ----
  view root() const { return d_ ? view(yyjson_doc_get_root(d_), d_) : view{}; }

  kind type() const { return root().type(); }
  bool is_null() const { return root().is_null(); }
  bool is_bool() const { return root().is_bool(); }
  bool is_number() const { return root().is_number(); }
  bool is_int() const { return root().is_int(); }
  bool is_uint() const { return root().is_uint(); }
  bool is_double() const { return root().is_double(); }
  bool is_string() const { return root().is_string(); }
  bool is_array() const { return root().is_array(); }
  bool is_object() const { return root().is_object(); }
  bool is_structured() const { return root().is_structured(); }

  view operator[](std::string_view key) const { return root()[key]; }
  view operator[](size_t i) const { return root()[i]; }
  view find_path(std::string_view p) const { return root().find_path(p); }
  view find_path(const path& p) const { return root().find_path(p); }
  view get_path(std::string_view p, err& ec) const { return root().get_path(p, ec); }
  view get_path(const path& p, err& ec) const { return root().get_path(p, ec); }
  bool contains(std::string_view key) const { return root().contains(key); }
  view get(std::string_view key, err& ec) const { return root().get(key, ec); }
  size_t size() const { return root().size(); }
  bool empty() const { return size() == 0; }

  std::string_view sv(std::string_view def = {}) const { return root().sv(def); }
  template <class T>
  T as(T def = T{}) const { return root().as<T>(def); }

  auto elements() const { return root().elements(); }
  auto items() const { return root().items(); }

  // 根序列化：整篇交给内核写器，输出直接落进目标缓冲。紧凑与缩进 2/4 的输出
  // 与内核逐字节相同（五套语料整篇比对），因此本库不参与任何字节拼接。
  // 其它缩进内核不表达（只有 0 / 2 / 4 三档），退回本库的递归写器。
  std::string dump(int indent = -1) const {
    if (!d_) return std::string("null");
    if (detail::kernel_indent(indent)) {
      const size_t n = detail::write_val_grow(yyjson_doc_get_root(d_), indent, in_len_);
      if (!n) return std::string();
      return std::string(detail::tl_out(n), n);
    }
    return root().dump_reserve(indent, in_len_ + 32, false);
  }

  // 零拷贝：结果指向本线程的复用缓冲，下一次本线程 dump_view/dump 后失效
  std::string_view dump_view(int indent = -1) const {
    if (!d_) return std::string_view("null");
    if (!detail::kernel_indent(indent)) return detail::to_tl(dump(indent));
    const size_t n = detail::write_val_grow(yyjson_doc_get_root(d_), indent, in_len_);
    if (!n) return {};
    return std::string_view(detail::tl_out(n), n);
  }

  // 零分配：直接写进调用方缓冲；返回写入字节数（不含终止符），cap 装不下返回 0。
  // cap 只需 >= 输出长度 + 1 即可成功，不必猜内核的额外余量。
  size_t dump_to(char* buf, size_t cap, int indent = -1) const {
    if (!d_) return 0;
    if (!detail::kernel_indent(indent)) return root().dump_to(buf, cap, indent);
    return detail::write_to_caller(buf, cap, yyjson_doc_get_root(d_), indent, in_len_);
  }

  // 复用 out 已有容量：容量够时零分配
  void dump_to(std::string& out, int indent = -1) const {
    if (!d_) { out.assign("null"); return; }
    if (detail::kernel_indent(indent)) {
      const size_t n = detail::write_val_grow(yyjson_doc_get_root(d_), indent, in_len_);
      if (n) out.assign(detail::tl_out(n), n); else out.clear();
      return;
    }
    root().dump_to(out, indent);
  }

  void dump_to(std::ostream& os, int indent = -1) const { os << dump(indent); }

  // insitu 解析会就地改写输入，此后再无原文可回放
  std::string_view source() const {
    return src_ok_ ? std::string_view(src_) : std::string_view{};
  }

  value to_value() const;

 private:
  yyjson_doc* d_ = nullptr;
  std::string src_;    // 只在 keep 策略下持有；内核不引用它（非 insitu 已实测自持）
  size_t in_len_ = 0;  // 输入长度，供输出容量估计；不随 drop 丢失
  bool src_ok_ = true; // false = source() 不可回放（drop / insitu）
};

namespace detail {
// 整篇交给内核写器：它一次分配出完整输出，这里只搬到 std::string。
inline std::string write_root(yyjson_doc* d, yyjson_write_flag flags) {
  size_t len = 0;
  char* o = yyjson_write(d, flags, &len);
  std::string r(o ? o : "", len);
  free(o);
  return r;
}

// 子视图 / 非标准缩进的递归写器。与 value 的写器共用 outbuf / put_string / put_double。
template <bool Pretty>
inline void put_yval(outbuf& o, yyjson_val* v, int indent, int level) {
  if (!v) { o.put("null", 4); return; }
  switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_NULL: o.put("null", 4); return;
    case YYJSON_TYPE_BOOL:
      if (yyjson_get_bool(v)) o.put("true", 4); else o.put("false", 5);
      return;
    case YYJSON_TYPE_NUM:
      switch (yyjson_get_subtype(v)) {
        case YYJSON_SUBTYPE_UINT: {
          const uint64_t uv = yyjson_get_uint(v);
          if (uv < 100) { o.put2(static_cast<unsigned>(uv)); return; }
          char t[24];
          const auto r = std::to_chars(t, t + sizeof t, uv);
          o.put(t, static_cast<size_t>(r.ptr - t));
          return;
        }
        case YYJSON_SUBTYPE_SINT: {
          const int64_t iv = yyjson_get_sint(v);
          if (static_cast<uint64_t>(iv) < 100) { o.put2(static_cast<unsigned>(iv)); return; }
          char t[24];
          const auto r = std::to_chars(t, t + sizeof t, iv);
          o.put(t, static_cast<size_t>(r.ptr - t));
          return;
        }
        default: put_double(o, yyjson_get_real(v)); return;
      }
    case YYJSON_TYPE_STR:
      put_string(o, std::string_view(yyjson_get_str(v), yyjson_get_len(v)));
      return;
    case YYJSON_TYPE_ARR: {
      const size_t n = yyjson_arr_size(v);
      if (n == 0) { o.put("[]", 2); return; }
      o.put('[');
      if (Pretty) o.put('\n');
      yyjson_arr_iter ai = yyjson_arr_iter_with(v);
      yyjson_val* x = nullptr;
      bool first = true;
      while ((x = yyjson_arr_iter_next(&ai)) != nullptr) {
        if (!first) { o.put(','); if (Pretty) o.put('\n'); }
        first = false;
        if (Pretty) o.put_repeat(' ', static_cast<size_t>(indent * (level + 1)));
        put_yval<Pretty>(o, x, indent, level + 1);
      }
      if (Pretty) { o.put('\n'); o.put_repeat(' ', static_cast<size_t>(indent * level)); }
      o.put(']');
      return;
    }
    case YYJSON_TYPE_OBJ: {
      const size_t n = yyjson_obj_size(v);
      if (n == 0) { o.put("{}", 2); return; }
      o.put('{');
      if (Pretty) o.put('\n');
      yyjson_obj_iter it = yyjson_obj_iter_with(v);
      yyjson_val* key = nullptr;
      bool first = true;
      while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
        if (!first) { o.put(','); if (Pretty) o.put('\n'); }
        first = false;
        if (Pretty) o.put_repeat(' ', static_cast<size_t>(indent * (level + 1)));
        put_string(o, std::string_view(yyjson_get_str(key), yyjson_get_len(key)));
        o.put(':');
        if (Pretty) o.put(' ');
        put_yval<Pretty>(o, yyjson_obj_iter_get_val(key), indent, level + 1);
      }
      if (Pretty) { o.put('\n'); o.put_repeat(' ', static_cast<size_t>(indent * level)); }
      o.put('}');
      return;
    }
    default: o.put("null", 4); return;   // raw：本库不表示
  }
}
}  // namespace detail

inline std::string view::dump_reserve(int indent, size_t reserve, bool no_esc) const {
  (void)no_esc;
  if (!v_) return std::string("null");
  // 任意子树都交给内核写器：yyjson_val_write_buf() 接受 val 而不是 doc，
  // 所以子视图（d["a"].dump()）也走同一条零分配路径，不必再进本库的递归写器。
  if (!no_esc && detail::kernel_indent(indent)) {
    const size_t n = detail::write_val_grow(v_, indent, hint_len(reserve));
    if (n) return std::string(detail::tl_out(n), n);
  }
  std::string out;
  out.reserve(reserve);
  detail::outbuf o(out, reserve);
  if (indent < 0) detail::put_yval<false>(o, v_, -1, 0);
  else detail::put_yval<true>(o, v_, indent, 0);
  o.finish();
  return out;
}

inline std::string_view view::dump_view(int indent) const {
  if (!v_) return std::string_view("null");
  if (!detail::kernel_indent(indent)) return detail::to_tl(dump(indent));
  const size_t n = detail::write_val_grow(v_, indent, hint_len(8192));
  if (!n) return {};
  return std::string_view(detail::tl_out(n), n);
}

inline size_t view::dump_to(char* buf, size_t cap, int indent) const {
  if (!v_ || !buf || !cap) return 0;
  if (!detail::kernel_indent(indent)) {
    const std::string s = dump(indent);
    if (s.size() + 1 > cap) return 0;
    std::memcpy(buf, s.data(), s.size());
    buf[s.size()] = '\0';
    return s.size();
  }
  return detail::write_to_caller(buf, cap, v_, indent, hint_len(8192));
}

inline void view::dump_to(std::string& out, int indent) const {
  if (!v_) { out.assign("null"); return; }
  if (detail::kernel_indent(indent)) {
    const size_t n = detail::write_val_grow(v_, indent, hint_len(8192));
    if (n) out.assign(detail::tl_out(n), n); else out.clear();
    return;
  }
  out = dump(indent);
}

namespace detail {
struct rp;   // 手写解析器（支持注释、精确 int64/uint64）
template <class T> struct is_vector : std::false_type {};
template <class T, class A> struct is_vector<std::vector<T, A>> : std::true_type {};
template <class T> struct is_map : std::false_type {};
template <class K, class T, class C, class A> struct is_map<std::map<K, T, C, A>> : std::true_type {};
}  // namespace detail

class value {
 private:
  friend class view;   // 物化（view::to_value）要按原顺序追加成员，而不是走会覆盖的 operator[]

  // 四个遍历范围类型内部化（与 view 侧同一决定）：range-for 用 auto 接住，
  // 调用方不必命名 citems_t / celements_t 这种"const 版加个 c 前缀"的名字。
  struct items_t {
    explicit items_t(value& j) : j_(j) {}
    struct it {
      value* b; size_t i;
      std::pair<std::string_view, value&> operator*() const { return {b->v_[i].s_, b->v_[i + 1]}; }
      it& operator++() { i += 2; return *this; }
      bool operator!=(const it& o) const { return i != o.i; }
    };
    it begin() const { return {&j_, 0}; }
    it end() const { return {&j_, j_.k_ == kind::object ? j_.v_.size() : 0}; }
    // 与 view 的 items_t 同形：范围自己回答"有多少"，不必回到容器上问
    size_t size() const { return j_.k_ == kind::object ? j_.v_.size() / 2 : 0; }
    bool empty() const { return size() == 0; }
   private:
    value& j_;
  };
  struct citems_t {
    explicit citems_t(const value& j) : j_(j) {}
    struct it {
      const value* b; size_t i;
      std::pair<std::string_view, const value&> operator*() const { return {b->v_[i].s_, b->v_[i + 1]}; }
      it& operator++() { i += 2; return *this; }
      bool operator!=(const it& o) const { return i != o.i; }
    };
    it begin() const { return {&j_, 0}; }
    it end() const { return {&j_, j_.k_ == kind::object ? j_.v_.size() : 0}; }
    size_t size() const { return j_.k_ == kind::object ? j_.v_.size() / 2 : 0; }
    bool empty() const { return size() == 0; }
   private:
    const value& j_;
  };
  struct elements_t {
    explicit elements_t(value& j) : j_(j) {}
    value* begin() const { return j_.k_ == kind::array ? j_.v_.data() : nullptr; }
    value* end() const { return begin() ? j_.v_.data() + j_.v_.size() : nullptr; }
    size_t size() const { return j_.k_ == kind::array ? j_.v_.size() : 0; }
    bool empty() const { return size() == 0; }
   private:
    value& j_;
  };
  struct celements_t {
    explicit celements_t(const value& j) : j_(j) {}
    const value* begin() const { return j_.k_ == kind::array ? j_.v_.data() : nullptr; }
    const value* end() const { return begin() ? j_.v_.data() + j_.v_.size() : nullptr; }
    size_t size() const { return j_.k_ == kind::array ? j_.v_.size() : 0; }
    bool empty() const { return size() == 0; }
   private:
    const value& j_;
  };

 public:
  // ---- 构造 ----
  value() = default;
  value(std::nullptr_t) {}
  value(bool b) : k_(kind::boolean), b_(b) {}
  value(const char* s) : k_(kind::string), s_(s ? s : "") {}
  value(const std::string& s) : k_(kind::string), s_(s) {}
  value(std::string&& s) : k_(kind::string), s_(std::move(s)) {}
  value(std::string_view s) : k_(kind::string), s_(s) {}
  value(double d) : k_(kind::real), d_(d) {}
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool>, int> = 0>
  value(I x) {
    if constexpr (std::is_signed_v<I>) { k_ = kind::integer; i_ = static_cast<long long>(x); }
    else { k_ = kind::uinteger; u_ = static_cast<unsigned long long>(x); }
  }
  // 单一 initializer_list 构造 + 运行期定型（同 nlohmann 的 type_deduction）：
  // 每个元素都是 [字符串, 值] 二元组 → 建对象，否则建数组；空表 → null。
  value(std::initializer_list<value> il) {
    if (il.size() == 0) { k_ = kind::null; return; }
    bool obj = true;
    for (const auto& e : il) {
      if (!e.is_array() || e.size() != 2 || !e[0].is_string()) { obj = false; break; }
    }
    if (obj) {
      k_ = kind::object;
      v_.reserve(il.size() * 2);
      for (auto& e : il) { v_.push_back(std::move(e[0])); v_.push_back(std::move(e[1])); }
    } else {
      k_ = kind::array;
      v_.assign(il.begin(), il.end());
    }
  }
  template <class T>
  value(const std::vector<T>& a) : k_(kind::array) { v_.reserve(a.size()); for (const auto& x : a) v_.emplace_back(value(x)); }
  template <class K, class T>
  value(const std::map<K, T>& m) : k_(kind::object) {
    v_.reserve(m.size() * 2);
    for (const auto& kv : m) { v_.emplace_back(value(kv.first)); v_.push_back(value(kv.second)); }
  }

  // ---- 类型判定 ----
  kind type() const { return k_; }
  bool is_null() const { return k_ == kind::null; }
  bool is_bool() const { return k_ == kind::boolean; }
  bool is_int() const { return k_ == kind::integer; }
  bool is_uint() const { return k_ == kind::uinteger; }
  bool is_double() const { return k_ == kind::real; }
  bool is_number() const { return is_int() || is_uint() || is_double(); }
  bool is_string() const { return k_ == kind::string; }
  bool is_array() const { return k_ == kind::array; }
  bool is_object() const { return k_ == kind::object; }
  bool is_structured() const { return is_array() || is_object(); }
  size_t size() const { return k_ == kind::object ? v_.size() / 2 : v_.size(); }
  bool empty() const { return size() == 0; }

  // ---- 读写访问 ----
  value& operator[](std::string_view key) {
    if (k_ == kind::null) k_ = kind::object;
    if (k_ != kind::object) return sink();
    const size_t p = obj_pos(key);
    if (p != npos) return v_[p * 2 + 1];
    v_.emplace_back(key);
    v_.emplace_back(value());
    obj_index_add(size_t(v_.size() / 2 - 1));
    return v_.back();
  }
  value& operator[](size_t i) {
    if (k_ == kind::null) k_ = kind::array;
    if (k_ != kind::array) return sink();
    if (i >= v_.size()) v_.resize(i + 1);
    return v_[i];
  }
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool> && !std::is_same_v<I, size_t>, int> = 0>
  value& operator[](I i) { return (*this)[size_t(i)]; }
  const value& operator[](std::string_view key) const {
    const value* p = find(key);
    return p ? *p : null();
  }
  const value& operator[](size_t i) const {
    if (k_ != kind::array || i >= v_.size()) return null();
    return v_[i];
  }
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool> && !std::is_same_v<I, size_t>, int> = 0>
  const value& operator[](I i) const { return (*this)[size_t(i)]; }
  bool contains(std::string_view key) const { return find(key) != nullptr; }
  // find 只查单个键；路径用 find_path。value 没有句柄类型，所以两侧都返回指针，
  // 跨不过去就是 nullptr（与 view 的"无效视图"同义）。
  const value* find(std::string_view key) const {
    const size_t p = obj_pos(key);
    return p == npos ? nullptr : &v_[p * 2 + 1];
  }
  value* find(std::string_view key) {
    const size_t p = obj_pos(key);
    return p == npos ? nullptr : &v_[p * 2 + 1];
  }
  const value* find_path(std::string_view p) const {
    const path pp(p);
    return pp.valid() ? find_path(pp) : nullptr;
  }
  value* find_path(std::string_view p) {
    return const_cast<value*>(static_cast<const value&>(*this).find_path(p));
  }
  const value* find_path(const path& p) const {
    if (!p.valid()) return nullptr;
    const value* cur = this;
    for (size_t i = 0; i < p.size() && cur; ++i) {
      const path::token& t = p[i];
      if (t.is_index) {
        if (!cur->is_array() || t.index >= cur->v_.size()) return nullptr;
        cur = &cur->v_[t.index];
      } else {
        cur = cur->find(t.key);
      }
    }
    return cur;
  }
  value* find_path(const path& p) {
    return const_cast<value*>(static_cast<const value&>(*this).find_path(p));
  }

  // 带原因的存在性查询。指针非空且 ec==ok 表示命中；
  // 缺键 no_such_key，非对象 type_mismatch。与 view::get(key, ec) 同一意图，
  // 差别只在 view 还句柄、value 还指针（value 没有句柄类型）。
  const value* get(std::string_view key, err& ec) const {
    if (k_ != kind::object) { ec = err::type_mismatch; return nullptr; }
    const size_t p = obj_pos(key);
    if (p == npos) { ec = err::no_such_key; return nullptr; }
    ec = err::ok;
    return &v_[p * 2 + 1];
  }
  const value* get_path(std::string_view p, err& ec) const {
    const path pp(p);
    if (!pp.valid()) { ec = err::bad_path; return nullptr; }
    return get_path(pp, ec);
  }
  const value* get_path(const path& p, err& ec) const {
    if (!p.valid()) { ec = err::bad_path; return nullptr; }
    const value* cur = this;
    for (size_t i = 0; i < p.size(); ++i) {
      if (!cur) { ec = err::no_such_key; return nullptr; }
      const path::token& t = p[i];
      if (t.is_index) {
        if (!cur->is_array()) { ec = err::type_mismatch; return nullptr; }
        if (t.index >= cur->v_.size()) { ec = err::no_such_index; return nullptr; }
        cur = &cur->v_[t.index];
      } else {
        if (!cur->is_object()) { ec = err::type_mismatch; return nullptr; }
        cur = cur->find(t.key);
        if (!cur) { ec = err::no_such_key; return nullptr; }
      }
    }
    ec = err::ok;
    return cur;
  }
  // ---- 工厂 ----
  // 造空容器。带 empty_ 是为了和谓词 is_array()/is_object() 分开：
  // 一个答"造一个空的"，一个答"是不是"。读作 value::empty_array()，不会被误认成转换。
  static value empty_array() { value x; x.k_ = kind::array; return x; }
  static value empty_object() { value x; x.k_ = kind::object; return x; }

  // ---- 修改 ----
  void push_back(value x) {
    if (k_ == kind::null) k_ = kind::array;
    if (k_ != kind::array) return;
    v_.push_back(std::move(x));
  }
  bool erase(std::string_view key) {
    if (k_ != kind::object) return false;
    for (size_t i = 0; i < v_.size(); i += 2) {
      if (v_[i].s_.size() == key.size() && std::memcmp(v_[i].s_.data(), key.data(), key.size()) == 0) {
        v_.erase(v_.begin() + long(i), v_.begin() + long(i) + 2);
        ht_.clear();
        return true;
      }
    }
    return false;
  }

  // ---- 取值：与 view 同一套两条路（借 / 造） ----
  std::string_view sv(std::string_view def = {}) const { return k_ == kind::string ? std::string_view(s_) : def; }
  template <class T>
  T as(T def = T{}) const {
    if constexpr (std::is_same_v<T, std::string>) return k_ == kind::string ? s_ : def;
    else if constexpr (std::is_same_v<T, std::string_view>) {
      static_assert(!sizeof(T), "string_view 请用 sv(def)：它是零拷贝借用，不是转换");
    }
    else if constexpr (std::is_same_v<T, const char*>) {
      static_assert(!sizeof(T), "const char* 请用 sv() 或 as<std::string>()：生命周期无法由一个指针表达");
    }
    else if constexpr (std::is_same_v<T, bool>) return k_ == kind::boolean ? b_ : def;
    else if constexpr (std::is_integral_v<T>) {
      if constexpr (std::is_signed_v<T>) return static_cast<T>(i64(int64_t(def)));
      else return static_cast<T>(u64(uint64_t(def)));
    }
    else if constexpr (std::is_floating_point_v<T>) return static_cast<T>(dbl(double(def)));
    else if constexpr (detail::is_vector<T>::value) {
      using E = typename T::value_type;
      T out;
      if (k_ == kind::array) { out.reserve(v_.size()); for (const auto& x : v_) out.push_back(x.as<E>()); return out; }
      return def;
    }
    else if constexpr (detail::is_map<T>::value) {
      using E = typename T::mapped_type;
      T out;
      if (k_ == kind::object) { for (size_t i = 0; i < v_.size(); i += 2) out.emplace(v_[i].s_, v_[i + 1].as<E>()); return out; }
      return def;
    }
    else return def;
  }

  // 物化：view/doc 上 to_value() 是"借 -> 造"，value 本身就是那棵树，直接给自身引用。
  // 动词在三个类型上同名，泛型代码才写得出来：
  //   template <class J> void f(const J& j) { auto v = j.to_value(); }   // 三层都能编
  const value& to_value() const { return *this; }

  // ---- 比较 ----
  bool operator==(const value& o) const {
    if (is_number() && o.is_number()) return dbl(0.0) == o.dbl(0.0);
    if (k_ != o.k_) return false;
    switch (k_) {
      case kind::null: return true;
      case kind::boolean: return b_ == o.b_;
      case kind::integer: return i_ == o.i_;
      case kind::uinteger: return u_ == o.u_;
      case kind::real: return d_ == o.d_;
      case kind::string: return s_ == o.s_;
      case kind::array: {
        if (v_.size() != o.v_.size()) return false;
        for (size_t i = 0; i < v_.size(); ++i) if (!(v_[i] == o.v_[i])) return false;
        return true;
      }
      default: {
        if (v_.size() != o.v_.size()) return false;
        for (size_t i = 0; i < v_.size(); i += 2) {           // 对象按内容比较，与插入顺序无关
          const value* p = o.find(v_[i].s_);
          if (!p || !(*p == v_[i + 1])) return false;
        }
        return true;
      }
    }
  }
  bool operator!=(const value& o) const { return !(*this == o); }
  // 与原生类型比较走隐式构造：v == 5、v == "s"、v == true 都由 value(...) 一次转换完成，
  // 所以不另设 operator==(const T&) —— 那是同一个意图的第二种拼写。

  // 把另一对象的成员并入本对象（同名覆盖）
  void update(const value& o) {
    if (!o.is_object()) return;
    if (k_ == kind::null) k_ = kind::object;
    if (k_ != kind::object) return;
    for (size_t i = 0; i < o.v_.size(); i += 2) (*this)[std::string_view(o.v_[i].s_)] = o.v_[i + 1];
  }

  // ---- 序列化 ----
  // 线程内复用缓冲，避免每次序列化都重新增长（大文档可省掉多次 realloc 与页故障）
  std::string dump(int indent = -1) const {
    static thread_local std::string buf;
    buf.clear();
    detail::outbuf o(buf, 1024);
    wr(o, indent, 0);
    o.finish();
    std::string out(buf);
    if (buf.capacity() > (size_t(64) << 20)) std::string().swap(buf);   // 极端大文档才归还内存
    return out;
  }
  // 复用缓冲区序列化（高频输出时避免反复分配）
  void dump_to(std::string& out, int indent = -1) const {
    out.clear();
    detail::outbuf o(out, 1024);
    wr(o, indent, 0);
    o.finish();
  }
  void dump_to(std::ostream& os, int indent = -1) const { os << dump(indent); }

  // ---- 解析 ----
  // 与 doc 完全对称的两个意图：造新值 parse(...)，复用自身 reload(...)。
  //   parse(s) / parse(s, ec)      新值（失败得 null / 给 bad_syntax）
  //   reload(s) / reload(s, ec)    覆盖自身（失败时内容不变），与 doc::reload 同名同义
  static value parse(std::string_view s, comments c = comments::reject) {
    value t;
    return parse_impl(s, t, c) ? t : value();
  }
  static value parse(std::string_view s, err& ec, comments c = comments::reject) {
    value t;
    if (!parse_impl(s, t, c)) { ec = err::bad_syntax; return value(); }
    ec = err::ok;
    return t;
  }
  bool reload(std::string_view s, comments c = comments::reject) { return parse_impl(s, *this, c); }
  bool reload(std::string_view s, err& ec, comments c = comments::reject) {
    const bool r = parse_impl(s, *this, c);
    ec = r ? err::ok : err::bad_syntax;
    return r;
  }

  // 对象成员遍历：for (auto [k, v] : o.items())，kv.first / kv.second（与 std 容器一致）
  auto items() { return items_t(*this); }
  auto items() const { return citems_t(*this); }

  // 数组元素遍历：for (auto& x : o.elements())
  auto elements() { return elements_t(*this); }
  auto elements() const { return celements_t(*this); }

 private:
  // 解析实现：先解析进临时值，成功才覆盖目标 —— 失败时内容不变
  static bool parse_impl(std::string_view s, value& out, comments c);

  // as<T> 的取值原语：数值三种存储互相兜底（与 view 侧同一套规则）
  int64_t i64(int64_t def) const {
    switch (k_) {
      case kind::integer: return i_;
      case kind::uinteger: return static_cast<int64_t>(u_);
      case kind::real: return static_cast<int64_t>(d_);
      case kind::boolean: return b_ ? 1 : 0;
      default: return def;
    }
  }
  uint64_t u64(uint64_t def) const {
    switch (k_) {
      case kind::uinteger: return u_;
      case kind::integer: return static_cast<uint64_t>(i_);
      case kind::real: return static_cast<uint64_t>(d_);
      case kind::boolean: return b_ ? 1u : 0u;
      default: return def;
    }
  }
  double dbl(double def) const {
    switch (k_) {
      case kind::integer: return double(i_);
      case kind::uinteger: return double(u_);
      case kind::real: return d_;
      case kind::boolean: return b_ ? 1.0 : 0.0;
      default: return def;
    }
  }

  static constexpr size_t npos = ~size_t(0);
  static uint64_t hsh(std::string_view s) {
    uint64_t h = 1469598103934665603ull;                       // FNV-1a
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h ^ (h >> 29);
  }
  // 对象成员：<=8 个成员线性扫；更多才建一次开放寻址表，之后 O(1)
  size_t obj_pos(std::string_view key) const {
    if (k_ != kind::object) return npos;
    const size_t n = v_.size() / 2;
    if (n == 0) return npos;
    if (n <= 8) {
      for (size_t i = 0; i < n; ++i)
        if (v_[i * 2].s_.size() == key.size() && std::memcmp(v_[i * 2].s_.data(), key.data(), key.size()) == 0) return i;
      return npos;
    }
    if (ht_.empty()) obj_rehash(next_pow2(n * 2));
    const size_t m = ht_.size() - 1;
    size_t j = size_t(hsh(key)) & m;
    while (ht_[j]) {
      const size_t p = ht_[j] - 1;
      if (v_[p * 2].s_.size() == key.size() && std::memcmp(v_[p * 2].s_.data(), key.data(), key.size()) == 0) return p;
      j = (j + 1) & m;
    }
    return npos;
  }
  void obj_index_add(size_t p) {
    const size_t n = v_.size() / 2;
    if (ht_.empty()) {
      if (n <= 8) return;
      obj_rehash(next_pow2(n * 2));
      return;
    }
    if (n * 10 > ht_.size() * 7) { obj_rehash(ht_.size() * 2); return; }
    const size_t m = ht_.size() - 1;
    size_t j = size_t(hsh(v_[p * 2].s_)) & m;
    while (ht_[j]) j = (j + 1) & m;
    ht_[j] = uint32_t(p + 1);
  }
  void obj_rehash(size_t cap) const {
    std::vector<uint32_t>& t = const_cast<std::vector<uint32_t>&>(ht_);
    t.assign(cap, 0u);
    const size_t m = cap - 1;
    for (size_t i = 0; i < v_.size(); i += 2) {
      size_t j = size_t(hsh(v_[i].s_)) & m;
      while (t[j]) j = (j + 1) & m;
      t[j] = uint32_t(i / 2 + 1);
    }
  }
  static size_t next_pow2(size_t x) {
    size_t c = 16;
    while (c < x) c <<= 1;
    return c;
  }

  static value& sink() { static thread_local value s; s = value(); return s; }
  static const value& null() { static const value n; return n; }

  void wr(detail::outbuf& o, int ind, int lvl) const {
    switch (k_) {
      case kind::null: o.put("null", 4); return;
      case kind::boolean: o.put(b_ ? "true" : "false", b_ ? 4 : 5); return;
      case kind::integer: { char b[24]; const auto r = std::to_chars(b, b + sizeof b, i_); o.put(b, static_cast<size_t>(r.ptr - b)); return; }
      case kind::uinteger: { char b[24]; const auto r = std::to_chars(b, b + sizeof b, u_); o.put(b, static_cast<size_t>(r.ptr - b)); return; }
      case kind::real: detail::put_double(o, d_); return;
      // 解析时一个反斜杠都没出现过的串，内容里必然既没有 '"' 也没有 <0x20 的字节
      // （写层解析器两样都拒），因此整段直接搬，不再跑一遍转义扫描。
      case kind::string:
        if (no_esc_) { o.put('"'); o.put(s_.data(), s_.size()); o.put('"'); }
        else { detail::put_string(o, s_); }
        return;
      case kind::array: {
        if (v_.empty()) { o.put("[]", 2); return; }
        o.put('[');
        for (size_t i = 0; i < v_.size(); ++i) {
          if (i) o.put(',');
          if (ind >= 0) { o.put('\n'); o.put_repeat(' ', size_t(lvl + 1) * size_t(ind)); }
          v_[i].wr(o, ind, lvl + 1);
        }
        if (ind >= 0) { o.put('\n'); o.put_repeat(' ', size_t(lvl) * size_t(ind)); }
        o.put(']');
        return;
      }
      default: {
        if (v_.empty()) { o.put("{}", 2); return; }
        o.put('{');
        for (size_t i = 0; i < v_.size(); i += 2) {
          if (i) o.put(',');
          if (ind >= 0) { o.put('\n'); o.put_repeat(' ', size_t(lvl + 1) * size_t(ind)); }
          const value& k = v_[i];
          if (k.no_esc_) { o.put('"'); o.put(k.s_.data(), k.s_.size()); o.put('"'); }
          else { detail::put_string(o, k.s_); }
          o.put(':');
          if (ind >= 0) o.put(' ');
          v_[i + 1].wr(o, ind, lvl + 1);
        }
        if (ind >= 0) { o.put('\n'); o.put_repeat(' ', size_t(lvl) * size_t(ind)); }
        o.put('}');
        return;
      }
    }
  }

  kind k_ = kind::null;
  bool b_ = false;
  // 字符串节点：解析时没遇到任何反斜杠（因此内容里既无 '"' 也无控制字符），
  // dump 时可以整段搬运。用户直接赋进来的串一律保守置 false。
  mutable bool no_esc_ = false;
  union { long long i_ = 0; unsigned long long u_; double d_; };
  std::string s_;
  std::vector<value> v_;
  mutable std::vector<uint32_t> ht_;   // 对象成员的开放寻址索引（存 配对序号+1，0=空），懒建
  friend struct detail::rp;
};
namespace detail {
struct rp {
  const char* p;
  const char* e;
  bool ok = true;
  bool cmt = false;
  bool esc = false;   // 最近一次 str() 是否解过转义（构造时必须显式给，别靠默认值）

  // 只有成败：公开错误通道是 err::bad_syntax，不再维护一套人读文案
  void fail() { ok = false; }
  void ws() {
    for (;;) {
      while (p < e) {
        const char c = *p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++p;
        else break;
      }
      if (cmt && e - p >= 2 && p[0] == '/') {
        if (p[1] == '/') { p += 2; while (p < e && *p != '\n') ++p; continue; }
        if (p[1] == '*') {
          p += 2;
          while (e - p >= 2 && !(p[0] == '*' && p[1] == '/')) ++p;
          if (e - p < 2) { fail(); return; }
          p += 2;
          continue;
        }
      }
      return;
    }
  }
  bool lit(const char* w) {
    const size_t n = std::strlen(w);
    if (size_t(e - p) < n || std::memcmp(p, w, n) != 0) return false;
    p += n;
    return true;
  }
  static int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }
  static void put_utf8(std::string& o, unsigned cp) {
    if (cp < 0x80) o += char(cp);
    else if (cp < 0x800) { o += char(0xC0 | (cp >> 6)); o += char(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { o += char(0xE0 | (cp >> 12)); o += char(0x80 | ((cp >> 6) & 0x3F)); o += char(0x80 | (cp & 0x3F)); }
    else { o += char(0xF0 | (cp >> 18)); o += char(0x80 | ((cp >> 12) & 0x3F)); o += char(0x80 | ((cp >> 6) & 0x3F)); o += char(0x80 | (cp & 0x3F)); }
  }
  bool str(std::string& o) {
    if (p >= e || *p != '"') { fail(); return false; }
    ++p;
    o.clear();
    esc = false;
    while (p < e) {
      const unsigned char c = static_cast<unsigned char>(*p);
      if (c == '"') { ++p; return true; }
      if (c == '\\') {
        esc = true;
        ++p;
        if (p >= e) { fail(); return false; }
        const char x = *p++;
        switch (x) {
          case '"': o += '"'; break;
          case '\\': o += '\\'; break;
          case '/': o += '/'; break;
          case 'b': o += '\b'; break;
          case 'f': o += '\f'; break;
          case 'n': o += '\n'; break;
          case 'r': o += '\r'; break;
          case 't': o += '\t'; break;
          case 'u': {
            if (e - p < 4) { fail(); return false; }
            unsigned cp = 0;
            for (int k = 0; k < 4; ++k) {
              const int h = hex(p[k]);
              if (h < 0) { fail(); return false; }
              cp = cp * 16 + unsigned(h);
            }
            p += 4;
            // 代理对必须成对且合法：孤立代理、高代理后面跟非低代理，一律拒绝
            // （内核是 STRING_ERROR，值层必须同样给 bad_syntax，不能吐 WTF-8 出去）。
            if (cp >= 0xD800 && cp <= 0xDFFF) {
              if (cp > 0xDBFF || e - p < 6 || p[0] != '\\' || p[1] != 'u') { fail(); return false; }
              unsigned lo = 0;
              for (int k = 0; k < 4; ++k) {
                const int h = hex(p[2 + k]);
                if (h < 0) { fail(); return false; }
                lo = lo * 16 + unsigned(h);
              }
              if (lo < 0xDC00 || lo > 0xDFFF) { fail(); return false; }
              p += 6;
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            put_utf8(o, cp);
            break;
          }
          default: fail(); return false;
        }
        continue;
      }
      if (c < 0x20) { fail(); return false; }
      o += char(c);
      ++p;
    }
    fail();
    return false;
  }
  bool num(value& out) {
    const char* s0 = p;
    bool neg = false;
    if (p < e && *p == '-') { neg = true; ++p; }
    const char* ip0 = p;
    if (p >= e) { fail(); return false; }
    if (*p == '0') { ++p; if (p < e && *p >= '0' && *p <= '9') { fail(); return false; } }
    else if (*p >= '1' && *p <= '9') { while (p < e && *p >= '0' && *p <= '9') ++p; }
    else { fail(); return false; }
    bool frac = false;
    if (p < e && *p == '.') {
      frac = true;
      ++p;
      if (p >= e || *p < '0' || *p > '9') { fail(); return false; }
      while (p < e && *p >= '0' && *p <= '9') ++p;
    }
    if (p < e && (*p == 'e' || *p == 'E')) {
      frac = true;
      ++p;
      if (p < e && (*p == '+' || *p == '-')) ++p;
      if (p >= e || *p < '0' || *p > '9') { fail(); return false; }
      while (p < e && *p >= '0' && *p <= '9') ++p;
    }
    if (!frac) {
      // 整数溢出必须直接拒绝，不能退化成 real —— 与内核（doc 侧）保持同一判定：
      // 同一个字面量换掉接收者（doc / value）不能给出不同答案。
      if (neg) {
        long long v = 0;
        const auto r = std::from_chars(s0, p, v);
        if (r.ec == std::errc() && r.ptr == p) { out = value(v); return true; }
        if (r.ec == std::errc::result_out_of_range) { fail(); return false; }
      } else {
        unsigned long long v = 0;
        const auto r = std::from_chars(ip0, p, v);
        if (r.ec == std::errc() && r.ptr == p) { out = value(v); return true; }
        if (r.ec == std::errc::result_out_of_range) { fail(); return false; }
      }
    }
    double d = 0;
    const auto r = std::from_chars(s0, p, d);
    if (r.ec == std::errc::result_out_of_range) {
      // from_chars 不区分上溢与下溢：1e400 必须拒绝，1e-400 内核是 0（RFC 8259 无下溢概念）。
      // 仅在失败路径退到 strtod 判一次，热路径不受影响。
      const std::string tmp(s0, static_cast<size_t>(p - s0));
      const double sd = std::strtod(tmp.c_str(), nullptr);
      if (std::isinf(sd)) { fail(); return false; }
      out = value(sd);
      return true;
    }
    if (r.ec != std::errc() || r.ptr != p) { fail(); return false; }
    out = value(d);
    return true;
  }
  bool parse_value(value& out, int depth) {
    if (depth > 512) { fail(); return false; }
    if (p >= e) { fail(); return false; }
    switch (*p) {
      case 'n': if (!lit("null")) { fail(); return false; } out = value(); return true;
      case 't': if (!lit("true")) { fail(); return false; } out = value(true); return true;
      case 'f': if (!lit("false")) { fail(); return false; } out = value(false); return true;
      case '"': {
        std::string t;
        if (!str(t)) return false;
        value sv(std::move(t));
        sv.no_esc_ = !esc;
        out = std::move(sv);
        return true;
      }
      case '[': {
        ++p;
        out.k_ = kind::array;
        out.v_.clear();
        out.v_.reserve(8);
        ws();
        if (p < e && *p == ']') { ++p; return true; }
        for (;;) {
          ws();
          if (!parse_value(out.v_.emplace_back(), depth + 1)) return false;
          ws();
          if (p < e && *p == ',') { ++p; continue; }
          if (p < e && *p == ']') { ++p; return true; }
          fail();
          return false;
        }
      }
      case '{': {
        ++p;
        out.k_ = kind::object;
        out.v_.clear();
        out.v_.reserve(10);
        ws();
        if (p < e && *p == '}') { ++p; return true; }
        for (;;) {
          ws();
          std::string k;
          if (!str(k)) return false;
          ws();
          if (p >= e || *p != ':') { fail(); return false; }
          ++p;
          ws();
          out.v_.emplace_back(value(std::move(k)));
          if (!parse_value(out.v_.emplace_back(), depth + 1)) return false;
          ws();
          if (p < e && *p == ',') { ++p; continue; }
          if (p < e && *p == '}') { ++p; return true; }
          fail();
          return false;
        }
      }
      default: return num(out);
    }
  }
};
}  // namespace detail


// ============================================================================
//  视图 -> 可写值：只读查询用 doc（零拷贝、零损耗），确需修改时才付这一次转换
// ============================================================================
inline value view::to_value() const {
  if (!valid()) return value();
  switch (type()) {
    case kind::object: {
      // 直接按顺序追加键值对，不走 operator[]：后者同名覆盖，会把重复键折成一个，
      // 于是 d.to_value() 的成员数与 dump() 对不上（value::parse 本身是保留重复的）。
      value o = value::empty_object();
      o.v_.reserve(size() * 2);
      for (auto kv : items()) {
        o.v_.push_back(value(kv.first));
        o.v_.push_back(kv.second.to_value());
      }
      o.ht_.clear();     // 索引表按新布局懒重建（obj_pos 发现为空就自己 rehash）
      return o;
    }
    case kind::array: {
      value a = value::empty_array();
      for (auto el : elements()) a.push_back(el.to_value());
      return a;
    }
    case kind::boolean: return value(as<bool>());
    case kind::integer: return value(as<int64_t>());
    case kind::uinteger: return value(as<uint64_t>());
    case kind::real: return value(as<double>());
    case kind::string: return value(sv());
    default: return value();
  }
}

inline value doc::to_value() const { return root().to_value(); }

inline bool value::parse_impl(std::string_view s, value& out, comments c) {
  // 开头的 UTF-8 BOM 跳过：内核（doc 侧）接受它，RFC 8259 也允许忽略，
  // 值层不能因为同一个输入换掉接收者就判失败。
  if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
      static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
    s.remove_prefix(3);
  }
  detail::rp R{s.data(), s.data() + s.size(), true, c == comments::allow, false};
  R.ws();
  if (!R.ok) return false;
  value tmp;
  if (!R.parse_value(tmp, 0)) return false;
  R.ws();
  if (R.ok && R.p != R.e) R.fail();
  if (!R.ok) return false;
  out = std::move(tmp);
  return true;
}

}  // namespace mjs

#endif  // MINIJSON_H
