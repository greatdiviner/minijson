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

// 3.0.0 = 公开 API 冻结的那一版：3.x 内只增不改，删名或改语义只能进 4.0.0，
// 且记在仓库根目录的 CHANGELOG.md 里。当前生产版 3.1.0 相对 3.0.0 只加了一样东西：
// mjs::index(arr) 把数组摊平成 vector，让「按随机下标取元素」从 O(i) 变成 O(1)。
// 3.0.0 相对 2.0.0 只改一件接口事实：解析入口的第二位置只接受 parse_opts，
// 删掉按枚举写的四个便捷重载，改用 mjs::keep_source() / mjs::comments_on()
// （依据与影响面见 docs/PLAN-3.0.0-surface.md）。
// 2.0.0 的唯一语义变更：四种句柄上 kind::invalid 与 kind::null 分家，
// value(nullptr) 变成真正的 null 节点（见 docs/PLAN-2.0.0-null.md）。
// 1.0.0 之前是换了两次内核的开发期版本，不提供源码兼容，也没有作为兼容层保留。
#define MINIJSON_VERSION_MAJOR 3
#define MINIJSON_VERSION_MINOR 1
#define MINIJSON_VERSION_PATCH 0
#define MINIJSON_DETAIL_STRINGIFY_HELPER(x) #x
#define MINIJSON_DETAIL_STRINGIFY(x) MINIJSON_DETAIL_STRINGIFY_HELPER(x)
#define MINIJSON_VERSION_STRING                                   \
  MINIJSON_DETAIL_STRINGIFY(MINIJSON_VERSION_MAJOR) "."          \
  MINIJSON_DETAIL_STRINGIFY(MINIJSON_VERSION_MINOR) "."          \
  MINIJSON_DETAIL_STRINGIFY(MINIJSON_VERSION_PATCH)

#include <charconv>
#include <cmath>
#include <limits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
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
class value_ref;

namespace detail {
struct raw_access;  // 唯一的内核后门：由 detail::raw() 使用，不进公开面
}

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

// 内核的 *_add_strn 系列是**不拷贝**的（unsafe_yyjson_set_strn 只存指针），
// 只有 *_add_strcpy 才拷贝。所以"带 len 的单调用"不能用 —— 传临时 std::string
// 会在表达式结束后变成悬垂指针（实测首字节被写成 NUL）。这里只对能保证
// NUL 结尾的类型走单调用拷贝，其余类型退回"按 len 拷贝 + 挂载"两次调用。
template <class U>
constexpr bool is_cstr_v =
    std::is_same_v<U, std::string> || std::is_convertible_v<const U&, const char*>;
inline const char* cstr_of(const char* s) { return s ? s : ""; }
inline const char* cstr_of(const std::string& s) { return s.c_str(); }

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

// 写进调用方缓冲的统一步骤。内核在 buf 模式下把「容器偏移栈」放在调用方缓冲的
// **末尾**、边写边向下长（end = align_down(hdr + cap)），所以直写成功需要
// cap >= 输出 + 8×嵌套层数 + 16，只按输出长度给容量必然失败。失败时不要求调用方
// 猜更大的容量：退回线程缓冲再拷一次，只要 cap 装得下输出加终止符就成功。
// 于是契约是稳定的「cap >= 输出长度 + 1」，容量带嵌套余量时仍然一个字节都不多搬。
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

// 「把输出直接写进要交回去的那份 std::string」。
// 为什么值得专门做：dump() 必须交出一份自持的 string，而内核只能写进调用方缓冲，
// 于是朴素写法是「内核写进线程缓冲 -> 再 memcpy 一份到 string」，那次 memcpy 在
// 大输出上是纯浪费（s32/缩进2 实测 40.9us / 171.1us，占 24%）。
// 改成先 resize 到容量、让内核直接写进 string 自己的缓冲、再 resize 回真实长度：
// 同样是一次内存搬运，但 memset 走非临时存储，比 memcpy 快一倍（实测 11.5us vs 40.9us）。
// 容量用一个线程本地提示（上次同档位的输出长度）：同一形状的文档连续 dump 时几乎正好；
// 提示明显偏大（上一份文档比这份大得多）就退回按源长度估计，避免为小文档 memset 一大片。
// 估计短了只白写一次（内核容量不足时先判长度、不写内容），最多试三档再退回两段式。
inline size_t& dump_hint(int indent) {
  static thread_local size_t h[3] = {0, 0, 0};
  return h[indent < 0 ? 0 : (indent == 2 ? 1 : 2)];
}

inline void dump_into(std::string& out, yyjson_val* v, int indent, size_t in_len) {
  if (!v) { out.assign("null"); return; }
  const size_t est = est_out(in_len, indent);
  size_t& hint = dump_hint(indent);
  // 内核直写的容量契约是 `输出 + 8×嵌套层数 + 16`（它把容器偏移栈放在缓冲末尾），
  // 所以按输出长度给容量必然失败、白遍历一遍树。下界取「历史输出长度」与「源长度」
  // 里较大的那个（紧凑输出几乎等于源长度），再加固定的 64 层余量：一次就成。
  const size_t floor_ = hint > in_len ? hint : in_len;
  size_t cap = floor_ + 8 * 64 + 16;
  if (cap < est && est / cap < 2) cap = est;   // 与 est 同量级就直接取 est
  if (cap < 256) cap = 256;
  for (int i = 0; i < 3; ++i) {
    out.resize(cap);
    yyjson_write_err e{};
    const size_t n = yyjson_val_write_buf(&out[0], cap, v, flag_for(indent), &e);
    if (n) {
      out.resize(n);
      hint = n + 16;
      return;
    }
    cap = cap * 2 > est ? cap * 2 : est;   // 第二轮直接到安全上界，最多白跑一轮
  }
  const size_t n = write_val_grow(v, indent, in_len);   // 兜底：两段式，行为与旧实现一致
  if (!n) { out.clear(); return; }
  out.assign(tl_out(n), n);
}

inline std::string dump_owned(yyjson_val* v, int indent, size_t in_len) {
  std::string out;
  dump_into(out, v, indent, in_len);
  return out;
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

// 浮点输出统一走内核自己的格式化（yyjson_write_number 是内核公开 API）。
// 这样同一份数字不管经 doc、view 还是 value 写出，字节完全相同：
// 内核的定点/科学阈值、指数不带 '+'、整值补 ".0" 都由它一处决定，
// 我们不再自己拼 to_chars 的结果（那会产出 1e+308 / 1e-05 / 1 这类和内核不同的写法）。
// 要求 40 字节缓冲（内核契约）。返回写入长度（不含结尾 NUL）。
inline size_t fmt_double(char* dst, double v) {
  yyjson_val t;
  t.tag = (uint64_t)YYJSON_TYPE_NUM | (uint64_t)YYJSON_SUBTYPE_REAL;
  t.uni.f64 = v;
  char* e = yyjson_write_number(&t, dst);
  return e ? static_cast<size_t>(e - dst) : 0;
}
inline constexpr size_t kFmtDoubleMax = 40;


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
  // JSON 里没有 NaN/Inf。写 "nan"/"inf" 会产出任何标准解析器都读不回的非法文档，
  // 所以这里统一落成 null（与 nlohmann 的选择一致），内存里的值仍原样保留。
  if (!std::isfinite(v)) { o.put("null", 4); return; }
  o.maybe_grow(kFmtDoubleMax);
  o.advance(fmt_double(o.cur(), v));
}

inline void put_double(outbuf& o, double v) {
  // 整值 double（计数、坐标、金额、下标里最常见的一类）走整数输出 + ".0"：
  // 判定一次 cvttsd2si + 回比较，比跑一整套浮点 dtoa 便宜，写出的 "N.0"
  // 也和内核一致（内核的 real 分支同样补 ".0"）。|v|>=9e15 交给慢路径。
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
  }
  put_double_slow(o, v);
}

}  // namespace detail

// ============================================================================
//  路径
// ============================================================================
// 两种用法，同一套语法：
//   find_path("a.b[2].c")  —— 一次性查，流式走，不建 token、不分配
//   const mjs::path p("a.b[2].c"); 反复查 —— 预编译成 token，省掉重新切分
// 语法：a.b[2].c、$['a b'][0]、$.a[0]。'$' 与紧随的首个 '.' 可省。
// ---- 结构体映射 ----
// 在类型里写一行 MJS_FIELDS(字段1, 字段2, ...)，就能
//   value v = obj;  v["p"] = obj;  v.push_back(obj);  Person p = j.as<Person>();
// 生成的是 mjs_visit(visitor)：visitor 收到 ("字段名", 字段引用)，可写 / 只读各一份，
// 所以既不需要可变参数表，也不需要 <tuple>。
#define MJS_DETAIL_CAT_(a, b) a##b
#define MJS_DETAIL_CAT(a, b) MJS_DETAIL_CAT_(a, b)
#define MJS_DETAIL_NARG_(...) MJS_DETAIL_ARGN(__VA_ARGS__, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define MJS_DETAIL_ARGN(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, N, ...) N
#define MJS_DETAIL_NARG(...) MJS_DETAIL_NARG_(__VA_ARGS__)
#define MJS_DETAIL_MAP(f, ...) MJS_DETAIL_CAT(MJS_DETAIL_MAP_, MJS_DETAIL_NARG(__VA_ARGS__))(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_1(f, a) f(a)
#define MJS_DETAIL_MAP_2(f, a, ...) f(a) MJS_DETAIL_MAP_1(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_3(f, a, ...) f(a) MJS_DETAIL_MAP_2(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_4(f, a, ...) f(a) MJS_DETAIL_MAP_3(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_5(f, a, ...) f(a) MJS_DETAIL_MAP_4(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_6(f, a, ...) f(a) MJS_DETAIL_MAP_5(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_7(f, a, ...) f(a) MJS_DETAIL_MAP_6(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_8(f, a, ...) f(a) MJS_DETAIL_MAP_7(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_9(f, a, ...) f(a) MJS_DETAIL_MAP_8(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_10(f, a, ...) f(a) MJS_DETAIL_MAP_9(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_11(f, a, ...) f(a) MJS_DETAIL_MAP_10(f, __VA_ARGS__)
#define MJS_DETAIL_MAP_12(f, a, ...) f(a) MJS_DETAIL_MAP_11(f, __VA_ARGS__)
#define MJS_DETAIL_FIELD(name) mjs_v(#name, name);

// 用法：写在结构体里（私有字段也能映射，因为宏展开在类内）
//   struct Person { std::string name; int age; MJS_FIELDS(name, age) };
#define MJS_FIELDS(...)                                                     \
  template <class MjsVisitor>                                               \
  void mjs_visit(MjsVisitor&& mjs_v) {                                      \
    MJS_DETAIL_MAP(MJS_DETAIL_FIELD, __VA_ARGS__)                            \
  }                                                                         \
  template <class MjsVisitor>                                               \
  void mjs_visit(MjsVisitor&& mjs_v) const {                                \
    MJS_DETAIL_MAP(MJS_DETAIL_FIELD, __VA_ARGS__)                            \
  }

namespace detail {
template <class T> struct is_vector : std::false_type {};
template <class T, class A> struct is_vector<std::vector<T, A>> : std::true_type {};
template <class T> struct is_map : std::false_type {};
template <class K, class T, class C, class A> struct is_map<std::map<K, T, C, A>> : std::true_type {};

// 结构体探针：这个类型有没有 MJS_FIELDS 生成的 mjs_visit()
struct field_probe {
  template <class S, class R>
  void operator()(S, R&) const {}
};
template <class T, class = void>
struct has_fields : std::false_type {};
template <class T>
struct has_fields<T, std::void_t<decltype(std::declval<T&>().mjs_visit(std::declval<field_probe&>()))>>
    : std::true_type {};

// 能和节点直接比较的"标量"实参集合：nullptr、bool、算术类型、可转 string_view 的字符串。
// 这个谓词存在的原因只有一个 —— 把 `v["k"] == 1` 挡在"隐式转成 value"那条路上：
// 那条路每次比较都新建一份 mut_doc + arena（实测 31.9 ns/次），而就地比是 1.3 ns。
template <class T, class = void>
struct is_scalar_cmp : std::false_type {};
template <class T>
struct is_scalar_cmp<T, std::enable_if_t<std::is_arithmetic_v<T>>> : std::true_type {};
template <>
struct is_scalar_cmp<std::nullptr_t, void> : std::true_type {};
template <class T>
struct is_scalar_cmp<T, std::enable_if_t<!std::is_arithmetic_v<T> &&
                                         std::is_convertible_v<const T&, std::string_view>>>
    : std::true_type {};

// 造一个节点：标量/字符串直接落池；容器与结构体走 value 整体构造再深拷（定义在 value 之后）
template <class T>
yyjson_mut_val* node_of(yyjson_mut_doc* d, const T& x);

// 流式路径扫描：一次吐出下一段（下标或键），不分配。
struct path_scan {
  std::string_view s{};
  size_t i = 0;
  bool ok = true;

