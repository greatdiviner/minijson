// minijson.h —— 单头 JSON 库
//
// 两层能力，一个头文件：
//   1) 只读视图 doc/view/path —— 解析与遍历全部交给内置的 simdjson 内核，
//      本层只做接口转换：所有转发 inline、无虚函数、不抛异常、不额外构造
//      std::string，输入缓冲只拷贝一次并由 doc 持有，因此与裸 simdjson 等价。
//   2) 可写值 jv —— 内置可变 JSON 树，构造、修改、序列化、流式 IO。
//      只在需要改动时才把视图转成 jv（to_value()），读多写少时不必付费。
//
// 语义分工（这是本库与「单一值语义库」最大的不同）：
//   view 是视图：字符串是 string_view 指进 doc 的缓冲，零拷贝，但 doc 必须活得比
//   view 长。要自持、可改写的值请用 jv。两者用 to_value() 显式连接，不隐式互转。
//
// 相对 nlohmann/json 更宽松的地方：
//   - 读不存在的键返回无效视图，读它得到默认值：不抛、不创建 null、不污染数据；
//   - 需要区分「缺失」与「null」时用 contains() / opt()；
//   - 路径 a.b[2].c 可编译成 path 复用，重复查询不再切分。
//
// 依赖 third_party/simdjson（Apache-2.0）。simdjson.cpp 必须与本头一起编译。
#ifndef MINIJSON_H
#define MINIJSON_H

#define MINIJSON_VERSION_MAJOR 2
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
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <istream>
#include <iterator>
#include <map>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(__SSE2__)
#include <immintrin.h>
#endif

#include "simdjson.h"

namespace mjs {

// ============================================================================
//  错误码
// ============================================================================
enum class err : uint8_t { ok = 0, no_such_key, no_such_index, wrong_type, bad_path, parse };

inline const char* err_name(err e) {
  switch (e) {
    case err::ok: return "ok";
    case err::no_such_key: return "no_such_key";
    case err::no_such_index: return "no_such_index";
    case err::wrong_type: return "wrong_type";
    case err::bad_path: return "bad_path";
    case err::parse: return "parse";
  }
  return "?";
}

class view;
class doc;
class jv;

// ============================================================================
//  序列化：字符串转义（批量拷贝不需转义的整段，只对真正要转义的字节做单字节处理）
// ============================================================================
inline void dump_string(std::string& o, std::string_view s) {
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
      j += static_cast<size_t>(__builtin_ctz(static_cast<unsigned>(_mm256_movemask_epi8(hit))));
      goto found;
    }
#endif
#if defined(__SSE2__)
    while (len - j >= 16) {
      const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + j));
      const __m128i low = _mm_cmpeq_epi8(_mm_subs_epu8(v, v_lim), _mm_setzero_si128());
      const __m128i hit = _mm_or_si128(low, _mm_or_si128(_mm_cmpeq_epi8(v, v_q), _mm_cmpeq_epi8(v, v_b)));
      if (!_mm_movemask_epi8(hit)) { j += 16; continue; }
      j += static_cast<size_t>(__builtin_ctz(static_cast<unsigned>(_mm_movemask_epi8(hit))));
      goto found;
    }
#endif
    while (j < len) {
      const unsigned char u = static_cast<unsigned char>(p[j]);
      if (u < 0x20 || u == '"' || u == '\\') break;
      ++j;
    }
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
    std::memcpy(p_, d, n);
    p_ += n;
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

inline const char* hex_digits() {
  static const char t[] = "0123456789abcdef";
  return t;
}

inline void put_string(outbuf& o, std::string_view s) {
  const char* p = s.data();
  const size_t len = s.size();
  o.put('"');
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
      j += static_cast<size_t>(__builtin_ctz(static_cast<unsigned>(_mm256_movemask_epi8(hit))));
      goto found;
    }
#endif
#if defined(__SSE2__)
    while (len - j >= 16) {
      const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + j));
      const __m128i low = _mm_cmpeq_epi8(_mm_subs_epu8(v, v_lim), _mm_setzero_si128());
      const __m128i hit = _mm_or_si128(low, _mm_or_si128(_mm_cmpeq_epi8(v, v_q), _mm_cmpeq_epi8(v, v_b)));
      if (!_mm_movemask_epi8(hit)) { j += 16; continue; }
      j += static_cast<size_t>(__builtin_ctz(static_cast<unsigned>(_mm_movemask_epi8(hit))));
      goto found;
    }
#endif
    while (j < len) {
      const unsigned char u = static_cast<unsigned char>(p[j]);
      if (u < 0x20 || u == '"' || u == '\\') break;
      ++j;
    }
  found:
    if (j > k) o.put(p + k, j - k);
    if (j >= len) break;
    {
      const unsigned char u = static_cast<unsigned char>(p[j]);
      if (u == '"') o.put("\\\"", 2);
      else if (u == '\\') o.put("\\\\", 2);
      else if (u == '\n') o.put("\\n", 2);
      else if (u == '\t') o.put("\\t", 2);
      else if (u == '\r') o.put("\\r", 2);
      else if (u == '\b') o.put("\\b", 2);
      else if (u == '\f') o.put("\\f", 2);
      else {
        const char* hx = hex_digits();
        const char e[6] = {'\\', 'u', '0', '0', hx[u >> 4], hx[u & 0xF]};
        o.put(e, 6);
      }
    }
    k = j + 1;
  }
  o.put('"');
}

inline void put_double(outbuf& o, double v) {
  char tmp[32];
  const auto r = std::to_chars(tmp, tmp + sizeof tmp, v);
  size_t n = static_cast<size_t>(r.ptr - tmp);
  bool typed = false;
  for (size_t i = 0; i < n; ++i) {
    const char c = tmp[i];
    if (c == '.' || c == 'e' || c == 'E' || c == 'n' || c == 'i') { typed = true; break; }
  }
  if (!typed && n + 2 <= sizeof tmp) { tmp[n] = '.'; tmp[n + 1] = '0'; n += 2; }
  o.put(tmp, n);
}

// ============================================================================
//  路径：a.b[2].c 编译成 token 序列，重复查询不再切分
// ============================================================================
struct ptok {
  uint32_t off;
  uint32_t len;
  uint32_t index;
  bool is_index;
};

class path {
 public:
  path() = default;
  explicit path(std::string_view text) { compile(text); }

  bool ok() const { return ok_; }
  size_t size() const { return toks_.size(); }
  const ptok& operator[](size_t i) const { return toks_[i]; }
  std::string_view key_at(const ptok& t) const {
    return std::string_view(st_.data() + t.off, t.len);
  }

  bool compile(std::string_view text) {
    ok_ = true;
    toks_.clear();
    st_.clear();
    st_.reserve(text.size());
    size_t i = 0;
    if (i < text.size() && text[i] == '$') ++i;
    if (i < text.size() && text[i] == '.') ++i;
    while (i < text.size()) {
      if (text[i] == '[') {
        ++i;
        uint32_t idx = 0;
        const size_t st = i;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
          idx = idx * 10u + static_cast<uint32_t>(text[i] - '0');
          ++i;
        }
        if (i == st || i >= text.size() || text[i] != ']') { ok_ = false; return false; }
        ++i;
        toks_.push_back(ptok{0, 0, idx, true});
        if (i < text.size() && text[i] == '.') ++i;
        continue;
      }
      const size_t st = i;
      while (i < text.size() && text[i] != '.' && text[i] != '[') ++i;
      if (i == st) { ok_ = false; return false; }
      toks_.push_back(ptok{static_cast<uint32_t>(st_.size()),
                           static_cast<uint32_t>(i - st), 0, false});
      st_.append(text.substr(st, i - st));
      if (i < text.size() && text[i] == '.') ++i;
    }
    return ok_;
  }

 private:
  std::vector<ptok> toks_;
  std::string st_;
  bool ok_ = false;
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