  void start() {
    i = 0;
    if (i < s.size() && s[i] == '$') ++i;
    if (i < s.size() && s[i] == '.') ++i;
  }
  // 取下一段：返回 false = 走完（ok 仍 true）或语法错（ok=false）
  bool next(bool& is_index, size_t& idx, std::string_view& key) {
    if (!ok || i >= s.size()) return false;
    if (s[i] == '[') {
      ++i;
      if (i < s.size() && (s[i] == '\'' || s[i] == '"')) {
        const char q = s[i++];
        const size_t st = i;
        while (i < s.size() && s[i] != q) ++i;
        if (i >= s.size() || i + 1 >= s.size() || s[i + 1] != ']') { ok = false; return false; }
        key = s.substr(st, i - st);
        i += 2;
        is_index = false;
        if (i < s.size() && s[i] == '.') ++i;
        return true;
      }
      size_t v = 0;
      const size_t st = i;
      while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
        v = v * 10u + static_cast<size_t>(s[i] - '0');
        ++i;
      }
      if (i == st || i >= s.size() || s[i] != ']') { ok = false; return false; }
      ++i;
      is_index = true;
      idx = v;
      if (i < s.size() && s[i] == '.') ++i;
      return true;
    }
    const size_t st = i;
    while (i < s.size() && s[i] != '.' && s[i] != '[') ++i;
    if (i == st) { ok = false; return false; }
    key = s.substr(st, i - st);
    is_index = false;
    if (i < s.size() && s[i] == '.') ++i;
    return true;
  }
};
}  // namespace detail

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
  friend class value_ref;

  size_t size() const { return toks_.size(); }
  const token& operator[](size_t i) const { return toks_[i]; }
  // 只认 a.b[2].c 这一种写法：'$' 与紧随的首个 '.' 可省，不支持 $['a'][0] 引号形式。
  // 唯一入口是构造函数 —— 不存在"构造完再调 compile 改一遍"的第二条路。
  // 语法与 detail::path_scan 完全一致（门禁把两条入口逐条比对）：
  //   a.b[2].c、$['a b'][0]、$.a[0]；'$' 与紧随的首个 '.' 可省。
  bool compile(std::string_view text) {
    ok_ = true;
    toks_.clear();
    detail::path_scan sc;
    sc.s = text;
    sc.start();
    bool is_index = false;
    size_t idx = 0;
    std::string_view key{};
    while (sc.next(is_index, idx, key)) {
      token t;
      t.is_index = is_index;
      if (is_index) t.index = idx;
      else t.key.assign(key.data(), key.size());
      toks_.push_back(std::move(t));
    }
    ok_ = sc.ok;
    if (!ok_) toks_.clear();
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


namespace detail {
// 遍历范围类型定义在各自宿主类之外：迭代器里要存一个"槽"（view / value_ref 各 16 字节），
// 只有宿主类完整定义之后才能存，而 range-for 又要求 begin()/operator* 内联可用。
struct view_items;
struct view_elements;
struct ref_items;
struct ref_elements;
}  // namespace detail

class view {
  // 遍历范围的类型只作为 auto 的载体出现，名字留在私有区（外部用 auto 接住即可）
  using elements_t = detail::view_elements;
  using items_t = detail::view_items;

 public:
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
  // 谓词直接读内核 tag，不走 type() 的 switch：热路径上 is_int() 是最常用的
  // 一次判断，让它只有一次比较（type() 仍保留，作为"完整种类"的查询）。
  bool is_int() const {
    return valid() && (yyjson_is_sint(v_) ||
                       (yyjson_is_uint(v_) && yyjson_get_uint(v_) <= static_cast<uint64_t>(INT64_MAX)));
  }
  bool is_uint() const {
    return valid() && yyjson_is_uint(v_) && yyjson_get_uint(v_) > static_cast<uint64_t>(INT64_MAX);
  }
  bool is_double() const { return valid() && yyjson_is_real(v_); }
  bool is_string() const { return valid() && yyjson_is_str(v_); }
  bool is_array() const { return valid() && yyjson_is_arr(v_); }
  bool is_object() const { return valid() && yyjson_is_obj(v_); }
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

  // ---- 比较：值语义，不分配 ----
  // 两个 view 之间交给内核深比较（不同文档之间也可以比：内核只读节点，不看文档）。
  bool operator==(const view& o) const {
    if (!v_ || !o.v_) return !v_ && !o.v_;
    return yyjson_equals(v_, o.v_) != 0;
  }
  bool operator!=(const view& o) const { return !(*this == o); }
  // 和标量/字符串比：就地读节点，不造临时 value（走隐式转换的话每次比较一次分配）。
  // 数值与现有的 value == value 同一口径：两个数值按 double 比，所以 1 == 1.0。
  template <class T, std::enable_if_t<detail::is_scalar_cmp<std::decay_t<T>>::value, int> = 0>
  bool operator==(const T& x) const {
    using U = std::decay_t<T>;
    if constexpr (std::is_same_v<U, std::nullptr_t>)
      return type() == kind::null;  // 只有真 null 为真；缺键/越界要问 valid()
    else if constexpr (std::is_same_v<U, bool>) return is_bool() && bl(false) == x;
    else if constexpr (std::is_arithmetic_v<U>) return is_number() && dbl(0.0) == static_cast<double>(x);
    else return is_string() && sv() == std::string_view(x);
  }
  template <class T, std::enable_if_t<detail::is_scalar_cmp<std::decay_t<T>>::value, int> = 0>
  bool operator!=(const T& x) const { return !(*this == x); }

  // ---- 取值：只有两条路，按"借 / 造"分，不按类型分 ----
  std::string_view sv(std::string_view def = {}) const {
    if (type() != kind::string) return def;
    return std::string_view(yyjson_get_str(v_), yyjson_get_len(v_));
  }
  template <class T>
  T as(T def = T{}) const {
    if constexpr (std::is_same_v<T, std::string>) return std::string(sv(def));
    else if constexpr (std::is_same_v<T, std::string_view>) {
      static_assert(!sizeof(T), "as<T> cannot return std::string_view: use sv() or sv(def) — a view is borrowed, not converted");
    }
    else if constexpr (std::is_same_v<T, const char*>) {
      static_assert(!sizeof(T), "as<T> cannot return const char*: use sv() or as<std::string>() — a bare pointer cannot express ownership");
    }
    else if constexpr (std::is_same_v<T, bool>) return bl(def);
    else if constexpr (std::is_floating_point_v<T>) return static_cast<T>(dbl(double(def)));
    else if constexpr (std::is_integral_v<T>) {
      // as<T> 的契约是"给我这个 T，给我不了就把 def 还我"。所以越界一律回 def：
      // 2^64-1 读 int64 不会变成 -1，-5 读 uint64 不会变成 18446744073709551611，
      // 3e9 读 int32 也不会回绕成负数。nlohmann 在这几格是 static_cast 静默回绕，
      // 这是本库有意的差别（回绕是生产事故最常见的形状：一个 id 变成 -1）。
      if constexpr (std::is_signed_v<T>) {
        const int64_t x = i64(static_cast<int64_t>(def));
        if constexpr (sizeof(T) < sizeof(int64_t)) {
          if (x < static_cast<int64_t>(std::numeric_limits<T>::min()) ||
              x > static_cast<int64_t>(std::numeric_limits<T>::max())) return def;
        }
        return static_cast<T>(x);
      } else {
        const uint64_t x = u64(static_cast<uint64_t>(def));
        if constexpr (sizeof(T) < sizeof(uint64_t)) {
          if (x > static_cast<uint64_t>(std::numeric_limits<T>::max())) return def;
        }
        return static_cast<T>(x);
      }
    }
    // 容器与结构体是"读出来物化一份"，不改变 view 的借用语义：视图本身仍是零拷贝。
    // 这里直接用内核迭代器而不是 elements() / items()：那两个范围类型在 view 之外定义
    // （迭代器里要存一个 view 作槽），在类内定义的本函数体里还是不完全类型。
    else if constexpr (detail::is_vector<T>::value) {
      using E = typename T::value_type;
      T out;
      if (yyjson_is_arr(v_)) {
        out.reserve(yyjson_arr_size(v_));
        yyjson_arr_iter it;
        yyjson_arr_iter_init(v_, &it);
        while (yyjson_val* e = yyjson_arr_iter_next(&it)) out.push_back(view(e, d_).template as<E>());
      }
      return out;
    }
    else if constexpr (detail::is_map<T>::value) {
      using E = typename T::mapped_type;
      T out;
      if (yyjson_is_obj(v_)) {
        yyjson_obj_iter it;
        yyjson_obj_iter_init(v_, &it);
        while (yyjson_val* k = yyjson_obj_iter_next(&it))
          out.emplace(std::string(yyjson_get_str(k), yyjson_get_len(k)),
                      view(yyjson_obj_iter_get_val(k), d_).template as<E>());
      }
      return out;
    }
    // 结构体：只覆盖文档里出现过的字段，缺的字段保留 def 里的值
    else if constexpr (detail::has_fields<T>::value) {
      T out = def;
      if (!is_object()) return def;
      out.mjs_visit([&](const char* name, auto& ref) {
        const view sub = (*this)[std::string_view(name)];
        if (sub.valid()) ref = sub.template as<std::decay_t<decltype(ref)>>(ref);
      });
      return out;
    }
    else {
      static_assert(!sizeof(T),
                    "as<T> covers scalars, containers and MJS_FIELDS structs only: "
                    "call to_value() for a free-form tree, or walk elements() / items()");
    }
  }

  // ---- 路径 ----
  // 字符串入口流式走完，不构造 path（旧实现为 3 段路径做 3 次堆分配；
  // 实测 94 ns 与预编译 path 19 ns 之间差的正是这 3 次分配与 token 构造）
  view find_path(std::string_view p) const {
    if (!v_) return view{};
    detail::path_scan sc;
    sc.s = p;
    sc.start();
    view cur = *this;
    bool is_index = false;
    size_t idx = 0;
    std::string_view key{};
    while (cur.v_ && sc.next(is_index, idx, key)) cur = is_index ? cur[idx] : cur[key];
    return sc.ok ? cur : view{};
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
    if (!v_) { ec = err::type_mismatch; return view{}; }
    detail::path_scan sc;
    sc.s = p;
    sc.start();
    view cur = *this;
    bool is_index = false;
    size_t idx = 0;
    std::string_view key{};
    while (sc.next(is_index, idx, key)) {
      if (is_index) {
        if (!cur.is_array()) { ec = err::type_mismatch; return view{}; }
        if (idx >= cur.size()) { ec = err::no_such_index; return view{}; }
        cur = cur[idx];
      } else {
        if (!cur.is_object()) { ec = err::type_mismatch; return view{}; }
        cur = cur[key];
        if (!cur.valid()) { ec = err::no_such_key; return view{}; }
      }
    }
    if (!sc.ok) { ec = err::bad_path; return view{}; }
    ec = err::ok;
    return cur;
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
  elements_t elements() const;
  items_t items() const;

  // ---- 序列化 ----
  std::string dump(int indent = -1) const { return dump_sized_(indent, 8192); }
  // 零拷贝：指向本线程复用缓冲，下一次本线程 dump 后失效
  std::string_view dump_view(int indent = -1) const;
  // 零分配：写进调用方缓冲，容量不足返回 0
  size_t dump_to(char* buf, size_t cap, int indent = -1) const;
  // 复用 out 已有容量：容量够时零分配
  void dump_to(std::string& out, int indent = -1) const;
  // 任意带 write(buf, n) 的 sink（std::ostream 及其派生、自定义缓冲）：
  // 直接写 dump_view() 的结果，不再先造一份 std::string（实测 ostream 路径 1.36x）
  template <class Sink>
  void dump_to(Sink& sink, int indent = -1) const {
    const std::string_view s = dump_view(indent);
    sink.write(s.data(), s.size());
  }

  // 内核指针不从这里出：需要自己递归热扫描时用 detail::raw(v)（后门，随内核版本变化）。

  value to_value() const;

 private:
  // 容量提示版：只给库内用（doc 直接把源长度递进来），不占公开面。
  std::string dump_sized_(int indent, size_t reserve) const;
  friend class doc;
  friend struct detail::raw_access;

  // 输出容量估计的输入长度：内核把「解析时读了多少字节」记在 doc 上，
  // 用它比调用点传的常数准得多（子视图也能拿到整篇的量级）。
  size_t hint_len(size_t fallback) const { return d_ && d_->dat_read ? d_->dat_read : fallback; }

  // 取值同样按 tag 分支：整数是最常见的一支，所以 sint / uint 放最前，
  // 未命中再落到浮点、最后是默认值（不再为"是不是数字"先跑一遍 switch）。
  // 越界一律回默认值，绝不做"静默回绕"：2^64-1 读 int64 拿到的是 def 而不是 -1，
  // -5 读 uint64 拿到的是 def 而不是 18446744073709551611，1.79e308 读 int64 不是
  // 未定义行为（double -> 整数越界转换在 C++ 里是 UB，实测 UBSan 会当场报）。
  // 界值本身是可精确表示的 double：2^63 = 9223372036854775808.0、2^64 = 18446744073709551616.0。
  int64_t i64(int64_t def) const {
    if (!v_) return def;
    if (yyjson_is_sint(v_)) return yyjson_get_sint(v_);
    if (yyjson_is_uint(v_)) {
      const uint64_t u = yyjson_get_uint(v_);
      return u <= static_cast<uint64_t>(INT64_MAX) ? static_cast<int64_t>(u) : def;
    }
    if (yyjson_is_real(v_)) {
      const double r = yyjson_get_real(v_);
      if (!(r >= -9223372036854775808.0 && r < 9223372036854775808.0)) return def;
      return static_cast<int64_t>(r);
    }
    return def;
  }
  uint64_t u64(uint64_t def) const {
    if (!v_) return def;
    if (yyjson_is_uint(v_)) return yyjson_get_uint(v_);
    if (yyjson_is_sint(v_)) {
      const int64_t i = yyjson_get_sint(v_);
      return i >= 0 ? static_cast<uint64_t>(i) : def;
    }
    if (yyjson_is_real(v_)) {
      const double r = yyjson_get_real(v_);
      if (!(r >= 0.0 && r < 18446744073709551616.0)) return def;
      return static_cast<uint64_t>(r);
    }
    return def;
  }
  double dbl(double def) const {
    if (!v_) return def;
    if (yyjson_is_real(v_)) return yyjson_get_real(v_);
    if (yyjson_is_sint(v_)) return static_cast<double>(yyjson_get_sint(v_));
    if (yyjson_is_uint(v_)) return static_cast<double>(yyjson_get_uint(v_));
    return def;
  }
  bool bl(bool def) const {
    if (!v_) return def;
    return yyjson_is_bool(v_) ? yyjson_get_bool(v_) : def;
  }

  yyjson_val* v_ = nullptr;
  yyjson_doc* d_ = nullptr;
};


namespace detail {
// 只读数组遍历。operator* 返回引用（held_ 是这个迭代器自己的槽，随迭代器活到循环体
// 结束），这样 for (auto& e : ...) / for (auto&& e : ...) 都能绑，for (auto e : ...) 照旧拷贝。
struct view_elements {
  struct it {
    yyjson_arr_iter iter_{};
    yyjson_val* cur_ = nullptr;
    yyjson_doc* d_ = nullptr;
    mutable view held_{};
    view& operator*() {
      held_ = view(cur_, d_);
      return held_;
    }
    const view& operator*() const {
      held_ = view(cur_, d_);
      return held_;
    }
    it& operator++() {
      cur_ = yyjson_arr_iter_next(&iter_);
      return *this;
    }
    bool operator!=(const it& o) const { return (cur_ != nullptr) != (o.cur_ != nullptr); }
  };
  it begin() { return first_(); }
  it begin() const { return first_(); }
  it first_() const {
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

// 只读对象遍历。对象在 yyjson 里是 [key, value, key, value, ...] 连续存放，
// next() 返回 key，value 用 yyjson_obj_iter_get_val() 取（不做 key+1 的指针算术）。
struct view_items {
  struct it {
    yyjson_obj_iter iter_{};
    yyjson_val* key_ = nullptr;
    yyjson_doc* d_ = nullptr;
    mutable std::pair<std::string_view, view> held_{};
    std::pair<std::string_view, view> make_() const {
      return {std::string_view(yyjson_get_str(key_), yyjson_get_len(key_)),
              view(yyjson_obj_iter_get_val(key_), d_)};
    }
    std::pair<std::string_view, view>& operator*() {
      held_ = make_();
      return held_;
    }
    const std::pair<std::string_view, view>& operator*() const {
      held_ = make_();
      return held_;
    }
    it& operator++() {
      key_ = yyjson_obj_iter_next(&iter_);
      return *this;
    }
    bool operator!=(const it& o) const { return (key_ != nullptr) != (o.key_ != nullptr); }
  };
  it begin() { return first_(); }
  it begin() const { return first_(); }
  it first_() const {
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
}  // namespace detail

inline view::elements_t view::elements() const {
  elements_t r;
  if (!v_ || yyjson_get_type(v_) != YYJSON_TYPE_ARR) return r;
  r.a_ = v_;
  r.n_ = yyjson_arr_size(v_);
  r.d_ = d_;
  r.ok_ = true;
  return r;
}

inline view::items_t view::items() const {
  items_t r;
  if (!v_ || yyjson_get_type(v_) != YYJSON_TYPE_OBJ) return r;
  r.o_ = v_;
  r.n_ = yyjson_obj_size(v_);
  r.d_ = d_;
  r.ok_ = true;
  return r;
}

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

// 解析选项：把"留不留源文本"与"允不允许注释"合成一个参数。
// 两个开关如果都做成位置参数，调用点会变成 parse(s, false, true) —— 没人读得懂；
// 而重载全排列是 2×2=4 个，再加 bad_pos 就是 8 个。
// 用法：doc::parse(s, mjs::parse_opts{source_policy::keep, comments::allow});
// 3.0.0 起第二位置只接受 parse_opts 一个类型：只打开其中一个开关时用下面两个工厂，
// 不再提供 parse(s, source_policy::keep) / parse(s, comments::allow) 这类便捷重载
// （它们让同一个位置在 doc 上是 policy、在 value 上是 comments）。
struct parse_opts {
  source_policy policy = source_policy::drop;
  comments cs = comments::reject;
};

// 只打开一个开关的写法，替代 3.0.0 删掉的按枚举写的便捷重载。
//   doc::parse(s, mjs::keep_source())   留一份源文本
//   doc::parse(s, mjs::comments_on())   允许注释
inline constexpr parse_opts keep_source() noexcept {
  return parse_opts{source_policy::keep, comments::reject};
}
inline constexpr parse_opts comments_on() noexcept {
  return parse_opts{source_policy::drop, comments::allow};
}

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
  // drop（默认）：不留源文本，source() 返回空、has_source() 为 false。内核在非 insitu
  //   模式下会把整篇拷进它自己的内存池（已实测：输入释放后字符仍然可读），所以丢掉源
  //   缓冲是安全的，这条路径的分配次数与裸内核完全相同 —— 服务端高频解析用它，
  //   默认就是它：默认值必须代表推荐用法，否则每个请求都白付一次拷贝。
  // keep：留一份源文本，source() 可回放输入。代价是每个文档多一次输入长度大小的
  //   拷贝（小文档上是多一次 malloc），REST 实测 +8%。
  // 「我还能不能回放原文」用 has_source() 查，不要靠记自己传了什么。
  static doc parse(std::string_view s) { return parse_core_(s, {}, nullptr); }
  static doc parse(std::string_view s, const parse_opts& o) { return parse_core_(s, o, nullptr); }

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
      // 且 source() 仍然可用。想要真就地解析，调用方 body.reserve(size + YYJSON_PADDING_SIZE) 即可。
      dd.src_ok_ = true;
      dd.d_ = yyjson_read(p, n, 0);
    }
    return dd;
  }

  static doc parse(std::string_view s, err& ec) { return parse(s, ec, parse_opts{}); }

  // 注释只在显式允许时放行。读侧用 doc 的服务端要读带注释的配置，所以这一格必须
  // 和 value::parse 一样能开（1.0.0 之前只有 value 能开，是能力缺口不是风格问题）。
  static doc parse(std::string_view s, err& ec, const parse_opts& o) {
    doc d = parse(s, o);
    ec = d.valid() ? err::ok : err::bad_syntax;
    return d;
  }

  // 解析失败时把出错字节偏移写进 bad_pos（成功时置 0）。没有这个入口，
  // 层里就只能报一个 bad_syntax，调用方拿不到"错在第几个字节"。
  // 规则：带诊断的形态只收 parse_opts —— 简写（parse(s, sp)）只存在于最简单的那一格，
  // 否则每一种诊断组合都要再复制一份简写，2×2 就是这么长出来的。
  static doc parse(std::string_view s, err& ec, size_t& bad_pos, const parse_opts& o = {}) {
    yyjson_read_err re{};
    doc dd = parse_core_(s, o, &re);
    if (dd.d_) { ec = err::ok; bad_pos = 0; } else { ec = err::bad_syntax; bad_pos = re.pos; }
    return dd;
  }

  // 任意流式输入（std::istream 及其派生、自定义带 read/gcount 的流）
  template <class Stream, class = decltype(std::declval<Stream&>().gcount())>
  static doc parse(Stream& is) {
    std::string buf;
    char chunk[4096];
    while (is.read(chunk, sizeof chunk) || is.gcount() > 0) {
      buf.append(chunk, static_cast<size_t>(is.gcount()));
      if (!is) break;
    }
    // 默认 drop 策略下内核自持一份，buf 可以就地销毁
    return parse(std::string_view(buf));
  }

  static doc parse_insitu(std::string&& s, err& ec) {
    doc d = parse_insitu(std::move(s));
    ec = d.valid() ? err::ok : err::bad_syntax;
    return d;
  }

  bool reload(std::string_view s) { return reload(s, parse_opts{}); }

  bool reload(std::string_view s, err& ec) { return reload(s, ec, parse_opts{}); }

  bool reload(std::string_view s, const parse_opts& o) {
    doc d = parse_core_(s, o, nullptr);
    const bool ok = d.d_ != nullptr;
    adopt_(d);
    return ok;
  }

  bool reload(std::string_view s, err& ec, const parse_opts& o) {
    size_t bp = 0;                 // 不带 bad_pos 的入口：偏移只在本函数内消化
    return reload(s, ec, bp, o);
  }

  bool reload(std::string_view s, err& ec, size_t& bad_pos, const parse_opts& o) {
    yyjson_read_err re{};
    doc d = parse_core_(s, o, &re);
    const bool ok = d.d_ != nullptr;
    adopt_(d);
    ec = ok ? err::ok : err::bad_syntax;
    bad_pos = ok ? 0 : re.pos;
    return ok;
  }

  // 就地重载：长连接上每帧换一片缓冲、还想免掉一次拷入时用这条（与 parse_insitu 同口径，
  // 输入会被改写、source() 不再可回放；有尾部余量才真就地）。
  bool reload_insitu(std::string&& s) {
    doc d = parse_insitu(std::move(s));
    const bool ok = d.d_ != nullptr;
    adopt_(d);
    return ok;
  }
  bool reload_insitu(std::string&& s, err& ec) {
    const bool r = reload_insitu(std::move(s));
    ec = r ? err::ok : err::bad_syntax;
    return r;
  }

  bool valid() const { return d_ != nullptr; }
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
      return detail::dump_owned(yyjson_doc_get_root(d_), indent, in_len_);
    }
    return root().dump_sized_(indent, in_len_ + 32);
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
      detail::dump_into(out, yyjson_doc_get_root(d_), indent, in_len_);
      return;
    }
    root().dump_to(out, indent);
  }

  // 任意带 write(buf, n) 的 sink（std::ostream 及其派生、自定义缓冲）：
  // 直接写 dump_view() 的结果，不再先造一份 std::string（实测 ostream 路径 1.36x）
  template <class Sink>
  void dump_to(Sink& sink, int indent = -1) const {
    const std::string_view s = dump_view(indent);
    sink.write(s.data(), s.size());
  }

  // 还能不能回放原文（keep 且未被 insitu 改写）。drop 是默认，所以这条要显式问。
  bool has_source() const { return src_ok_; }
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

  // 唯一的内核解析入口：policy（留不留源）与 comments（放不放注释）都在这里落地，
  // 上面每个公开重载都只是它的参数投影 —— 这样新增一个开关不会变成重载排列组合。
  static doc parse_core_(std::string_view s, const parse_opts& o, yyjson_read_err* re) {
    doc dd;
    dd.in_len_ = s.size();
    const yyjson_read_flag flg = o.cs == comments::allow ? YYJSON_READ_ALLOW_COMMENTS : 0;
    if (o.policy == source_policy::keep) {
      dd.src_.assign(s);
      dd.src_ok_ = true;
      const char* p = dd.src_.data();
      size_t n = dd.src_.size();
      skip_bom(p, n);
      dd.d_ = yyjson_read_opts(const_cast<char*>(p), n, flg, nullptr, re);
    } else {
      dd.src_ok_ = false;
      const char* p = s.data();
      size_t n = s.size();
      skip_bom(p, n);
      dd.d_ = yyjson_read_opts(const_cast<char*>(p), n, flg, nullptr, re);
    }
    return dd;
  }
  // 把刚解析好的临时 doc 整体搬进 *this（reload / reload_insitu 共用）
  void adopt_(doc& d) {
    yyjson_doc_free(d_);
    d_ = d.d_;
    d.d_ = nullptr;          // 所有权已经搬过来
    src_ = std::move(d.src_);
    src_ok_ = d.src_ok_;
    in_len_ = d.in_len_;
  }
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

inline std::string view::dump_sized_(int indent, size_t reserve) const {
  if (!v_) return std::string("null");
  // 任意子树都交给内核写器：yyjson_val_write_buf() 接受 val 而不是 doc，
  // 所以子视图（d["a"].dump()）也走同一条零分配路径，不必再进本库的递归写器。
  if (detail::kernel_indent(indent)) {
    return detail::dump_owned(v_, indent, hint_len(reserve));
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
    detail::dump_into(out, v_, indent, hint_len(8192));
    return;
  }
  out = dump(indent);
}

namespace detail {
// 可变树的输出：内核写器只认 0/2/4 三档缩进；其余缩进走本库递归写器 put_mval。
// 容量估计不再有 dat_read 可借（可变文档不记源长度），改用"上一次成功输出的长度"：
// 同一进程反复写同一份文档时估计立即命中，大小变化时最多多试一轮。
inline size_t& tl_last_out() {
  static thread_local size_t v = 4096;
  return v;
}

inline size_t write_mut_val(char* buf, size_t cap, yyjson_mut_val* v, int indent) {
  if (!buf || !cap || !v) return 0;
  yyjson_write_err e{};
  return yyjson_mut_val_write_buf(buf, cap, v, flag_for(indent), &e);
}

inline size_t write_mut_grow(yyjson_mut_val* v, int indent) {
  // 可变文档不记源长度，没有 hint_len 可用：起点取"本线程上次成功的输出长度"，
  // 不够就倍增。内核在容量不足时先判长度、不写内容，所以多试几轮很便宜；
  // 轮数给到 21（4096 << 21 = 8 GB）足以覆盖任何真实文档。
  size_t need = est_out(tl_last_out(), indent);
  for (int i = 0; i < 21; ++i) {
    char* b = tl_out(need);
    if (!b) return 0;
    const size_t n = write_mut_val(b, need, v, indent);
    if (n) {
      // 记历史最大而不是"上一次"：同一进程里大小文档混着写时，起点不会被
      // 一份小文档重置回 1 KB，省掉大文档每轮都要经历的多次倍增重写。
      if (n > tl_last_out()) tl_last_out() = n;
      return n;
    }
    need = need * 2 + 4096;
  }
  return 0;
}

// 可变文档版的「直接写进要交回去的 std::string」：与只读版同一个思路，
// 区别是没有源长度可估，起点取本线程上次成功的输出长度（tl_last_out），
// 偏大就按 1/4 收回来，避免为小文档 memset 一大片。
inline void dump_into_mut(std::string& out, yyjson_mut_val* v, int indent) {
  if (!v) { out.assign("null"); return; }
  size_t cap = tl_last_out() + 8 * 64 + 16;
  if (cap < 256) cap = 256;
  for (int i = 0; i < 4; ++i) {
    out.resize(cap);
    yyjson_write_err e{};
    const size_t n = yyjson_mut_val_write_buf(&out[0], cap, v, flag_for(indent), &e);
    if (n) {
      out.resize(n);
      if (n > tl_last_out()) tl_last_out() = n;
      return;
    }
    cap = cap * 2 + 4096;
  }
  const size_t n = write_mut_grow(v, indent);
  if (!n) { out.clear(); return; }
  out.assign(tl_out(n), n);
}

// 可变文档版：与只读版同一套契约（cap >= 输出 + 8×嵌套层数 + 16 是单次直写，
// 更紧的容量退回线程缓冲再拷一次，因此 cap >= 输出长度 + 1 恒定成立）
inline size_t write_mut_to_caller(char* buf, size_t cap, yyjson_mut_val* v, int indent) {
  if (!buf || !cap || !v) return 0;
  const size_t direct = write_mut_val(buf, cap, v, indent);
  if (direct) return direct;
  const size_t n = write_mut_grow(v, indent);
  if (!n || n + 1 > cap) return 0;
  std::memcpy(buf, tl_out(n), n);
  buf[n] = '\0';
  return n;
}

void put_mval(outbuf& o, yyjson_mut_val* v, int ind, int lvl);

// 只读子树 -> 可变树：内核的 yyjson_mut_val_mut_copy 只吃可变节点，
// 而 view 手里是只读节点，所以这一步只能逐节点搬（一次递归，不重解析）。
inline yyjson_mut_val* mut_from_val(yyjson_mut_doc* d, yyjson_val* v) {
  if (!v) return yyjson_mut_null(d);
  switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_NULL: return yyjson_mut_null(d);
    case YYJSON_TYPE_BOOL: return yyjson_mut_bool(d, yyjson_get_bool(v));
    case YYJSON_TYPE_STR: return yyjson_mut_strncpy(d, yyjson_get_str(v), yyjson_get_len(v));
    case YYJSON_TYPE_NUM: {
      switch (yyjson_get_subtype(v)) {
        case YYJSON_SUBTYPE_UINT: return yyjson_mut_uint(d, yyjson_get_uint(v));
        case YYJSON_SUBTYPE_SINT: return yyjson_mut_sint(d, yyjson_get_sint(v));
        default: return yyjson_mut_real(d, yyjson_get_real(v));
      }
    }
    case YYJSON_TYPE_ARR: {
      yyjson_mut_val* a = yyjson_mut_arr(d);
      yyjson_arr_iter it;
      yyjson_arr_iter_init(v, &it);
      while (yyjson_val* e = yyjson_arr_iter_next(&it))
        yyjson_mut_arr_add_val(a, mut_from_val(d, e));
      return a;
    }
    case YYJSON_TYPE_OBJ: {
      yyjson_mut_val* o = yyjson_mut_obj(d);
      yyjson_obj_iter it;
      yyjson_obj_iter_init(v, &it);
      while (yyjson_val* k = yyjson_obj_iter_next(&it)) {
        yyjson_mut_val* kn = yyjson_mut_strncpy(d, yyjson_get_str(k), yyjson_get_len(k));
        yyjson_mut_val* vn = mut_from_val(d, yyjson_obj_iter_get_val(k));
        // 用 insert(size) 尾插：允许重复键（与 doc 同形），且是 O(1) 追加；
        // obj_put 会按 key 查重（重复键被折叠）并多付一次线性扫描。
        if (kn && vn) yyjson_mut_obj_insert(o, kn, vn, yyjson_mut_obj_size(o));
      }
      return o;
    }
    default: return yyjson_mut_null(d);
  }
}

inline void put_mval(outbuf& o, yyjson_mut_val* v, int ind, int lvl) {
  if (!v) { o.put("null", 4); return; }
  switch (yyjson_mut_get_type(v)) {
    case YYJSON_TYPE_NULL: o.put("null", 4); return;
    case YYJSON_TYPE_BOOL: {
      const bool b = yyjson_mut_get_bool(v);
      o.put(b ? "true" : "false", b ? 4 : 5);
      return;
    }
    case YYJSON_TYPE_STR:
      put_string(o, std::string_view(yyjson_mut_get_str(v), yyjson_mut_get_len(v)));
      return;
    case YYJSON_TYPE_NUM: {
      const uint8_t st = yyjson_mut_get_subtype(v);
      if (st == YYJSON_SUBTYPE_UINT) {
        char b[24];
        const auto r = std::to_chars(b, b + sizeof b, yyjson_mut_get_uint(v));
        o.put(b, static_cast<size_t>(r.ptr - b));
        return;
      }
      if (st == YYJSON_SUBTYPE_SINT) {
        char b[24];
        const auto r = std::to_chars(b, b + sizeof b, yyjson_mut_get_sint(v));
        o.put(b, static_cast<size_t>(r.ptr - b));
        return;
      }
      put_double(o, yyjson_mut_get_real(v));
      return;
    }
    case YYJSON_TYPE_ARR: {
      if (yyjson_mut_arr_size(v) == 0) { o.put("[]", 2); return; }
      o.put('[');
      bool first = true;
      yyjson_mut_arr_iter it;
      yyjson_mut_arr_iter_init(v, &it);
      while (yyjson_mut_val* e = yyjson_mut_arr_iter_next(&it)) {
        if (!first) o.put(',');
        first = false;
        if (ind >= 0) { o.put('\n'); o.put_repeat(' ', size_t(lvl + 1) * size_t(ind)); }
        put_mval(o, e, ind, lvl + 1);
      }
      if (ind >= 0) { o.put('\n'); o.put_repeat(' ', size_t(lvl) * size_t(ind)); }
      o.put(']');
      return;
    }
    default: {
      if (yyjson_mut_obj_size(v) == 0) { o.put("{}", 2); return; }
      o.put('{');
      bool first = true;
      yyjson_mut_obj_iter it;
      yyjson_mut_obj_iter_init(v, &it);
      while (yyjson_mut_val* k = yyjson_mut_obj_iter_next(&it)) {
        if (!first) o.put(',');
        first = false;
        if (ind >= 0) { o.put('\n'); o.put_repeat(' ', size_t(lvl + 1) * size_t(ind)); }
        put_string(o, std::string_view(yyjson_mut_get_str(k), yyjson_mut_get_len(k)));
        o.put(':');
        if (ind >= 0) o.put(' ');
        put_mval(o, yyjson_mut_obj_iter_get_val(k), ind, lvl + 1);
      }
      if (ind >= 0) { o.put('\n'); o.put_repeat(' ', size_t(lvl) * size_t(ind)); }
      o.put('}');
      return;
    }
  }
}
}  // namespace detail