static_assert(static_cast<unsigned char>(simdjson::dom::element_type::ARRAY) == static_cast<unsigned char>(kind::array), "kind out of sync");
static_assert(static_cast<unsigned char>(simdjson::dom::element_type::OBJECT) == static_cast<unsigned char>(kind::object), "kind out of sync");
static_assert(static_cast<unsigned char>(simdjson::dom::element_type::STRING) == static_cast<unsigned char>(kind::string), "kind out of sync");
static_assert(static_cast<unsigned char>(simdjson::dom::element_type::BOOL) == static_cast<unsigned char>(kind::boolean), "kind out of sync");
static_assert(static_cast<unsigned char>(simdjson::dom::element_type::INT64) == static_cast<unsigned char>(kind::integer), "kind out of sync");
static_assert(static_cast<unsigned char>(simdjson::dom::element_type::UINT64) == static_cast<unsigned char>(kind::uinteger), "kind out of sync");
static_assert(static_cast<unsigned char>(simdjson::dom::element_type::DOUBLE) == static_cast<unsigned char>(kind::real), "kind out of sync");
static_assert(static_cast<unsigned char>(simdjson::dom::element_type::NULL_VALUE) == static_cast<unsigned char>(kind::null), "kind out of sync");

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
 public:
  view() = default;
  explicit view(simdjson::dom::element e) : e_(e), ok_(true) {}

  bool valid() const { return ok_; }
  explicit operator bool() const { return ok_; }

  // ---- 类型 ----
  kind kind_of() const {
    return ok_ ? static_cast<kind>(e_.type()) : kind::invalid;
  }
  simdjson::dom::element_type type() const {
    return ok_ ? e_.type() : simdjson::dom::element_type::NULL_VALUE;
  }
  bool is_null() const { return ok_ && type() == simdjson::dom::element_type::NULL_VALUE; }
  bool is_bool() const { return ok_ && type() == simdjson::dom::element_type::BOOL; }
  bool is_number() const {
    if (!ok_) return false;
    const auto t = type();
    return t == simdjson::dom::element_type::INT64 || t == simdjson::dom::element_type::UINT64 ||
           t == simdjson::dom::element_type::DOUBLE;
  }
  bool is_int() const {
    if (!ok_) return false;
    const auto t = type();
    return t == simdjson::dom::element_type::INT64 || t == simdjson::dom::element_type::UINT64;
  }
  bool is_string() const { return ok_ && type() == simdjson::dom::element_type::STRING; }
  bool is_array() const { return ok_ && type() == simdjson::dom::element_type::ARRAY; }
  bool is_object() const { return ok_ && type() == simdjson::dom::element_type::OBJECT; }

  // ---- 访问（缺失 -> 无效视图，不抛、不创建） ----
  view operator[](std::string_view key) const {
    if (!ok_) return view{};
    simdjson::dom::element r;
    if (e_.at_key(key).get(r) != simdjson::SUCCESS) return view{};
    return view(r);
  }
  view operator[](size_t i) const {
    if (!ok_) return view{};
    simdjson::dom::element r;
    if (e_.at(i).get(r) != simdjson::SUCCESS) return view{};
    return view(r);
  }
  view get(std::string_view key, err& ec) const {
    if (!ok_) { ec = err::wrong_type; return view{}; }
    simdjson::dom::element r;
    if (e_.at_key(key).get(r) != simdjson::SUCCESS) { ec = err::no_such_key; return view{}; }
    ec = err::ok;
    return view(r);
  }
  std::optional<view> opt(std::string_view key) const {
    const view v = (*this)[key];
    return v.valid() ? std::optional<view>(v) : std::nullopt;
  }

  size_t size() const {
    if (!ok_) return 0;
    switch (type()) {
      case simdjson::dom::element_type::ARRAY: {
        simdjson::dom::array a;
        return e_.get_array().get(a) == simdjson::SUCCESS ? a.size() : 0;
      }
      case simdjson::dom::element_type::OBJECT: {
        simdjson::dom::object o;
        return e_.get_object().get(o) == simdjson::SUCCESS ? o.size() : 0;
      }
      case simdjson::dom::element_type::STRING: {
        std::string_view sv;
        return e_.get_string().get(sv) == simdjson::SUCCESS ? sv.size() : 0;
      }
      default: return 0;
    }
  }
  bool empty() const { return size() == 0; }
  bool contains(std::string_view key) const {
    if (!ok_) return false;
    simdjson::dom::element r;
    return e_.at_key(key).get(r) == simdjson::SUCCESS;
  }

  // ---- 取值（缺失/类型不符返回默认值） ----
  int64_t as_int(int64_t def = 0) const {
    if (!ok_) return def;
    int64_t v;
    if (e_.get_int64().get(v) == simdjson::SUCCESS) return v;
    uint64_t u;
    if (e_.get_uint64().get(u) == simdjson::SUCCESS) return static_cast<int64_t>(u);
    double d;
    if (e_.get_double().get(d) == simdjson::SUCCESS) return static_cast<int64_t>(d);
    return def;
  }
  uint64_t as_uint(uint64_t def = 0) const {
    if (!ok_) return def;
    uint64_t u;
    if (e_.get_uint64().get(u) == simdjson::SUCCESS) return u;
    int64_t v;
    if (e_.get_int64().get(v) == simdjson::SUCCESS) return static_cast<uint64_t>(v);
    return def;
  }
  double as_double(double def = 0.0) const {
    if (!ok_) return def;
    double d;
    if (e_.get_double().get(d) == simdjson::SUCCESS) return d;
    int64_t v;
    if (e_.get_int64().get(v) == simdjson::SUCCESS) return static_cast<double>(v);
    uint64_t u;
    if (e_.get_uint64().get(u) == simdjson::SUCCESS) return static_cast<double>(u);
    return def;
  }
  bool as_bool(bool def = false) const {
    if (!ok_) return def;
    bool b;
    return e_.get_bool().get(b) == simdjson::SUCCESS ? b : def;
  }
  // 零拷贝：直接指进 doc 缓冲
  std::string_view sv(std::string_view def = {}) const {
    if (!ok_) return def;
    std::string_view s;
    return e_.get_string().get(s) == simdjson::SUCCESS ? s : def;
  }
  std::string str(std::string_view def = {}) const { return std::string(sv(def)); }

  template <class T>
  T as() const {
    if constexpr (std::is_same_v<T, std::string_view>) return sv();
    else if constexpr (std::is_same_v<T, std::string>) return str();
    else if constexpr (std::is_same_v<T, bool>) return as_bool();
    else if constexpr (std::is_floating_point_v<T>) return static_cast<T>(as_double());
    else if constexpr (std::is_integral_v<T>) return static_cast<T>(as_int());
    else { static_assert(!sizeof(T), "unsupported type"); }
  }
  template <class T>
  T get(std::string_view key, T def) const {
    const view v = (*this)[key];
    return v.valid() ? v.as<T>() : def;
  }

  // ---- 路径 ----
  view find(std::string_view p) const {
    if (!ok_) return view{};
    if (p.find('.') == std::string_view::npos && p.find('[') == std::string_view::npos) {
      return (*this)[p];
    }
    path pp;
    if (!pp.compile(p)) return view{};
    return find(pp);
  }
  view find(const path& p) const {
    view cur = *this;
    for (size_t i = 0; i < p.size() && cur.valid(); ++i) {
      const ptok& t = p[i];
      cur = t.is_index ? cur[static_cast<size_t>(t.index)] : cur[p.key_at(t)];
    }
    return cur;
  }
  template <class T>
  T get_path(std::string_view p, T def) const {
    const view v = find(p);
    return v.valid() ? v.as<T>() : def;
  }

  // ---- 迭代 ----
  struct array_range {
    class iter_t {
     public:
      iter_t() = default;   // 空哨兵：无效范围上 begin()==end()，不触碰 a_
      explicit iter_t(simdjson::dom::array::iterator it) : it_(it), live_(true) {}
      view operator*() const { return view(*it_); }
      iter_t& operator++() { ++it_; return *this; }
      bool operator!=(const iter_t& o) const {
        return live_ ? (o.live_ ? it_ != o.it_ : true) : false;
      }
     private:
      simdjson::dom::array::iterator it_{};
      bool live_ = false;
    };
    iter_t begin() const { return ok_ ? iter_t(a_.begin()) : iter_t{}; }
    iter_t end() const { return ok_ ? iter_t(a_.end()) : iter_t{}; }
    bool valid() const { return ok_; }
    size_t size() const { return ok_ ? a_.size() : 0; }
    simdjson::dom::array a_{};
    bool ok_ = false;
  };
  array_range items() const {
    array_range r;
    if (!ok_ || !is_array()) return r;
    simdjson::dom::array a;
    if (e_.get_array().get(a) != simdjson::SUCCESS) return r;
    r.a_ = a;
    r.ok_ = true;
    return r;
  }

  // 对象遍历：for (auto [k, v] : o.entries())
  struct object_range {
    class iter_t {
     public:
      iter_t() = default;
      explicit iter_t(simdjson::dom::object::iterator it) : it_(it), live_(true) {}
      std::pair<std::string_view, view> operator*() const {
        const auto kv = *it_;
        return {kv.key, view(kv.value)};
      }
      iter_t& operator++() { ++it_; return *this; }
      bool operator!=(const iter_t& o) const {
        return live_ ? (o.live_ ? it_ != o.it_ : true) : false;
      }
     private:
      simdjson::dom::object::iterator it_{};
      bool live_ = false;
    };
    iter_t begin() const { return ok_ ? iter_t(o_.begin()) : iter_t{}; }
    iter_t end() const { return ok_ ? iter_t(o_.end()) : iter_t{}; }
    bool valid() const { return ok_; }
    size_t size() const { return ok_ ? o_.size() : 0; }
    simdjson::dom::object o_{};
    bool ok_ = false;
  };
  object_range entries() const {
    object_range r;
    if (!ok_ || !is_object()) return r;
    simdjson::dom::object o;
    if (e_.get_object().get(o) != simdjson::SUCCESS) return r;
    r.o_ = o;
    r.ok_ = true;
    return r;
  }

  // ---- 序列化 ----
  void dump_to(std::string& out, int indent = -1, int level = 0) const;
  std::string dump(int indent = -1) const { return dump_reserved(1024, indent); }
  // 已知输出规模时的版本：一次分配，递归过程中不再扩
  std::string dump_reserved(size_t cap, int indent = -1) const;

  simdjson::dom::element raw() const { return e_; }

 private:
  simdjson::dom::element e_{};
  bool ok_ = false;
};