class value;

// ============================================================================
//  可变节点句柄：value_ref
// ============================================================================
// 指向可变文档（yyjson_mut_doc）里的一个节点。读操作与 view 同一套语义
// （无效句柄读出来就是 null）；写操作就地改节点内容，所以
//   v["a"]["b"] = 1;      // 一路链下去，不需要中间的 value 对象
// 只有 16 字节（doc + 节点指针），按值传递。
class value_ref {
 public:
  value_ref() = default;
  value_ref(const value_ref&) = default;
  value_ref(yyjson_mut_doc* d, yyjson_mut_val* n) : d_(d), n_(n) {}

  // 句柄有效 = 指向一个节点。value 不需要它（value 永远代表一个值，null 也算值）。
  bool valid() const { return n_ != nullptr; }
  explicit operator bool() const { return n_ != nullptr; }

  // ---- 类型判定（与 view/value 同一套谓词）----
  kind type() const {
    if (!n_) return kind::invalid;
    if (yyjson_mut_is_null(n_)) return kind::null;
    if (yyjson_mut_is_bool(n_)) return kind::boolean;
    // 与 view 同一口径：内核把非负整数一律存成 UINT，装得进 int64 的报 integer，
    // 装不下的才报 uinteger —— 三层对同一个数字必须给同一个 kind。
    if (yyjson_mut_is_uint(n_))
      return yyjson_mut_get_uint(n_) <= static_cast<uint64_t>(INT64_MAX) ? kind::integer : kind::uinteger;
    if (yyjson_mut_is_sint(n_)) return kind::integer;
    if (yyjson_mut_is_real(n_)) return kind::real;
    if (yyjson_mut_is_str(n_)) return kind::string;
    if (yyjson_mut_is_arr(n_)) return kind::array;
    if (yyjson_mut_is_obj(n_)) return kind::object;
    return kind::null;
  }
  // 全部由 type() 派生：谓词与 type() 永远自洽，也与 view/doc 逐条对齐
  bool is_null() const { return type() == kind::null; }
  bool is_bool() const { return type() == kind::boolean; }
  bool is_int() const { return type() == kind::integer; }
  bool is_uint() const { return type() == kind::uinteger; }
  bool is_double() const { return type() == kind::real; }
  bool is_number() const { const kind t = type(); return t == kind::integer || t == kind::uinteger || t == kind::real; }
  bool is_string() const { return type() == kind::string; }
  bool is_array() const { return type() == kind::array; }
  bool is_object() const { return type() == kind::object; }
  bool is_structured() const { return is_array() || is_object(); }
  size_t size() const {
    if (!n_) return 0;
    if (yyjson_mut_is_obj(n_)) return yyjson_mut_obj_size(n_);
    if (yyjson_mut_is_arr(n_)) return yyjson_mut_arr_size(n_);
    return 0;
  }
  bool empty() const { return size() == 0; }

  // ---- 读 ----
  std::string_view sv(std::string_view def = {}) const {
    if (n_ && yyjson_mut_is_str(n_)) return std::string_view(yyjson_mut_get_str(n_), yyjson_mut_get_len(n_));
    return def;
  }
  template <class T>
  T as(T def = T{}) const {
    if constexpr (std::is_same_v<T, std::string>) return is_string() ? std::string(sv()) : def;
    else if constexpr (std::is_same_v<T, std::string_view>) {
      static_assert(!sizeof(T), "as<T> cannot return std::string_view: use sv() or sv(def) — a view is borrowed, not converted");
    }
    else if constexpr (std::is_same_v<T, const char*>) {
      static_assert(!sizeof(T), "as<T> cannot return const char*: use sv() or as<std::string>() — a bare pointer cannot express ownership");
    }
    // 与 view::as<T> 逐条同口径：bool 只认 bool 节点；整数越界一律回 def，绝不静默回绕
    // （2^64-1 读 int64 得 def，-5 读 uint64 得 def，3e9 读 int32 得 def）。
    else if constexpr (std::is_same_v<T, bool>) return bl(def);
    else if constexpr (std::is_integral_v<T>) {
      if constexpr (std::is_signed_v<T>) {
        const int64_t x = i64(static_cast<int64_t>(def));
        if constexpr (sizeof(T) < sizeof(int64_t)) {
          if (x < static_cast<int64_t>(std::numeric_limits<T>::min()) ||
              x > static_cast<int64_t>(std::numeric_limits<T>::max())) return def;
        }
        return static_cast<T>(x);
      } else {
        const uint64_t x = u64(static_cast<uint64_t>(def));
        if constexpr (sizeof(T) < sizeof(uint64_t)) {
          if (x > static_cast<uint64_t>(std::numeric_limits<T>::max())) return def;
        }
        return static_cast<T>(x);
      }
    }
    else if constexpr (std::is_floating_point_v<T>) return static_cast<T>(dbl(static_cast<double>(def)));
    else if constexpr (detail::is_vector<T>::value) {
      using E = typename T::value_type;
      T out;
      if (yyjson_mut_is_arr(n_)) {
        out.reserve(yyjson_mut_arr_size(n_));
        yyjson_mut_arr_iter it;
        yyjson_mut_arr_iter_init(n_, &it);
        while (yyjson_mut_val* e = yyjson_mut_arr_iter_next(&it))
          out.push_back(value_ref(d_, e).template as<E>());
      }
      return out;
    }
    else if constexpr (detail::is_map<T>::value) {
      using E = typename T::mapped_type;
      T out;
      if (yyjson_mut_is_obj(n_)) {
        yyjson_mut_obj_iter it;
        yyjson_mut_obj_iter_init(n_, &it);
        while (yyjson_mut_val* k = yyjson_mut_obj_iter_next(&it))
          out.emplace(std::string(yyjson_mut_get_str(k), yyjson_mut_get_len(k)),
                      value_ref(d_, yyjson_mut_obj_iter_get_val(k)).template as<E>());
      }
      return out;
    }
    else if constexpr (detail::has_fields<T>::value) {
      T out = def;
      if (yyjson_mut_is_obj(n_)) {
        out.mjs_visit([&](const char* name, auto& ref) {
          const value_ref sub = ro_key_(std::string_view(name));
          if (sub.valid()) ref = sub.template as<std::decay_t<decltype(ref)>>(ref);
        });
      }
      return out;
    }
    else return def;
  }

  bool contains(std::string_view key) const { return ro_key_(key).valid(); }