// ============================================================================
//  文档：持有输入缓冲与 simdjson parser
// ============================================================================
class doc {
 public:
  doc() = default;
  doc(doc&&) noexcept = default;
  doc& operator=(doc&&) noexcept = default;
  doc(const doc&) = delete;
  doc& operator=(const doc&) = delete;

  // 一次分配、一次拷贝，与裸 simdjson 的 padded_string 路径完全一致。
  // 注意不要改写成 parser_.parse(ptr, len)：那条重载默认 realloc_if_needed，
  // 会把整段输入再拷贝一次，实测慢 3.7 倍。
  static doc parse(std::string_view s) {
    doc d;
    d.buf_ = simdjson::padded_string(s);
    d.ok_ = d.parser_.parse(d.buf_).get(d.elem_) == simdjson::SUCCESS;
    return d;
  }
  static doc parse(const char* p, size_t n) { return parse(std::string_view(p, n)); }
  // 接管调用方已构造的 padded_string（所有权转移，零额外拷贝）
  static doc parse_owned(simdjson::padded_string&& pad) {
    doc d;
    d.buf_ = std::move(pad);
    d.ok_ = d.parser_.parse(d.buf_).get(d.elem_) == simdjson::SUCCESS;
    return d;
  }
  // 复用同一个 doc：parser 与内部缓冲都不重建
  bool reload(std::string_view s) {
    buf_ = simdjson::padded_string(s);
    return (ok_ = parser_.parse(buf_).get(elem_) == simdjson::SUCCESS);
  }

  bool valid() const { return ok_; }
  explicit operator bool() const { return ok_; }

  view root() const { return ok_ ? view(elem_) : view{}; }
  view operator[](std::string_view key) const { return root()[key]; }
  view operator[](size_t i) const { return root()[i]; }
  view find(std::string_view p) const { return root().find(p); }
  view find(const path& p) const { return root().find(p); }
  bool contains(std::string_view key) const { return root().contains(key); }
  size_t size() const { return root().size(); }
  template <class T>
  T get(std::string_view p, T def) const { return root().get_path<T>(p, def); }
  // 无缩进时输出规模与输入同量级（成员保序、不重排），预分配一次即可
  std::string dump(int indent = -1) const {
    return root().dump_reserved(buf_.size() + 32, indent);
  }

  std::string_view source() const {
    return std::string_view(buf_.data(), buf_.size());
  }

 private:
  simdjson::padded_string buf_;   // 必须与 elem_ 同生共死
  simdjson::dom::parser parser_;
  simdjson::dom::element elem_{};
  bool ok_ = false;
};

// ---------------------------------------------------------------- 序列化实现
// 直接在 simdjson 的 element 上递归：不构造 view、不重复做类型判定，
// 每个节点只做一次 switch 和一次取值。
inline void put_elem(outbuf& o, simdjson::dom::element e, int indent, int level) {
  using et = simdjson::dom::element_type;
  switch (e.type()) {
    case et::NULL_VALUE: o.put("null", 4); return;
    case et::BOOL: {
      bool b;
      if (e.get_bool().get(b)) { o.put("null", 4); return; }
      if (b) o.put("true", 4); else o.put("false", 5);
      return;
    }
    case et::INT64: {
      int64_t v;
      if (e.get_int64().get(v)) { o.put("null", 4); return; }
      char t[24];
      const auto r = std::to_chars(t, t + sizeof t, v);
      o.put(t, static_cast<size_t>(r.ptr - t));
      return;
    }
    case et::UINT64: {
      uint64_t v;
      if (e.get_uint64().get(v)) { o.put("null", 4); return; }
      char t[24];
      const auto r = std::to_chars(t, t + sizeof t, v);
      o.put(t, static_cast<size_t>(r.ptr - t));
      return;
    }
    case et::DOUBLE: {
      double v;
      if (e.get_double().get(v)) { o.put("null", 4); return; }
      put_double(o, v);
      return;
    }
    case et::STRING: {
      std::string_view s;
      if (e.get_string().get(s)) { o.put("null", 4); return; }
      put_string(o, s);
      return;
    }
    case et::ARRAY: {
      simdjson::dom::array a;
      if (e.get_array().get(a)) { o.put("null", 4); return; }
      if (a.size() == 0) { o.put("[]", 2); return; }
      o.put('[');
      if (indent >= 0) o.put('\n');
      bool first = true;
      for (auto el : a) {
        if (!first) {
          o.put(',');
          if (indent >= 0) o.put('\n');
        }
        first = false;
        if (indent >= 0) o.put_repeat(' ', static_cast<size_t>(indent * (level + 1)));
        put_elem(o, el, indent, level + 1);
      }
      if (indent >= 0) {
        o.put('\n');
        o.put_repeat(' ', static_cast<size_t>(indent * level));
      }
      o.put(']');
      return;
    }
    case et::OBJECT: {
      simdjson::dom::object ob;
      if (e.get_object().get(ob)) { o.put("null", 4); return; }
      if (ob.size() == 0) { o.put("{}", 2); return; }
      o.put('{');
      if (indent >= 0) o.put('\n');
      bool first = true;
      for (auto kv : ob) {
        if (!first) {
          o.put(',');
          if (indent >= 0) o.put('\n');
        }
        first = false;
        if (indent >= 0) o.put_repeat(' ', static_cast<size_t>(indent * (level + 1)));
        put_string(o, kv.key);
        o.put(':');
        if (indent >= 0) o.put(' ');
        put_elem(o, kv.value, indent, level + 1);
      }
      if (indent >= 0) {
        o.put('\n');
        o.put_repeat(' ', static_cast<size_t>(indent * level));
      }
      o.put('}');
      return;
    }
    default: o.put("null", 4); return;
  }
}

inline void view::dump_to(std::string& o, int indent, int level) const {
  if (!ok_) { o += "null"; return; }
  outbuf b(o, 256);
  put_elem(b, e_, indent, level);
  b.finish();
}

inline std::string view::dump_reserved(size_t cap, int indent) const {
  std::string out;
  if (!ok_) { out += "null"; return out; }
  out.reserve(cap);
  outbuf b(out, cap);
  put_elem(b, e_, indent, 0);
  b.finish();
  return out;
}