  // ---- 子节点：写路径（键/下标不存在就补一个 null 占位）----
  value_ref operator[](std::string_view key) {
    if (!d_ || !to_obj_()) return {};
    const char* kp = key.data() ? key.data() : "";
    yyjson_mut_val* c = yyjson_mut_obj_getn(n_, kp, key.size());
    if (!c) {
      yyjson_mut_val* kn = yyjson_mut_strncpy(d_, kp, key.size());
      c = yyjson_mut_null(d_);
      if (!kn || !c || !yyjson_mut_obj_insert(n_, kn, c, yyjson_mut_obj_size(n_))) return {};
    }
    return value_ref(d_, c);
  }
  value_ref operator[](size_t i) {
    if (!d_ || !to_arr_()) return {};
    while (yyjson_mut_arr_size(n_) <= i) {
      if (!yyjson_mut_arr_add_val(n_, yyjson_mut_null(d_))) return {};
    }
    return value_ref(d_, yyjson_mut_arr_get(n_, i));
  }
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool> && !std::is_same_v<I, size_t>, int> = 0>
  value_ref operator[](I i) { return (*this)[size_t(i)]; }

  // 只读下标：不补占位（const 的对象不该因为读一次就长出新键），且返回**只读句柄**
  // —— 所以 j["a"] = 1 在 j 为 const 时是编译错误，而不是悄悄改树。读侧照旧。
  const value_ref operator[](std::string_view key) const { return ro_key_(key); }
  const value_ref operator[](size_t i) const { return ro_idx_(i); }
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool> && !std::is_same_v<I, size_t>, int> = 0>
  const value_ref operator[](I i) const { return (*this)[size_t(i)]; }

  value_ref find(std::string_view key) const { return ro_key_(key); }
  value_ref find_path(std::string_view p) const {
    if (!n_) return {};
    detail::path_scan sc;
    sc.s = p;
    sc.start();
    yyjson_mut_val* cur = n_;
    bool is_index = false;
    size_t idx = 0;
    std::string_view key{};
    while (cur && sc.next(is_index, idx, key)) {
      if (is_index) {
        if (!yyjson_mut_is_arr(cur)) return {};
        cur = yyjson_mut_arr_get(cur, idx);
      } else {
        if (!yyjson_mut_is_obj(cur)) return {};
        cur = yyjson_mut_obj_getn(cur, key.data() ? key.data() : "", key.size());
      }
    }
    if (!sc.ok) return {};
    return value_ref(d_, cur);
  }
  // 遍历只移动裸节点指针：value_ref 的 operator= 是"写节点内容"，
  // 用它来改"当前走到哪"会把整棵树写坏。
  value_ref find_path(const path& p) const {
    if (!p.valid() || !n_) return {};
    yyjson_mut_val* cur = n_;
    for (size_t i = 0; i < p.size(); ++i) {
      const path::token& t = p[i];
      if (!cur) return {};
      if (t.is_index) {
        if (!yyjson_mut_is_arr(cur)) return {};
        cur = yyjson_mut_arr_get(cur, t.index);
      } else {
        if (!yyjson_mut_is_obj(cur)) return {};
        cur = yyjson_mut_obj_getn(cur, t.key.data() ? t.key.data() : "", t.key.size());
      }
    }
    return value_ref(d_, cur);
  }
  // 带原因的存在性查询：命中 ec=ok；缺键 no_such_key；非对象/非数组 type_mismatch。
  value_ref get(std::string_view key, err& ec) const {
    if (!n_ || !yyjson_mut_is_obj(n_)) { ec = err::type_mismatch; return {}; }
    value_ref r = ro_key_(key);
    ec = r.valid() ? err::ok : err::no_such_key;
    return r;
  }
  value_ref get_path(std::string_view p, err& ec) const {
    if (!n_) { ec = err::type_mismatch; return {}; }
    detail::path_scan sc;
    sc.s = p;
    sc.start();
    yyjson_mut_val* cur = n_;
    bool is_index = false;
    size_t idx = 0;
    std::string_view key{};
    while (sc.next(is_index, idx, key)) {
      if (is_index) {
        if (!yyjson_mut_is_arr(cur)) { ec = err::type_mismatch; return {}; }
        if (yyjson_mut_arr_size(cur) <= idx) { ec = err::no_such_index; return {}; }
        cur = yyjson_mut_arr_get(cur, idx);
      } else {
        if (!yyjson_mut_is_obj(cur)) { ec = err::type_mismatch; return {}; }
        cur = yyjson_mut_obj_getn(cur, key.data() ? key.data() : "", key.size());
        if (!cur) { ec = err::no_such_key; return {}; }
      }
    }
    if (!sc.ok) { ec = err::bad_path; return {}; }
    ec = err::ok;
    return value_ref(d_, cur);
  }
  value_ref get_path(const path& p, err& ec) const {
    if (!p.valid()) { ec = err::bad_path; return {}; }
    if (!n_) { ec = err::type_mismatch; return {}; }
    yyjson_mut_val* cur = n_;
    for (size_t i = 0; i < p.size(); ++i) {
      const path::token& t = p[i];
      if (t.is_index) {
        if (!yyjson_mut_is_arr(cur)) { ec = err::type_mismatch; return {}; }
        if (yyjson_mut_arr_size(cur) <= t.index) { ec = err::no_such_index; return {}; }
        cur = yyjson_mut_arr_get(cur, t.index);
      } else {
        if (!yyjson_mut_is_obj(cur)) { ec = err::type_mismatch; return {}; }
        cur = yyjson_mut_obj_getn(cur, t.key.data() ? t.key.data() : "", t.key.size());
        if (!cur) { ec = err::no_such_key; return {}; }
      }
    }
    ec = err::ok;
    return value_ref(d_, cur);
  }

  // ---- 写：就地改节点（节点地址不变，父容器里的链接不动，也不新增节点）----
  // 标量一律走内核的 set_*：它只改 tag 与 uni，不向 arena 落节点。
  // 旧实现是"造一个新节点再把内容 memcpy 进老节点"，多一次落池（实测 65 ns/次），
  // 且新节点永不回收（3M 次赋值 +70 MB RSS）—— 就地写把这两条一起消掉。
  value_ref& operator=(std::nullptr_t) {
    if (n_) yyjson_mut_set_null(n_);
    return *this;
  }
  value_ref& operator=(bool b) {
    if (n_) yyjson_mut_set_bool(n_, b);
    return *this;
  }
  value_ref& operator=(const char* s) { return *this = std::string_view(s ? s : ""); }
  // std::string 必须显式接住：它同时能隐式转成 string_view（这里）和 value（value 的字符串构造），
  // 两个 operator= 都成立就成了歧义 —— 用户写 v["k"] = std::string("x") 会编译失败。
  // 精确匹配一个重载，歧义消失，语义仍然是"放进一个字符串"。
  value_ref& operator=(const std::string& s) { return *this = std::string_view(s); }
  value_ref& operator=(std::string&& s) { return *this = std::string_view(s); }
  value_ref& operator=(std::string_view s) {
    // 字符串必须落池（内核不持有外部指针），但只落字符串本身，不再多落一个节点
    if (d_ && n_) yyjson_mut_set_strncpy(n_, s.data() ? s.data() : "", s.size(), d_);
    return *this;
  }
  value_ref& operator=(double x) {
    if (n_) yyjson_mut_set_real(n_, x);
    return *this;
  }
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool>, int> = 0>
  value_ref& operator=(I x) {
    if (n_) {
      if constexpr (std::is_signed_v<I>) yyjson_mut_set_sint(n_, static_cast<int64_t>(x));
      else yyjson_mut_set_uint(n_, static_cast<uint64_t>(x));
    }
    return *this;
  }
  value_ref& operator=(const value& x);
  value_ref& operator=(const value_ref& x) {
    if (this == &x) return *this;
    if (d_ && n_ && x.n_) assign_(yyjson_mut_val_mut_copy(d_, x.n_));
    return *this;
  }
  value_ref& operator=(std::initializer_list<value> il);
  // 容器与结构体直接"就地长"在本节点上：不造一份临时 value 再整棵 mut_copy 进来
  // （那条路等于把每个元素/字段写两遍）。见下方 struct 版。
  template <class T>
  value_ref& operator=(const std::vector<T>& a) {
    if (!d_ || !n_) return *this;
    clear();
    reset_arr_();
    for (const auto& x : a) push_back(x);
    return *this;
  }
  template <class K, class T>
  value_ref& operator=(const std::map<K, T>& m) {
    if (!d_ || !n_) return *this;
    clear();
    reset_obj_();
    for (const auto& kv : m) add(std::string_view(kv.first), kv.second);
    return *this;
  }
  // MJS_FIELDS 结构体：逐字段直接落节点（字段名是宏生成的字符串字面量，长度编译期可算）
  template <class T, std::enable_if_t<detail::has_fields<T>::value, int> = 0>
  value_ref& operator=(const T& x) {
    if (!d_ || !n_) return *this;
    clear();
    reset_obj_();
    x.mjs_visit([&](const char* name, const auto& ref) {
      yyjson_mut_val* kn = yyjson_mut_strncpy(d_, name, std::strlen(name));
      yyjson_mut_val* vn = detail::node_of(d_, ref);
      if (kn && vn) yyjson_mut_obj_insert(n_, kn, vn, yyjson_mut_obj_size(n_));
    });
    return *this;
  }

  // ---- 追加 / 插入 / 删除 ----
  // 追加返回刚落的那个节点：写侧四个动词（push_back / emplace_back / add / insert）
  // 里原本只有 push_back 返回 void，于是 push_back(x) 之后要再 v[v.size()-1] 查一次。
  value_ref push_back(const value& x);
  // 标量、字符串、结构体、容器：直接落一个节点。
  // 旧实现只收 const value&，于是 push_back(1) 要先造一份完整 value（含 mut_doc）
  // 再深拷进数组 —— 实测 31 ns/次，而内核直接建节点是 1.8 ns。
  template <class T, std::enable_if_t<!std::is_same_v<std::decay_t<T>, value>, int> = 0>
  value_ref push_back(const T& x) {
    if (!d_ || !to_arr_()) return {};
    return value_ref(d_, arr_add_val_(x));
  }
  // 在数组末尾长一个 null 并把它的句柄交出来：建"数组里的对象"不必再造临时 value
  //   v.emplace_back()["id"] = 1;
  value_ref emplace_back() {
    if (!d_ || !to_arr_()) return {};
    yyjson_mut_val* e = yyjson_mut_null(d_);
    if (!e || !yyjson_mut_arr_add_val(n_, e)) return {};
    return value_ref(d_, e);
  }
  // 追加一个键：不做存在性查重（内核 add_* 的语义）。调用方保证键不重复时用它，
  // 逐键建宽对象才是 O(1) 追加而不是 O(n) 查重（operator[] 仍是"有则改、无则插"）。
  template <class T>
  value_ref add(std::string_view key, const T& x) {
    if (!d_ || !to_obj_()) return {};
    // 键必须自己拷一份：内核的 yyjson_mut_obj_add_* 只把指针存进 key 节点
    // （"key 不被拷贝，调用方要保证它在文档生命周期内不被修改"），
    // 而这里的键可能是临时 std::string 的内容。
    yyjson_mut_val* kn = yyjson_mut_strncpy(d_, key.data() ? key.data() : "", key.size());
    yyjson_mut_val* vn = detail::node_of(d_, x);
    if (!kn || !vn || !yyjson_mut_obj_insert(n_, kn, vn, yyjson_mut_obj_size(n_))) return {};
    return value_ref(d_, vn);
  }
  // 在数组 index 处插入；index >= size 时等价于追加（内核 insert 的语义）
  template <class T>
  value_ref insert(size_t index, const T& x) {
    if (!d_ || !to_arr_()) return {};
    const size_t n = yyjson_mut_arr_size(n_);
    if (index > n) index = n;
    yyjson_mut_val* vn = detail::node_of(d_, x);
    if (!vn || !yyjson_mut_arr_insert(n_, vn, index)) return {};
    return value_ref(d_, vn);
  }
  bool erase(std::string_view key) {
    if (!n_ || !yyjson_mut_is_obj(n_)) return false;
    return yyjson_mut_obj_remove_keyn(n_, key.data() ? key.data() : "", key.size()) != nullptr;
  }
  bool erase(size_t index) {
    if (!n_ || !yyjson_mut_is_arr(n_)) return false;
    return yyjson_mut_arr_remove(n_, index) != nullptr;
  }
  // 清空容器内容；标量不动（"清空一个数"没有意义）
  void clear() {
    if (!n_) return;
    if (yyjson_mut_is_arr(n_)) yyjson_mut_arr_clear(n_);
    else if (yyjson_mut_is_obj(n_)) yyjson_mut_obj_clear(n_);
  }
  // RFC 7396 合并：对方是对象就递归合并，null 表示删除该键，其它类型整体替换
  void merge_patch(const value_ref& p);

  // 把另一对象的成员并入本对象（同名覆盖）；等价于对每个成员做一次 operator[]
  void update(const value_ref& o) {
    if (!o.is_object() || !n_) return;
    yyjson_mut_obj_iter it;
    yyjson_mut_obj_iter_init(o.n_, &it);
    while (yyjson_mut_val* k = yyjson_mut_obj_iter_next(&it)) {
      const std::string_view key(yyjson_mut_get_str(k), yyjson_mut_get_len(k));
      (*this)[key] = value_ref(o.d_, yyjson_mut_obj_iter_get_val(k));
    }
  }

  // ---- 物化：句柄 -> 独立可写值（深拷贝，原文档之后可以自由销毁）----
  value to_value() const;

  // ---- 序列化 ----
  std::string dump(int indent = -1) const {
    std::string out;
    dump_to(out, indent);
    return out;
  }
  // 零拷贝：结果指向本线程复用缓冲，下一次本线程 dump 后失效
  std::string_view dump_view(int indent = -1) const {
    if (!n_) return std::string_view("null");
    if (detail::kernel_indent(indent)) {
      const size_t n = detail::write_mut_grow(n_, indent);
      return n ? std::string_view(detail::tl_out(n), n) : std::string_view{};
    }
    std::string s;
    detail::outbuf o(s, 1024);
    detail::put_mval(o, n_, indent, 0);
    o.finish();
    return detail::to_tl(s);
  }
  // 零分配：直接写进调用方缓冲；cap >= 输出长度 + 1 即成功
  size_t dump_to(char* buf, size_t cap, int indent = -1) const {
    if (!n_ || !buf || !cap) return 0;
    if (detail::kernel_indent(indent)) return detail::write_mut_to_caller(buf, cap, n_, indent);
    const std::string s = dump(indent);
    if (s.size() + 1 > cap) return 0;
    std::memcpy(buf, s.data(), s.size());
    buf[s.size()] = '\0';
    return s.size();
  }
  void dump_to(std::string& out, int indent = -1) const {
    out.clear();
    if (!n_) { out.assign("null"); return; }
    if (detail::kernel_indent(indent)) {
      detail::dump_into_mut(out, n_, indent);
      return;
    }
    detail::outbuf o(out, 1024);
    detail::put_mval(o, n_, indent, 0);
    o.finish();
  }
  // 任意带 write(buf, n) 的 sink（std::ostream 及其派生、自定义缓冲）
  template <class Sink>
  void dump_to(Sink& sink, int indent = -1) const {
    const std::string_view s = dump_view(indent);
    sink.write(s.data(), s.size());
  }

  // ---- 遍历 ----
  // 范围类型定义在 value_ref 之外（迭代器要存一个 value_ref 槽才能返回引用，
  // 而类内此刻它还只是不完全类型）；这里只留别名，让 value 层能写返回类型。
  using items_t = detail::ref_items;
  using elements_t = detail::ref_elements;
  items_t items() const;
  elements_t elements() const;

  // 重新指向另一个节点（不是写内容）。遍历迭代器的"槽"要用它：
  // value_ref 的 operator= 是"把内容写进当前节点"，拿它换指向会把节点写坏。
  void rebind_(yyjson_mut_doc* d, yyjson_mut_val* n) {
    d_ = d;
    n_ = n;
  }

  // ---- 比较 ----
  // 和标量/字符串比：就地读节点，不造临时 value。没有这几个重载时，`r == 1` 会走
  // "隐式转成 value" 那条路 —— 每次比较新建一份 mut_doc + arena，实测 31.9 ns/次。
  // 数值口径与 value == value 一致：按 double 比，所以 1 == 1.0。
  template <class T, std::enable_if_t<detail::is_scalar_cmp<std::decay_t<T>>::value, int> = 0>
  bool operator==(const T& x) const {
    using U = std::decay_t<T>;
    if constexpr (std::is_same_v<U, std::nullptr_t>)
      return type() == kind::null;  // 只有真 null 为真；缺键/越界要问 valid()
    else if constexpr (std::is_same_v<U, bool>) return is_bool() && bl(false) == x;
    else if constexpr (std::is_arithmetic_v<U>) return is_number() && dbl(0.0) == static_cast<double>(x);
    else return is_string() && sv() == std::string_view(x);
  }
  template <class T, std::enable_if_t<detail::is_scalar_cmp<std::decay_t<T>>::value, int> = 0>
  bool operator!=(const T& x) const { return !(*this == x); }
  bool operator==(const value_ref& o) const {
    if (is_number() && o.is_number()) return dbl(0.0) == o.dbl(0.0);
    if (!n_ || !o.n_) return !n_ && !o.n_;   // 两个都没有节点才相等
    return yyjson_mut_equals(n_, o.n_);
  }
  bool operator!=(const value_ref& o) const { return !(*this == o); }
  bool operator==(const value& o) const;

 private:
  friend class value;
  friend struct detail::raw_access;
  friend struct detail::ref_items;
  friend struct detail::ref_elements;
  // 就地替换：新节点内容搬进当前节点地址，保留它在父容器链上的 next。
  void assign_(yyjson_mut_val* src) {
    if (!n_ || !src) return;
    yyjson_mut_val* nx = n_->next;
    *n_ = *src;
    n_->next = nx;
  }
  // null 占位 -> 空容器。不能用 set_obj/set_arr：tag 换了但 uni 里还留着上一个值的指针
  // （set_null 只写 tag），size 一旦非 0 就会把它当 key/元素链表的头去解引用。
  // 走 assign_ 整体重写，uni 由内核新建的空容器给出（ptr == nullptr）。
  bool to_obj_() {
    if (!n_) return false;
    if (yyjson_mut_is_obj(n_)) return true;
    if (!yyjson_mut_is_null(n_)) return false;
    assign_(yyjson_mut_obj(d_));
    return true;
  }
  bool to_arr_() {
    if (!n_) return false;
    if (yyjson_mut_is_arr(n_)) return true;
    if (!yyjson_mut_is_null(n_)) return false;
    assign_(yyjson_mut_arr(d_));
    return true;
  }
  // 标量与字符串走内核的"建节点 + 挂上去"单调用（add_int / add_strn …）。
  // 通用路径是 node_of(建节点) + arr_add_val(挂上去) 两次调用，热路径上就是多一次调用开销。
  // 返回刚落的节点。标量/字符串仍然走内核的"建节点 + 挂上去"单调用（add_int /
  // add_strcpy …），只有需要句柄时才回头取尾（内核数组是向量，O(1) 定位，
  // 实测不进噪声地板）：这样"追加但不要句柄"的老用法不变贵。
  template <class T>
  yyjson_mut_val* arr_add_val_(const T& x) {
    using U = std::decay_t<T>;
    if constexpr (std::is_same_v<U, bool>) {
      yyjson_mut_arr_add_bool(d_, n_, x);
    } else if constexpr (std::is_integral_v<U>) {
      if constexpr (std::is_signed_v<U>) yyjson_mut_arr_add_int(d_, n_, static_cast<int64_t>(x));
      else yyjson_mut_arr_add_uint(d_, n_, static_cast<uint64_t>(x));
    } else if constexpr (std::is_floating_point_v<U>) {
      yyjson_mut_arr_add_real(d_, n_, static_cast<double>(x));
    } else if constexpr (detail::is_cstr_v<U>) {
      yyjson_mut_arr_add_strcpy(d_, n_, detail::cstr_of(x));
    } else if constexpr (std::is_convertible_v<const U&, std::string_view>) {
      const std::string_view sv = x;
      yyjson_mut_val* node = yyjson_mut_strncpy(d_, sv.data() ? sv.data() : "", sv.size());
      yyjson_mut_arr_add_val(n_, node);
      return node;
    } else {
      yyjson_mut_val* node = detail::node_of(d_, x);
      yyjson_mut_arr_add_val(n_, node);
      return node;
    }
    return yyjson_mut_arr_get(n_, yyjson_mut_arr_size(n_) - 1);
  }
  // 无论原来是什么，变成空对象（合并语义用）
  void reset_obj_() {
    if (n_ && !yyjson_mut_is_obj(n_)) assign_(yyjson_mut_obj(d_));
  }
  void reset_arr_() {
    if (n_ && !yyjson_mut_is_arr(n_)) assign_(yyjson_mut_arr(d_));
  }
  value_ref ro_key_(std::string_view key) const {
    if (!n_ || !yyjson_mut_is_obj(n_)) return {};
    return value_ref(d_, yyjson_mut_obj_getn(n_, key.data() ? key.data() : "", key.size()));
  }
  value_ref ro_idx_(size_t i) const {
    if (!n_ || !yyjson_mut_is_arr(n_)) return {};
    return value_ref(d_, yyjson_mut_arr_get(n_, i));
  }
 private:
  // 四个内部标量助手：与 view::i64/u64/dbl/bl 逐条同口径、同名（原先这里是 i64_/u64_/dbl_，
  // 少一个 bl_，于是同一个动作在两个层里拼法不同）。它们不在公开面上 ——
  // 标量读取对外的唯一名字是 as<T>(def)，四个助手只是它的分支实现。
  int64_t i64(int64_t def) const {
    if (!n_) return def;
    if (yyjson_mut_is_sint(n_)) return yyjson_mut_get_sint(n_);
    if (yyjson_mut_is_uint(n_)) {
      const uint64_t u = yyjson_mut_get_uint(n_);
      return u <= static_cast<uint64_t>(INT64_MAX) ? static_cast<int64_t>(u) : def;
    }
    if (yyjson_mut_is_real(n_)) {
      const double r = yyjson_mut_get_real(n_);
      if (!(r >= -9223372036854775808.0 && r < 9223372036854775808.0)) return def;
      return static_cast<int64_t>(r);
    }
    // bool 不是整数：与 view 同口径，一律回 def（不做"true -> 1"的静默转换）
    return def;
  }
  uint64_t u64(uint64_t def) const {
    if (!n_) return def;
    if (yyjson_mut_is_uint(n_)) return yyjson_mut_get_uint(n_);
    if (yyjson_mut_is_sint(n_)) {
      const int64_t i = yyjson_mut_get_sint(n_);
      return i >= 0 ? static_cast<uint64_t>(i) : def;
    }
    if (yyjson_mut_is_real(n_)) {
      const double r = yyjson_mut_get_real(n_);
      if (!(r >= 0.0 && r < 18446744073709551616.0)) return def;
      return static_cast<uint64_t>(r);
    }
    return def;
  }
  double dbl(double def) const {
    if (!n_) return def;
    if (yyjson_mut_is_real(n_)) return yyjson_mut_get_real(n_);
    if (yyjson_mut_is_sint(n_)) return static_cast<double>(yyjson_mut_get_sint(n_));
    if (yyjson_mut_is_uint(n_)) return static_cast<double>(yyjson_mut_get_uint(n_));
    return def;
  }

  // 与 view::bl 逐字同义：只认 bool 节点，其它一律回 def。
  // 数字 -> bool 的隐式转换是"静默转换"，与本库 as<T> 的契约（给我这个 T，给不了就回 def）冲突。
  bool bl(bool def) const {
    if (!n_) return def;
    return yyjson_mut_is_bool(n_) ? yyjson_mut_get_bool(n_) : def;
  }

  yyjson_mut_doc* d_ = nullptr;
  yyjson_mut_val* n_ = nullptr;
};

// ============================================================================
//  可写值：value（独占一份 yyjson_mut_doc）
// ============================================================================
// 与 doc/view 的分工没变：doc 是只读整篇（零拷贝）、view 是只读子节点（借用）、
// value 是自己持有、能改的那一份。
// 只是"能改的那一份"内部不再有第二套树：它就是 yyjson 的可变文档（arena 分配），
// 改一个节点、写一次序列化都走内核的同一套代码。
class value {
 private:
  friend class value_ref;
  friend class view;   // view::to_value 直接接管内核分配好的可变文档
  friend struct detail::raw_access;

  explicit value(yyjson_mut_doc* d) : d_(d) {}

 public:
  // ---- 构造 / 拷贝 / 移动 ----
  value() = default;
  ~value() { yyjson_mut_doc_free(d_); }
  // 拷贝 = 深拷贝整棵树（值语义不变：a = b 之后两者互不影响）
  value(const value& o) : d_(o.d_ ? yyjson_mut_doc_mut_copy(o.d_, nullptr) : nullptr) {}
  value(value&& o) noexcept : d_(o.d_) { o.d_ = nullptr; }
  value& operator=(const value& o) {
    if (this == &o) return *this;
    yyjson_mut_doc* nd = o.d_ ? yyjson_mut_doc_mut_copy(o.d_, nullptr) : nullptr;
    yyjson_mut_doc_free(d_);
    d_ = nd;
    return *this;
  }
  value& operator=(value&& o) noexcept {
    if (this != &o) {
      yyjson_mut_doc_free(d_);
      d_ = o.d_;
      o.d_ = nullptr;
    }
    return *this;
  }