inline doc parse(std::string_view s) { return doc::parse(s); }
class jv;

namespace jdetail {
struct rp;   // 解析器（支持注释、精确 int64/uint64）
}

template <class T> struct jv_is_vec : std::false_type {};
template <class T, class A> struct jv_is_vec<std::vector<T, A>> : std::true_type {};
template <class T> struct jv_is_map : std::false_type {};
template <class K, class T, class C, class A> struct jv_is_map<std::map<K, T, C, A>> : std::true_type {};

class jv {
 public:
  enum type_t : unsigned char { NUL = 0, BOOLV, INTV, UINTV, NUMV, STRV, ARRV, OBJV };

  // ---- 构造 ----
  jv() = default;
  jv(std::nullptr_t) {}
  jv(bool b) : k_(BOOLV), b_(b) {}
  jv(const char* s) : k_(STRV), s_(s ? s : "") {}
  jv(const std::string& s) : k_(STRV), s_(s) {}
  jv(std::string&& s) : k_(STRV), s_(std::move(s)) {}
  jv(std::string_view s) : k_(STRV), s_(s) {}
  jv(double d) : k_(NUMV), d_(d) {}
  jv(float d) : k_(NUMV), d_(double(d)) {}
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool>, int> = 0>
  jv(I x) {
    if constexpr (std::is_signed_v<I>) { k_ = INTV; i_ = static_cast<long long>(x); }
    else { k_ = UINTV; u_ = static_cast<unsigned long long>(x); }
  }
  // 单一 initializer_list 构造 + 运行期定型（同 nlohmann 的 type_deduction）：
  // 每个元素都是 [字符串, 值] 二元组 → 建对象，否则建数组；空表 → null。
  jv(std::initializer_list<jv> il) {
    if (il.size() == 0) { k_ = NUL; return; }
    bool obj = true;
    for (const auto& e : il) {
      if (!e.is_array() || e.size() != 2 || !e[0].is_string()) { obj = false; break; }
    }
    if (obj) {
      k_ = OBJV;
      v_.reserve(il.size() * 2);
      for (auto& e : il) { v_.push_back(std::move(e[0])); v_.push_back(std::move(e[1])); }
    } else {
      k_ = ARRV;
      v_.assign(il.begin(), il.end());
    }
  }
  template <class T>
  jv(const std::vector<T>& a) : k_(ARRV) { v_.reserve(a.size()); for (const auto& x : a) v_.emplace_back(jv(x)); }
  template <class K, class T>
  jv(const std::map<K, T>& m) : k_(OBJV) {
    v_.reserve(m.size() * 2);
    for (const auto& kv : m) { v_.emplace_back(jv(kv.first)); v_.push_back(jv(kv.second)); }
  }

  // ---- 类型判定 ----
  type_t type() const { return static_cast<type_t>(k_); }
  bool is_null() const { return k_ == NUL; }
  bool is_boolean() const { return k_ == BOOLV; }
  bool is_number() const { return k_ == INTV || k_ == UINTV || k_ == NUMV; }
  bool is_string() const { return k_ == STRV; }
  bool is_array() const { return k_ == ARRV; }
  bool is_object() const { return k_ == OBJV; }
  bool is_integer() const { return k_ == INTV || k_ == UINTV; }
  bool is_float() const { return k_ == NUMV; }
  // 与常见 JSON 库习惯一致的别名
  bool is_number_integer() const { return is_integer(); }
  bool is_number_unsigned() const { return k_ == UINTV; }
  bool is_number_float() const { return k_ == NUMV; }
  bool is_structured() const { return k_ == ARRV || k_ == OBJV; }
  bool is_primitive() const { return !is_structured(); }
  const char* type_name() const {
    static const char* n[] = {"null", "bool", "int", "uint", "number", "string", "array", "object"};
    return n[k_];
  }
  size_t size() const { return k_ == OBJV ? v_.size() / 2 : v_.size(); }
  bool empty() const { return size() == 0; }

  // ---- 读写访问 ----
  jv& operator[](std::string_view key) {
    if (k_ == NUL) k_ = OBJV;
    if (k_ != OBJV) return sink();
    const size_t p = obj_pos(key);
    if (p != npos) return v_[p * 2 + 1];
    v_.emplace_back(key);
    v_.emplace_back(jv());
    obj_index_add(size_t(v_.size() / 2 - 1));
    return v_.back();
  }
  jv& operator[](const char* key) { return (*this)[std::string_view(key)]; }
  jv& operator[](size_t i) {
    if (k_ == NUL) k_ = ARRV;
    if (k_ != ARRV) return sink();
    if (i >= v_.size()) v_.resize(i + 1);
    return v_[i];
  }
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool> && !std::is_same_v<I, size_t>, int> = 0>
  jv& operator[](I i) { return (*this)[size_t(i)]; }
  const jv& operator[](std::string_view key) const {
    const jv* p = find(key);
    return p ? *p : null();
  }
  const jv& operator[](size_t i) const {
    if (k_ != ARRV || i >= v_.size()) return null();
    return v_[i];
  }
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool> && !std::is_same_v<I, size_t>, int> = 0>
  const jv& operator[](I i) const { return (*this)[size_t(i)]; }
  bool contains(std::string_view key) const { return find(key) != nullptr; }
  const jv* find(std::string_view key) const {
    const size_t p = obj_pos(key);
    return p == npos ? nullptr : &v_[p * 2 + 1];
  }
  jv* find(std::string_view key) {
    const size_t p = obj_pos(key);
    return p == npos ? nullptr : &v_[p * 2 + 1];
  }
  template <class T>
  T value(std::string_view key, T def) const {
    const jv* p = find(key);
    return p && !p->is_null() ? p->get<T>() : def;
  }
  std::string_view key_at(size_t i) const {
    if (k_ != OBJV || i * 2 >= v_.size()) return {};
    return v_[i * 2].s_;
  }
  jv& at(size_t i) {
    if (k_ == OBJV) return i * 2 + 1 < v_.size() ? v_[i * 2 + 1] : sink();
    if (k_ != ARRV || i >= v_.size()) return sink();
    return v_[i];
  }
  const jv& at(size_t i) const {
    if (k_ == OBJV) return i * 2 + 1 < v_.size() ? v_[i * 2 + 1] : null();
    if (k_ != ARRV || i >= v_.size()) return null();
    return v_[i];
  }