  // 显式 null：物化一个真正的 null 节点。`value v;` 仍然是惰性（未物化）= kind::invalid，
  // 这样"还没有值"和"值是 null"在四种句柄上是同一个答案，不再靠 value_ref 猜。
  value(std::nullptr_t) {
    yyjson_mut_doc* d = new_doc_();
    yyjson_mut_doc_set_root(d, yyjson_mut_null(d));
  }
  value(bool b) {
    yyjson_mut_doc* d = new_doc_();
    set_node_(yyjson_mut_bool(d, b));
  }
  value(const char* s) { set_str_(std::string_view(s ? s : "")); }
  value(const std::string& s) { set_str_(s); }
  value(std::string&& s) { set_str_(s); }
  value(std::string_view s) { set_str_(s); }
  value(double x) {
    yyjson_mut_doc* d = new_doc_();
    set_node_(yyjson_mut_real(d, x));
  }
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool>, int> = 0>
  value(I x) {
    yyjson_mut_doc* d = new_doc_();
    if constexpr (std::is_signed_v<I>) set_node_(yyjson_mut_sint(d, static_cast<int64_t>(x)));
    else set_node_(yyjson_mut_uint(d, static_cast<uint64_t>(x)));
  }
  // 单一 initializer_list 构造 + 运行期定型（同 nlohmann 的 type_deduction）：
  // 每个元素都是 [字符串, 值] 二元组 → 建对象，否则建数组；空表 → null。
  value(std::initializer_list<value> il) {
    if (il.size() == 0) return;
    bool obj = true;
    for (const auto& e : il) {
      if (!e.is_array() || e.size() != 2 || !e[0].is_string()) { obj = false; break; }
    }
    yyjson_mut_doc* d = new_doc_();
    if (obj) {
      yyjson_mut_val* o = yyjson_mut_obj(d);
      yyjson_mut_doc_set_root(d, o);
      for (const auto& e : il) {
        const std::string_view k = e[0].sv();
        yyjson_mut_val* kn = yyjson_mut_strncpy(d, k.data(), k.size());
        yyjson_mut_val* vn = clone_ref_(d, e[1]);
        if (kn && vn) yyjson_mut_obj_insert(o, kn, vn, yyjson_mut_obj_size(o));
      }
    } else {
      yyjson_mut_val* a = yyjson_mut_arr(d);
      yyjson_mut_doc_set_root(d, a);
      for (const auto& e : il) yyjson_mut_arr_add_val(a, clone_into_(d, e));
    }
  }
  template <class T>
  value(const std::vector<T>& a) {
    yyjson_mut_doc* d = new_doc_();
    yyjson_mut_val* r = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, r);
    for (const auto& x : a) yyjson_mut_arr_add_val(r, node_of_(d, x));
  }
  template <class K, class T>
  value(const std::map<K, T>& m) {
    yyjson_mut_doc* d = new_doc_();
    yyjson_mut_val* r = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, r);
    for (const auto& kv : m) {
      const std::string_view k = kv.first;
      yyjson_mut_val* kn = yyjson_mut_strncpy(d, k.data() ? k.data() : "", k.size());
      yyjson_mut_val* vn = node_of_(d, kv.second);
      if (kn && vn) yyjson_mut_obj_insert(r, kn, vn, yyjson_mut_obj_size(r));
    }
  }

  // 带 MJS_FIELDS 的结构体：直接按字段建对象，字段值走同一套 node_of
  template <class T, std::enable_if_t<detail::has_fields<T>::value, int> = 0>
  value(const T& x) {
    yyjson_mut_doc* d = new_doc_();
    if (yyjson_mut_val* r = detail::node_of(d, x)) yyjson_mut_doc_set_root(d, r);
  }
  template <class T, std::enable_if_t<detail::has_fields<T>::value, int> = 0>
  value& operator=(const T& x) {
    value t(x);
    *this = std::move(t);
    return *this;
  }

  // ---- 类型判定（转发给句柄，保证三层逐条一致）----
  // 这个 value 手里有没有一份文档：解析失败（工厂交回默认构造）时为 false。
  // 合法 JSON "null" 是 true —— 它有一份文档，只是根节点是 null。与 doc/view/value_ref 同名同义。
  bool valid() const { return d_ != nullptr; }
  // 与 doc/view/value_ref 一致：四层都能写 `if (x)`。显式，不会偷偷转成整数。
  explicit operator bool() const { return d_ != nullptr; }
  kind type() const { return value_ref(d_, root_()).type(); }
  bool is_null() const { return type() == kind::null; }
  bool is_bool() const { return type() == kind::boolean; }
  bool is_int() const { return type() == kind::integer; }
  bool is_uint() const { return type() == kind::uinteger; }
  bool is_double() const { return type() == kind::real; }
  bool is_number() const { return value_ref(d_, root_()).is_number(); }
  bool is_string() const { return type() == kind::string; }
  bool is_array() const { return type() == kind::array; }
  bool is_object() const { return type() == kind::object; }
  bool is_structured() const { return is_array() || is_object(); }
  size_t size() const { return read_().size(); }
  bool empty() const { return size() == 0; }

  // ---- 读写访问：返回句柄，写入就地改节点 ----
  value_ref operator[](std::string_view key) { return write_()[key]; }
  value_ref operator[](size_t i) { return write_()[i]; }
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool> && !std::is_same_v<I, size_t>, int> = 0>
  value_ref operator[](I i) { return (*this)[size_t(i)]; }
  const value_ref operator[](std::string_view key) const { const value_ref r = read_(); return r[key]; }
  const value_ref operator[](size_t i) const { const value_ref r = read_(); return r[i]; }
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool> && !std::is_same_v<I, size_t>, int> = 0>
  const value_ref operator[](I i) const { return (*this)[size_t(i)]; }

  bool contains(std::string_view key) const { const value_ref r = read_(); return r.contains(key); }
  value_ref find(std::string_view key) const { const value_ref r = read_(); return r[key]; }
  value_ref find_path(std::string_view p) const { const value_ref r = read_(); return r.find_path(p); }
  value_ref find_path(const path& p) const { const value_ref r = read_(); return r.find_path(p); }
  value_ref get(std::string_view key, err& ec) const { const value_ref r = read_(); return r.get(key, ec); }
  value_ref get_path(std::string_view p, err& ec) const { const value_ref r = read_(); return r.get_path(p, ec); }
  value_ref get_path(const path& p, err& ec) const { const value_ref r = read_(); return r.get_path(p, ec); }

  // ---- 工厂 ----
  static value empty_array() {
    value x;
    yyjson_mut_doc* d = x.new_doc_();
    yyjson_mut_doc_set_root(d, yyjson_mut_arr(d));
    return x;
  }
  static value empty_object() {
    value x;
    yyjson_mut_doc* d = x.new_doc_();
    yyjson_mut_doc_set_root(d, yyjson_mut_obj(d));
    return x;
  }

  // ---- 修改 ----
  value_ref push_back(const value& x) { return write_().push_back(x); }
  template <class T, std::enable_if_t<!std::is_same_v<std::decay_t<T>, value>, int> = 0>
  value_ref push_back(const T& x) { return write_().push_back(x); }
  value_ref emplace_back() { return write_().emplace_back(); }
  template <class T>
  value_ref add(std::string_view key, const T& x) { return write_().add(key, x); }
  template <class T>
  value_ref insert(size_t index, const T& x) { return write_().insert(index, x); }
  bool erase(std::string_view key) { return read_().erase(key); }
  bool erase(size_t index) { return read_().erase(index); }
  void clear() { write_().clear(); }
  // RFC 7396 合并（PATCH 语义）：对象递归合并、null 删键、其它类型整体替换
  void merge_patch(const value& o) { write_().merge_patch(o.read_()); }
  // 把另一对象的成员并入本对象（同名覆盖）
  void update(const value& o) {
    write_().update(o.read_());
  }

  // ---- 取值 ----
  std::string_view sv(std::string_view def = {}) const { return read_().sv(def); }
  template <class T>
  T as(T def = T{}) const { return read_().template as<T>(def); }

  // value 自己就是那棵树，to_value 返回自身（动词在三个类型上同名）
  const value& to_value() const& { return *this; }
  // 右值形态：std::move(v).to_value() 是移动，不是深拷贝（view::to_value 返回的就是值）
  value to_value() && { return std::move(*this); }

  // ---- 比较 ----
  // 标量比较同理：`v == 1` 不再为比较新造一份 mut_doc。
  template <class T, std::enable_if_t<detail::is_scalar_cmp<std::decay_t<T>>::value, int> = 0>
  bool operator==(const T& x) const {
    using U = std::decay_t<T>;
    if constexpr (std::is_same_v<U, std::nullptr_t>)
      return type() == kind::null;  // 只有真 null 为真；缺键/越界要问 valid()
    else if constexpr (std::is_same_v<U, bool>) return is_bool() && read_().as<bool>() == x;
    else if constexpr (std::is_arithmetic_v<U>) return is_number() && read_().as<double>() == static_cast<double>(x);
    else return is_string() && sv() == std::string_view(x);
  }
  template <class T, std::enable_if_t<detail::is_scalar_cmp<std::decay_t<T>>::value, int> = 0>
  bool operator!=(const T& x) const { return !(*this == x); }
  bool operator==(const value& o) const {
    if (is_number() && o.is_number())
      return read_().as<double>() == o.read_().as<double>();   // 1 == 1.0
    const yyjson_mut_val* a = root_();
    const yyjson_mut_val* b = o.root_();
    if (!a || !b) return !a && !b;          // 两个都没有节点才相等
    return yyjson_mut_equals(a, b);
  }
  bool operator!=(const value& o) const { return !(*this == o); }
  bool operator==(const value_ref& o) const { return o == *this; }

  // ---- 序列化 ----
  std::string dump(int indent = -1) const {
    std::string out;
    dump_to(out, indent);
    return out;
  }
  size_t dump_to(char* buf, size_t cap, int indent = -1) const {
    return read_().dump_to(buf, cap, indent);
  }
  void dump_to(std::string& out, int indent = -1) const { read_().dump_to(out, indent); }
  // 零拷贝：指向本线程复用缓冲，下一次本线程 dump 后失效
  std::string_view dump_view(int indent = -1) const { return read_().dump_view(indent); }
  template <class Sink>
  void dump_to(Sink& sink, int indent = -1) const { read_().dump_to(sink, indent); }

  // ---- 解析 ----
  // 与 doc 同一套形状：第二位置只接受 parse_opts（单个开关用 mjs::comments_on()）。
  // policy 在这里没有意义 —— value 的树本来就是自己 arena 里的可变副本，没有"源文本"可言
  // （source() 也不存在），只取 cs；形状一致是为了让读侧/写侧的调用点长得一样。
  static value parse(std::string_view s) { return parse_with_(s, comments::reject); }
  static value parse(std::string_view s, const parse_opts& o) { return parse_with_(s, o.cs); }
  static value parse(std::string_view s, err& ec) { return parse_with_(s, ec, comments::reject); }
  static value parse(std::string_view s, err& ec, const parse_opts& o) { return parse_with_(s, ec, o.cs); }
  // 解析失败时把出错字节偏移写进 bad_pos（成功时置 0）
  static value parse(std::string_view s, err& ec, size_t& bad_pos) {
    return parse_with_(s, ec, bad_pos, comments::reject);
  }
  static value parse(std::string_view s, err& ec, size_t& bad_pos, const parse_opts& o) {
    return parse_with_(s, ec, bad_pos, o.cs);
  }
  // 任意流式输入（std::istream 及其派生、自定义带 read/gcount 的流）：
  // 读满整段再交给同一个解析入口，所以行为与 parse(string_view) 完全一致
  template <class Stream, class = decltype(std::declval<Stream&>().gcount())>
  static value parse(Stream& is) {
    std::string buf;
    char chunk[4096];
    while (is.read(chunk, sizeof chunk) || is.gcount() > 0) {
      buf.append(chunk, static_cast<size_t>(is.gcount()));
      if (!is) break;
    }
    return parse(std::string_view(buf));
  }

  bool reload(std::string_view s) { return parse_impl(s, *this, comments::reject); }
  bool reload(std::string_view s, const parse_opts& o) { return parse_impl(s, *this, o.cs); }
  bool reload(std::string_view s, err& ec) { return reload_with_(s, ec, comments::reject); }
  bool reload(std::string_view s, err& ec, const parse_opts& o) { return reload_with_(s, ec, o.cs); }
  bool reload(std::string_view s, err& ec, size_t& bad_pos) {
    return reload_with_(s, ec, bad_pos, comments::reject);
  }
  bool reload(std::string_view s, err& ec, size_t& bad_pos, const parse_opts& o) {
    return reload_with_(s, ec, bad_pos, o.cs);
  }

  // ---- 遍历（与 value_ref 共用同一套范围类型）----
  value_ref::items_t items() const;
  value_ref::elements_t elements() const;

 private:
  static bool parse_impl(std::string_view s, value& out, comments c, yyjson_read_err* re = nullptr);

  static value parse_with_(std::string_view s, comments c) {
    value t;
    if (!parse_impl(s, t, c)) return value();
    return t;
  }
  static value parse_with_(std::string_view s, err& ec, comments c) {
    value t;
    if (!parse_impl(s, t, c)) { ec = err::bad_syntax; return value(); }
    ec = err::ok;
    return t;
  }
  static value parse_with_(std::string_view s, err& ec, size_t& bad_pos, comments c) {
    value t;
    yyjson_read_err re{};
    if (!parse_impl(s, t, c, &re)) { ec = err::bad_syntax; bad_pos = re.pos; return value(); }
    ec = err::ok;
    bad_pos = 0;
    return t;
  }
  bool reload_with_(std::string_view s, err& ec, comments c) {
    const bool r = parse_impl(s, *this, c);
    ec = r ? err::ok : err::bad_syntax;
    return r;
  }
  bool reload_with_(std::string_view s, err& ec, size_t& bad_pos, comments c) {
    yyjson_read_err re{};
    const bool r = parse_impl(s, *this, c, &re);
    ec = r ? err::ok : err::bad_syntax;
    bad_pos = r ? 0 : re.pos;
    return r;
  }

  yyjson_mut_doc* new_doc_() {
    if (!d_) d_ = yyjson_mut_doc_new(nullptr);
    return d_;
  }
  void set_node_(yyjson_mut_val* n) {
    if (n && d_) yyjson_mut_doc_set_root(d_, n);
  }
  void set_str_(std::string_view s) {
    yyjson_mut_doc* d = new_doc_();
    if (yyjson_mut_val* n = yyjson_mut_strncpy(d, s.data() ? s.data() : "", s.size())) set_node_(n);
  }
  yyjson_mut_val* root_() const { return d_ ? yyjson_mut_doc_get_root(d_) : nullptr; }
  // 只读句柄（const 访问不走插入占位那条路）
  value_ref read_() const { return value_ref(d_, root_()); }
  // 写路径：null 值先长成一个 null 根，再由下标决定变成对象还是数组
  value_ref write_() {
    if (!d_) {
      yyjson_mut_doc* d = new_doc_();
      yyjson_mut_doc_set_root(d, yyjson_mut_null(d));
    }
    return value_ref(d_, root_());
  }

  // 把一个 value 的子树拷进 d（null 的 value 拷成 null 节点）
  static yyjson_mut_val* clone_into_(yyjson_mut_doc* d, const value& x) {
    return x.d_ ? yyjson_mut_val_mut_copy(d, x.root_()) : yyjson_mut_null(d);
  }
  static yyjson_mut_val* clone_ref_(yyjson_mut_doc* d, const value_ref& r) {
    return r.n_ ? yyjson_mut_val_mut_copy(d, r.n_) : yyjson_mut_null(d);
  }
  // 造节点统一走 detail::node_of（标量直落、结构体逐字段、其它整体构造再深拷）
  template <class T>
  static yyjson_mut_val* node_of_(yyjson_mut_doc* d, const T& x) {
    return detail::node_of(d, x);
  }

  yyjson_mut_doc* d_ = nullptr;
};