  // ---- 修改 ----
  void push_back(jv x) {
    if (k_ == NUL) k_ = ARRV;
    if (k_ != ARRV) return;
    v_.push_back(std::move(x));
  }
  template <class... A>
  jv& emplace_back(A&&... a) {
    if (k_ == NUL) k_ = ARRV;
    if (k_ != ARRV) return sink();
    v_.emplace_back(std::forward<A>(a)...);
    return v_.back();
  }
  bool erase(std::string_view key) {
    if (k_ != OBJV) return false;
    for (size_t i = 0; i < v_.size(); i += 2) {
      if (v_[i].s_.size() == key.size() && std::memcmp(v_[i].s_.data(), key.data(), key.size()) == 0) {
        v_.erase(v_.begin() + long(i), v_.begin() + long(i) + 2);
        ht_.clear();
        return true;
      }
    }
    return false;
  }
  void clear() {
    if (k_ == OBJV || k_ == ARRV) { v_.clear(); ht_.clear(); }
    else if (k_ == STRV) s_.clear();
  }

  // ---- 取标量 / STL ----
  double as_double() const {
    switch (k_) {
      case INTV: return double(i_);
      case UINTV: return double(u_);
      case NUMV: return d_;
      case BOOLV: return b_ ? 1.0 : 0.0;
      default: return 0.0;
    }
  }
  long long as_int() const {
    switch (k_) {
      case INTV: return i_;
      case UINTV: return static_cast<long long>(u_);
      case NUMV: return static_cast<long long>(d_);
      case BOOLV: return b_ ? 1 : 0;
      default: return 0;
    }
  }
  unsigned long long as_uint() const {
    switch (k_) {
      case UINTV: return u_;
      case INTV: return static_cast<unsigned long long>(i_);
      case NUMV: return static_cast<unsigned long long>(d_);
      case BOOLV: return b_ ? 1u : 0u;
      default: return 0;
    }
  }
  std::string_view as_string() const { return k_ == STRV ? std::string_view(s_) : std::string_view(); }

  template <class T>
  T get() const {
    if constexpr (std::is_same_v<T, std::string>) return k_ == STRV ? s_ : std::string{};
    else if constexpr (std::is_same_v<T, std::string_view>) return as_string();
    else if constexpr (std::is_same_v<T, const char*>) return k_ == STRV ? s_.c_str() : "";
    else if constexpr (std::is_same_v<T, bool>) return k_ == BOOLV ? b_ : false;
    else if constexpr (std::is_integral_v<T>) {
      if constexpr (std::is_signed_v<T>) return static_cast<T>(as_int());
      else return static_cast<T>(as_uint());
    }
    else if constexpr (std::is_floating_point_v<T>) return static_cast<T>(as_double());
    else if constexpr (jv_is_vec<T>::value) {
      using E = typename T::value_type;
      T out;
      if (k_ == ARRV) { out.reserve(v_.size()); for (const auto& x : v_) out.push_back(x.get<E>()); }
      return out;
    }
    else if constexpr (jv_is_map<T>::value) {
      using E = typename T::mapped_type;
      T out;
      if (k_ == OBJV) for (size_t i = 0; i < v_.size(); i += 2) out.emplace(v_[i].s_, v_[i + 1].get<E>());
      return out;
    }
    else return T{};
  }
  template <class T>
  T get_or(T def) const { return is_null() ? def : get<T>(); }
  template <class T>
  bool get_to(T& out) const {
    if (is_null()) return false;
    out = get<T>();
    return true;
  }
  template <class T>
  std::vector<T> to_vector() const { return get<std::vector<T>>(); }

  // ---- 比较 ----
  bool operator==(const jv& o) const {
    if (is_number() && o.is_number()) return as_double() == o.as_double();
    if (k_ != o.k_) return false;
    switch (k_) {
      case NUL: return true;
      case BOOLV: return b_ == o.b_;
      case INTV: return i_ == o.i_;
      case UINTV: return u_ == o.u_;
      case NUMV: return d_ == o.d_;
      case STRV: return s_ == o.s_;
      case ARRV: {
        if (v_.size() != o.v_.size()) return false;
        for (size_t i = 0; i < v_.size(); ++i) if (!(v_[i] == o.v_[i])) return false;
        return true;
      }
      default: {
        if (v_.size() != o.v_.size()) return false;
        for (size_t i = 0; i < v_.size(); i += 2) {           // 对象按内容比较，与插入顺序无关
          const jv* p = o.find(v_[i].s_);
          if (!p || !(*p == v_[i + 1])) return false;
        }
        return true;
      }
    }
  }
  bool operator!=(const jv& o) const { return !(*this == o); }
  template <class T, std::enable_if_t<!std::is_same_v<std::decay_t<T>, jv>, int> = 0>
  bool operator==(const T& o) const { return *this == jv(o); }
  template <class T, std::enable_if_t<!std::is_same_v<std::decay_t<T>, jv>, int> = 0>
  bool operator!=(const T& o) const { return !(*this == jv(o)); }

  // ---- 序列化 ----
  static jv array() { jv x; x.k_ = ARRV; return x; }
  static jv object() { jv x; x.k_ = OBJV; return x; }
  size_t count(std::string_view key) const { return find(key) ? 1 : 0; }
  void update(const jv& o) {                       // 把另一对象的成员并入本对象（同名覆盖）
    if (!o.is_object()) return;
    if (k_ == NUL) k_ = OBJV;
    if (k_ != OBJV) return;
    for (size_t i = 0; i < o.v_.size(); i += 2) (*this)[std::string_view(o.v_[i].s_)] = o.v_[i + 1];
  }