namespace detail {
// 可写数组遍历：operator* 返回 value_ref 引用，for (auto& e : ...) 里能直接写
//   for (auto& e : v.elements()) e = 0;
struct ref_elements {
  yyjson_mut_doc* d = nullptr;
  yyjson_mut_val* a = nullptr;
  struct it {
    yyjson_mut_doc* d = nullptr;
    yyjson_mut_val* p = nullptr;
    yyjson_mut_arr_iter iter{};
    mutable value_ref held{};
    value_ref& operator*() {
      held.rebind_(d, p);
      return held;
    }
    const value_ref& operator*() const {
      held.rebind_(d, p);
      return held;
    }
    it& operator++() {
      p = yyjson_mut_arr_iter_next(&iter);
      return *this;
    }
    bool operator!=(const it& o) const { return p != o.p; }
  };
  it begin() { return first_(); }
  it begin() const { return first_(); }
  it first_() const {
    it i;
    i.d = d;
    if (!a || !yyjson_mut_arr_iter_init(a, &i.iter)) return i;
    i.p = yyjson_mut_arr_iter_next(&i.iter);
    return i;
  }
  it end() const { return it{}; }
  size_t size() const { return a ? yyjson_mut_arr_size(a) : 0; }
  bool empty() const { return size() == 0; }
};

// 可写对象遍历：for (auto& [k, v] : o.items()) v = 1; 与 nlohmann 的写法一致
struct ref_items {
  yyjson_mut_doc* d = nullptr;
  yyjson_mut_val* o = nullptr;
  struct it {
    yyjson_mut_doc* d = nullptr;
    yyjson_mut_val* k = nullptr;
    yyjson_mut_obj_iter iter{};
    // 键是 string_view，值是一个句柄；held 只改指向，不写任何节点内容
    mutable std::pair<std::string_view, value_ref> held{};
    void refresh_() const {
      held.first = std::string_view(yyjson_mut_get_str(k), yyjson_mut_get_len(k));
      held.second.rebind_(d, yyjson_mut_obj_iter_get_val(k));
    }
    std::pair<std::string_view, value_ref>& operator*() {
      refresh_();
      return held;
    }
    const std::pair<std::string_view, value_ref>& operator*() const {
      refresh_();
      return held;
    }
    it& operator++() {
      k = yyjson_mut_obj_iter_next(&iter);
      return *this;
    }
    bool operator!=(const it& o) const { return k != o.k; }
  };
  it begin() { return first_(); }
  it begin() const { return first_(); }
  it first_() const {
    it i;
    i.d = d;
    if (!o || !yyjson_mut_obj_iter_init(o, &i.iter)) return i;
    i.k = yyjson_mut_obj_iter_next(&i.iter);
    return i;
  }
  it end() const { return it{}; }
  size_t size() const { return o ? yyjson_mut_obj_size(o) : 0; }
  bool empty() const { return size() == 0; }
};
}  // namespace detail

inline value_ref::items_t value::items() const {
  const value_ref r = read_();
  return r.items();
}
inline value_ref::elements_t value::elements() const {
  const value_ref r = read_();
  return r.elements();
}

inline value_ref::items_t value_ref::items() const {
  items_t r;
  r.d = d_;
  r.o = is_object() ? n_ : nullptr;
  return r;
}
inline value_ref::elements_t value_ref::elements() const {
  elements_t r;
  r.d = d_;
  r.a = is_array() ? n_ : nullptr;
  return r;
}

// ---- 随机访问索引 mjs::index(arr) ----
// 数组下标在内核里不是常数时间：只读数组只有「元素全是标量」时才是 first + idx，出现
// 一个容器就退化成沿节点链走到第 i 个；可变数组无条件走链（yyjson_mut_arr_get）。
// 同一个数组要反复按下标取，就先摊平成一份 vector：
//   只读 1 000 个对象：建表 6.6 µs，之后每次 3.6 ns（直接取 761 ns，9 次回本）；
//   可变 1 000 个整数：建表 107 µs，之后每次 7.2 ns（直接取 526 ns，207 次回本）。
// 建出来的是普通 vector，失效边界与别处的句柄完全一样：某个节点被 erase、或文档被
// reload 之后，对应的那一项悬垂；追加不会让它失效（节点在 arena 里单独分配，不搬家）。
// 不是数组时返回空 vector，与 elements() 对非数组给空范围一致。
inline std::vector<view> index(view arr) {
  std::vector<view> out;
  if (!arr.is_array()) return out;
  out.reserve(arr.size());
  for (view e : arr.elements()) out.push_back(e);
  return out;
}

inline std::vector<value_ref> index(value_ref arr) {
  std::vector<value_ref> out;
  if (!arr.is_array()) return out;
  out.reserve(arr.size());
  for (value_ref e : arr.elements()) out.push_back(e);
  return out;
}

// value 这一档收紧成模板：value 能从 int / 字符串隐式构造，写 index(const value&) 就会
// 让 mjs::index("abc") 静默编过（建一个 value，再返回空 vector）。这里只收真正的 value。
template <class V, std::enable_if_t<std::is_same_v<std::decay_t<V>, value>, int> = 0>
inline std::vector<value_ref> index(V&& arr) {
  const value& v = arr;
  std::vector<value_ref> out;
  if (!v.is_array()) return out;
  out.reserve(v.size());
  for (value_ref e : v.elements()) out.push_back(e);
  return out;
}
// RFC 7396 合并：对方是对象就逐个键递归合并，null 表示删除该键，其它类型整体替换。
inline void value_ref::merge_patch(const value_ref& p) {
  if (!p.is_object()) {
    if (p.valid()) *this = p;
    return;
  }
  if (!n_) return;
  reset_obj_();
  yyjson_mut_obj_iter it;
  yyjson_mut_obj_iter_init(p.n_, &it);
  while (yyjson_mut_val* k = yyjson_mut_obj_iter_next(&it)) {
    const std::string_view key(yyjson_mut_get_str(k), yyjson_mut_get_len(k));
    const value_ref pv(p.d_, yyjson_mut_obj_iter_get_val(k));
    if (pv.is_null()) {   // 删除该键（不存在就不用建）
      erase(key);
      continue;
    }
    value_ref slot = (*this)[key];
    if (!slot.valid()) continue;
    if (pv.is_object()) {
      slot.reset_obj_();
      slot.merge_patch(pv);
    } else {
      slot = pv;
    }
  }
}

// ---- value_ref 中需要 value 完整定义的部分 ----
inline value_ref& value_ref::operator=(const value& x) {
  if (!d_ || !n_) return *this;
  assign_(value::clone_into_(d_, x));
  return *this;
}
inline value_ref& value_ref::operator=(std::initializer_list<value> il) {
  if (!d_ || !n_) return *this;
  const value tmp(il);
  assign_(yyjson_mut_val_mut_copy(d_, tmp.root_()));
  return *this;
}
inline value_ref value_ref::push_back(const value& x) {
  if (!d_ || !n_) return {};
  if (yyjson_mut_is_null(n_)) assign_(yyjson_mut_arr(d_));
  if (!yyjson_mut_is_arr(n_)) return {};
  yyjson_mut_val* node = value::clone_into_(d_, x);
  yyjson_mut_arr_add_val(n_, node);
  return value_ref(d_, node);
}
inline value value_ref::to_value() const {
  if (!n_) return value();
  yyjson_mut_doc* d = yyjson_mut_doc_new(nullptr);
  if (!d) return value();
  yyjson_mut_val* r = yyjson_mut_val_mut_copy(d, n_);
  if (!r) {
    yyjson_mut_doc_free(d);
    return value();
  }
  yyjson_mut_doc_set_root(d, r);
  return value(d);
}
inline bool value_ref::operator==(const value& o) const {
  if (o.is_number() && is_number()) return dbl(0.0) == o.read_().as<double>();
  if (!n_) return !o.valid();
  const yyjson_mut_val* b = o.root_();
  if (!b) return false;
  return yyjson_mut_equals(n_, b);
}

// ============================================================================
//  视图 -> 可写值：只读查询用 doc（零拷贝、零损耗），确需修改时才付这一次转换
// ============================================================================
// 内核自带只读→可变深拷贝（yyjson_doc_mut_copy / yyjson_mut_val_mut_copy），
// 一次递归搬完整棵 arena，不重解析、也不走本库的节点逐个构造。
inline value view::to_value() const {
  if (!v_) return value();
  yyjson_mut_doc* d = yyjson_mut_doc_new(nullptr);
  if (!d) return value();
  yyjson_mut_val* r = detail::mut_from_val(d, v_);
  if (!r) {
    yyjson_mut_doc_free(d);
    return value();
  }
  yyjson_mut_doc_set_root(d, r);
  return value(d);
}

inline value doc::to_value() const { return root().to_value(); }

inline bool value::parse_impl(std::string_view s, value& out, comments c, yyjson_read_err* re) {
  // 与 doc 侧同一套入口：BOM 先跳过（内核默认拒绝 BOM），注释只在显式允许时放行。
  // 解析交给内核，再把只读树一次性拷成可变树（yyjson_doc_mut_copy：不重解析、
  // 不经过 view 包装层、一次 arena 批量分配）。
  const char* p = s.data();
  size_t n = s.size();
  skip_bom(p, n);
  const yyjson_read_flag flg = c == comments::allow ? YYJSON_READ_ALLOW_COMMENTS : 0;
  yyjson_doc* d = yyjson_read_opts(const_cast<char*>(p), n, flg, nullptr, re);
  if (!d) return false;
  yyjson_mut_doc* m = yyjson_doc_mut_copy(d, nullptr);
  yyjson_doc_free(d);
  if (!m) return false;
  out = value(m);   // 接管：旧内容随旧 doc 一起释放
  return true;
}
// ============================================================================
//  内核后门：唯一允许内核指针离开本库的地方
// ============================================================================
// 公开面上没有任何 yyjson 类型。要自己写零拷贝热扫描（比如只从一份大文档里抽几个
// 字段）时，用 detail::raw() 拿到底层节点，再调内核 API 自己递归：
//   const yyjson_val* n = mjs::detail::raw(d["items"]);
// 这条通道不属于稳定接口：换内核版本时它会跟着变，所以它不挂在 view/value 上。
namespace detail {
struct raw_access {
  static yyjson_val* get(view v) { return v.v_; }
  static yyjson_mut_val* get(value_ref r) { return r.n_; }
  static yyjson_mut_val* get(const value& v) { return v.root_(); }
  static yyjson_mut_doc* doc_of(const value& v) { return v.d_; }
};
inline yyjson_val* raw(view v) { return raw_access::get(v); }
inline yyjson_mut_val* raw(value_ref r) { return raw_access::get(r); }

// 造一个节点：标量 / 字符串直接落池；结构体逐字段落节点；其它类型先整体构造一份
// value 再深拷。push_back / add / insert / 结构体构造共用这一份实现。
template <class T>
inline yyjson_mut_val* node_of(yyjson_mut_doc* d, const T& x) {
  using U = std::decay_t<T>;
  if constexpr (std::is_same_v<U, bool>) {
    return yyjson_mut_bool(d, x);
  } else if constexpr (std::is_integral_v<U>) {
    if constexpr (std::is_signed_v<U>) return yyjson_mut_sint(d, static_cast<int64_t>(x));
    else return yyjson_mut_uint(d, static_cast<uint64_t>(x));
  } else if constexpr (std::is_floating_point_v<U>) {
    return yyjson_mut_real(d, static_cast<double>(x));
  } else if constexpr (std::is_convertible_v<const U&, std::string_view>) {
    const std::string_view sv = x;
    return yyjson_mut_strncpy(d, sv.data() ? sv.data() : "", sv.size());
  } else if constexpr (std::is_same_v<U, value>) {
    yyjson_mut_val* n = raw_access::get(x);
    return n ? yyjson_mut_val_mut_copy(d, n) : yyjson_mut_null(d);
  } else if constexpr (std::is_same_v<U, value_ref>) {
    yyjson_mut_val* n = raw_access::get(x);
    return n ? yyjson_mut_val_mut_copy(d, n) : yyjson_mut_null(d);
  } else if constexpr (has_fields<U>::value) {
    yyjson_mut_val* o = yyjson_mut_obj(d);
    if (!o) return nullptr;
    x.mjs_visit([&](const char* name, const auto& ref) {
      yyjson_mut_val* kn = yyjson_mut_strncpy(d, name, std::strlen(name));
      yyjson_mut_val* vn = node_of(d, ref);
      if (kn && vn) yyjson_mut_obj_insert(o, kn, vn, yyjson_mut_obj_size(o));
    });
    return o;
  } else {
    const value t(x);
    yyjson_mut_val* n = raw_access::get(t);
    return n ? yyjson_mut_val_mut_copy(d, n) : yyjson_mut_null(d);
  }
}
}  // namespace detail

}  // namespace mjs

#endif  // MINIJSON_H