  // 线程内复用缓冲，避免每次序列化都重新增长（大文档可省掉多次 realloc 与页故障）
  std::string dump(int indent = -1) const {
    static thread_local std::string buf;
    buf.clear();
    wr(buf, indent, 0);
    std::string out(buf);
    if (buf.capacity() > (size_t(64) << 20)) std::string().swap(buf);   // 极端大文档才归还内存
    return out;
  }
  // 复用缓冲区序列化（高频输出时避免反复分配）
  void dump(std::string& out, int indent = -1) const {
    out.clear();
    wr(out, indent, 0);
  }
  void dump_to(std::ostream& os, int indent = -1) const { os << dump(indent); }
  void dump_to(std::FILE* f, int indent = -1) const {
    const std::string t = dump(indent);
    if (f) std::fwrite(t.data(), 1, t.size(), f);
  }
  friend std::ostream& operator<<(std::ostream& os, const jv& x) { x.dump_to(os, -1); return os; }

  // ---- 解析 ----
  static bool try_parse(std::string_view s, jv& out, std::string* err = nullptr, bool ignore_comments = false);
  static jv parse(std::string_view s, bool ignore_comments = false) {
    jv t;
    return try_parse(s, t, nullptr, ignore_comments) ? t : jv();
  }
  friend std::istream& operator>>(std::istream& is, jv& out) {
    std::string s((std::istreambuf_iterator<char>(is)), std::istreambuf_iterator<char>());
    if (!try_parse(s, out)) is.setstate(std::ios::failbit);
    return is;
  }

  // 对象成员遍历：for (auto m : j.items()) { m.key; m.value; }
  struct member { std::string_view key; jv& value; };
  struct member_c { std::string_view key; const jv& value; };
  struct items_t {
    jv& j;
    struct it {
      jv* b; size_t i;
      member operator*() const { return {b->v_[i].s_, b->v_[i + 1]}; }
      it& operator++() { i += 2; return *this; }
      bool operator!=(const it& o) const { return i != o.i; }
    };
    it begin() const { return {&j, 0}; }
    it end() const { return {&j, j.k_ == OBJV ? j.v_.size() : 0}; }
  };
  struct citems_t {
    const jv& j;
    struct it {
      const jv* b; size_t i;
      member_c operator*() const { return {b->v_[i].s_, b->v_[i + 1]}; }
      it& operator++() { i += 2; return *this; }
      bool operator!=(const it& o) const { return i != o.i; }
    };
    it begin() const { return {&j, 0}; }
    it end() const { return {&j, j.k_ == OBJV ? j.v_.size() : 0}; }
  };
  items_t items() { return {*this}; }
  citems_t items() const { return {*this}; }

  // 数组遍历
  struct arr_t {
    jv& j;
    jv* begin() const { return j.k_ == ARRV ? j.v_.data() : nullptr; }
    jv* end() const { return begin() ? j.v_.data() + j.v_.size() : nullptr; }
  };
  arr_t array_items() { return {*this}; }
  struct carr_t {
    const jv& j;
    const jv* begin() const { return j.k_ == ARRV ? j.v_.data() : nullptr; }
    const jv* end() const { return begin() ? j.v_.data() + j.v_.size() : nullptr; }
  };
  carr_t array_items() const { return {*this}; }

 private:
  static constexpr size_t npos = ~size_t(0);
  static uint64_t hsh(std::string_view s) {
    uint64_t h = 1469598103934665603ull;                       // FNV-1a
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h ^ (h >> 29);
  }
  // 对象成员：<=8 个成员线性扫；更多才建一次开放寻址表，之后 O(1)
  size_t obj_pos(std::string_view key) const {
    if (k_ != OBJV) return npos;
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

  static jv& sink() { static thread_local jv s; s = jv(); return s; }
  static const jv& null() { static const jv n; return n; }

  void wr(std::string& o, int ind, int lvl) const {
    switch (k_) {
      case NUL: o += "null"; return;
      case BOOLV: o += b_ ? "true" : "false"; return;
      case INTV: { char b[24]; const auto r = std::to_chars(b, b + sizeof b, i_); o.append(b, r.ptr); return; }
      case UINTV: { char b[24]; const auto r = std::to_chars(b, b + sizeof b, u_); o.append(b, r.ptr); return; }
      case NUMV: dump_double(o, d_); return;
      case STRV: dump_string(o, s_); return;
      case ARRV: {
        if (v_.empty()) { o += "[]"; return; }
        o += '[';
        for (size_t i = 0; i < v_.size(); ++i) {
          if (i) o += ',';
          if (ind >= 0) { o += '\n'; o.append(size_t(lvl + 1) * size_t(ind), ' '); }
          v_[i].wr(o, ind, lvl + 1);
        }
        if (ind >= 0) { o += '\n'; o.append(size_t(lvl) * size_t(ind), ' '); }
        o += ']';
        return;
      }
      default: {
        if (v_.empty()) { o += "{}"; return; }
        o += '{';
        for (size_t i = 0; i < v_.size(); i += 2) {
          if (i) o += ',';
          if (ind >= 0) { o += '\n'; o.append(size_t(lvl + 1) * size_t(ind), ' '); }
          dump_string(o, v_[i].s_);
          o += ':';
          if (ind >= 0) o += ' ';
          v_[i + 1].wr(o, ind, lvl + 1);
        }
        if (ind >= 0) { o += '\n'; o.append(size_t(lvl) * size_t(ind), ' '); }
        o += '}';
        return;
      }
    }
  }

  unsigned char k_ = NUL;
  bool b_ = false;
  union { long long i_ = 0; unsigned long long u_; double d_; };
  std::string s_;
  std::vector<jv> v_;
  mutable std::vector<uint32_t> ht_;   // 对象成员的开放寻址索引（存 配对序号+1，0=空），懒建
  friend struct jdetail::rp;
};
namespace jdetail {
struct rp {
  const char* p;
  const char* e;
  bool ok = true;
  bool cmt = false;
  std::string* err = nullptr;

  void fail(const char* m) {
    if (ok) { ok = false; if (err) *err = m; }
  }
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
          if (e - p < 2) { fail("注释未闭合"); return; }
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
    if (p >= e || *p != '"') { fail("期望字符串"); return false; }
    ++p;
    o.clear();
    while (p < e) {
      const unsigned char c = static_cast<unsigned char>(*p);
      if (c == '"') { ++p; return true; }
      if (c == '\\') {
        ++p;
        if (p >= e) { fail("转义截断"); return false; }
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
            if (e - p < 4) { fail("\\u 截断"); return false; }
            unsigned cp = 0;
            for (int k = 0; k < 4; ++k) {
              const int h = hex(p[k]);
              if (h < 0) { fail("\\u 非法十六进制"); return false; }
              cp = cp * 16 + unsigned(h);
            }
            p += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
              unsigned lo = 0;
              bool lok = true;
              for (int k = 0; k < 4; ++k) { const int h = hex(p[2 + k]); if (h < 0) { lok = false; break; } lo = lo * 16 + unsigned(h); }
              if (lok) { p += 6; cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); }
            }
            put_utf8(o, cp);
            break;
          }
          default: fail("非法转义"); return false;
        }
        continue;
      }
      if (c < 0x20) { fail("字符串含裸控制字符"); return false; }
      o += char(c);
      ++p;
    }
    fail("字符串未闭合");
    return false;
  }
  bool num(jv& out) {
    const char* s0 = p;
    bool neg = false;
    if (p < e && *p == '-') { neg = true; ++p; }
    const char* ip0 = p;
    if (p >= e) { fail("数字截断"); return false; }
    if (*p == '0') { ++p; if (p < e && *p >= '0' && *p <= '9') { fail("前导零"); return false; } }
    else if (*p >= '1' && *p <= '9') { while (p < e && *p >= '0' && *p <= '9') ++p; }
    else { fail("非法数字"); return false; }
    bool frac = false;
    if (p < e && *p == '.') {
      frac = true;
      ++p;
      if (p >= e || *p < '0' || *p > '9') { fail("小数位缺失"); return false; }
      while (p < e && *p >= '0' && *p <= '9') ++p;
    }
    if (p < e && (*p == 'e' || *p == 'E')) {
      frac = true;
      ++p;
      if (p < e && (*p == '+' || *p == '-')) ++p;
      if (p >= e || *p < '0' || *p > '9') { fail("指数缺失"); return false; }
      while (p < e && *p >= '0' && *p <= '9') ++p;
    }
    if (!frac) {
      if (neg) {
        long long v = 0;
        const auto r = std::from_chars(s0, p, v);
        if (r.ec == std::errc() && r.ptr == p) { out = jv(v); return true; }
      } else {
        unsigned long long v = 0;
        const auto r = std::from_chars(ip0, p, v);
        if (r.ec == std::errc() && r.ptr == p) { out = jv(v); return true; }
      }
    }
    double d = 0;
    const auto r = std::from_chars(s0, p, d);
    if (r.ec != std::errc() || r.ptr != p) { fail("数字越界"); return false; }
    out = jv(d);
    return true;
  }
  bool value(jv& out, int depth) {
    if (depth > 512) { fail("嵌套过深"); return false; }
    if (p >= e) { fail("值缺失"); return false; }
    switch (*p) {
      case 'n': if (!lit("null")) { fail("非法字面量"); return false; } out = jv(); return true;
      case 't': if (!lit("true")) { fail("非法字面量"); return false; } out = jv(true); return true;
      case 'f': if (!lit("false")) { fail("非法字面量"); return false; } out = jv(false); return true;
      case '"': {
        std::string t;
        if (!str(t)) return false;
        out = jv(std::move(t));
        return true;
      }
      case '[': {
        ++p;
        out.k_ = jv::ARRV;
        out.v_.clear();
        out.v_.reserve(8);
        ws();
        if (p < e && *p == ']') { ++p; return true; }
        for (;;) {
          ws();
          if (!value(out.v_.emplace_back(), depth + 1)) return false;
          ws();
          if (p < e && *p == ',') { ++p; continue; }
          if (p < e && *p == ']') { ++p; return true; }
          fail("数组缺 ] 或 ,");
          return false;
        }
      }
      case '{': {
        ++p;
        out.k_ = jv::OBJV;
        out.v_.clear();
        out.v_.reserve(10);
        ws();
        if (p < e && *p == '}') { ++p; return true; }
        for (;;) {
          ws();
          std::string k;
          if (!str(k)) return false;
          ws();
          if (p >= e || *p != ':') { fail("对象缺冒号"); return false; }
          ++p;
          ws();
          out.v_.emplace_back(jv(std::move(k)));
          if (!value(out.v_.emplace_back(), depth + 1)) return false;
          ws();
          if (p < e && *p == ',') { ++p; continue; }
          if (p < e && *p == '}') { ++p; return true; }
          fail("对象缺 } 或 ,");
          return false;
        }
      }
      default: return num(out);
    }
  }
};
}  // namespace jdetail


// ============================================================================
//  视图 -> 可写值：只读查询用 doc（零拷贝、零损耗），确需修改时才付这一次转换
// ============================================================================
inline jv to_value(const view& v) {
  if (!v.valid()) return jv();
  switch (v.type()) {
    case simdjson::dom::element_type::OBJECT: {
      jv o = jv::object();
      for (auto kv : v.entries()) o[kv.first] = to_value(kv.second);
      return o;
    }
    case simdjson::dom::element_type::ARRAY: {
      jv a = jv::array();
      for (auto el : v.items()) a.push_back(to_value(el));
      return a;
    }
    case simdjson::dom::element_type::BOOL: return jv(v.as_bool());
    case simdjson::dom::element_type::INT64: return jv(v.as_int());
    case simdjson::dom::element_type::UINT64: return jv(v.as_uint());
    case simdjson::dom::element_type::DOUBLE: return jv(v.as_double());
    case simdjson::dom::element_type::STRING: return jv(v.sv());
    default: return jv();
  }
}

inline bool jv::try_parse(std::string_view s, jv& out, std::string* err, bool ignore_comments) {
  jdetail::rp R{s.data(), s.data() + s.size(), true, ignore_comments, err};
  R.ws();
  if (!R.ok) return false;
  jv tmp;
  if (!R.value(tmp, 0)) return false;
  R.ws();
  if (R.ok && R.p != R.e) R.fail("多余内容");
  if (!R.ok) return false;
  out = std::move(tmp);
  return true;
}

}  // namespace mjs

#endif  // MINIJSON_H
