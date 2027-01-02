// api_gate —— 把"一个意图一种拼写"变成可执行断言。
// 这里不比对语料，只检查公开面本身：同名必须同义，同一件事不允许两种拼写，
// 每一个错误码都必须真的能被某个 API 产出，每一条被删掉的拼写都必须真的不存在。
#include "minijson.h"

#include <cstdio>
#include <cstring>
#include <istream>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

static int g_bad = 0;
// 只读算法的双类型契约：同一段代码必须能同时吃 view（只读游标）与 value_ref（可变游标），
// 以及 value（整份文档）。这里只用三层共有、且成本为零的读操作。
template <class N> std::size_t read_probe(N n) {
  std::size_t r = (n.type() == mjs::kind::object) ? 1u : 0u;
  r += n.size();
  r += (n.is_null() ? 1u : 0u) + (n.is_string() ? 1u : 0u) + (n.is_object() ? 1u : 0u);
  r += static_cast<std::size_t>(n.template as<double>(0.0) != 0.0);
  (void)n.sv();
  return r;
}

static void ck(bool cond, const char* what) {
  if (!cond) {
    std::printf("  FAIL  %s\n", what);
    ++g_bad;
  }
}

// ============================================================================
//  编译期断言：被删掉的拼写必须真的不存在（回潮会在编译时就红）
// ============================================================================
#define MJS_HAS(NAME, EXPR)                                         \
  template <class T, class = void> struct NAME : std::false_type {}; \
  template <class T>                                                \
  struct NAME<T, std::void_t<decltype(EXPR)>> : std::true_type {}

MJS_HAS(has_find_key, std::declval<const T&>().find(std::declval<std::string_view>()));
MJS_HAS(has_get_keydef, std::declval<const T&>().get(std::declval<std::string_view>(), 1LL));
MJS_HAS(has_get_pathdef, std::declval<const T&>().get_path(std::declval<std::string_view>(), 1LL));
MJS_HAS(has_as, std::declval<const T&>().template as<int>());
MJS_HAS(has_sv, std::declval<const T&>().sv());
MJS_HAS(has_as_int, std::declval<const T&>().as_int());
MJS_HAS(has_as_uint, std::declval<const T&>().as_uint());
MJS_HAS(has_as_double, std::declval<const T&>().as_double());
MJS_HAS(has_as_bool, std::declval<const T&>().as_bool());
MJS_HAS(has_str, std::declval<const T&>().str());
MJS_HAS(has_file_sink, std::declval<const T&>().dump_to(static_cast<std::FILE*>(nullptr)));
MJS_HAS(has_string_sink, std::declval<const T&>().dump_to(std::declval<std::string&>()));
MJS_HAS(has_ostream_sink, std::declval<const T&>().dump_to(std::declval<std::ostream&>()));
// 零分配出口：四层都必须能从同一个 verb 写进调用方缓冲（返回值是字节数）
MJS_HAS(has_cbuf_sink, std::declval<const T&>().dump_to(std::declval<char*>(), std::declval<size_t>()));
MJS_HAS(has_cbuf_sink_i, std::declval<const T&>().dump_to(std::declval<char*>(), std::declval<size_t>(), 2));
MJS_HAS(has_dump_view_i, std::declval<const T&>().dump_view(2));
MJS_HAS(has_emplace_back, std::declval<T&>().emplace_back(1));
MJS_HAS(has_shl, std::declval<std::ostream&>() << std::declval<const T&>());
MJS_HAS(has_shr, std::declval<std::istream&>() >> std::declval<T&>());
MJS_HAS(has_key_index, std::declval<const T&>().key(size_t(0)));
MJS_HAS(has_clear, std::declval<T&>().clear());
MJS_HAS(has_emplace_back0, std::declval<T&>().emplace_back());
MJS_HAS(has_add, std::declval<T&>().add(std::declval<std::string_view>(), 1));
MJS_HAS(has_insert, std::declval<T&>().insert(size_t(0), 1));
MJS_HAS(has_erase_index, std::declval<T&>().erase(size_t(0)));
MJS_HAS(has_merge_patch, std::declval<T&>().merge_patch(std::declval<T>()));
MJS_HAS(has_dump_view, std::declval<const T&>().dump_view());
MJS_HAS(has_to_value, std::declval<const T&>().to_value());
MJS_HAS(has_raw_member, std::declval<const T&>().raw());
MJS_HAS(has_ok_member, std::declval<const T&>().ok());
MJS_HAS(has_valid_member, std::declval<const T&>().valid());
MJS_HAS(has_opts_parse, T::parse(std::declval<std::string_view>(), std::declval<const mjs::parse_opts&>()));
MJS_HAS(has_reload_insitu, std::declval<T&>().reload_insitu(std::declval<std::string>()));
// 相等：三条值句柄必须都能和标量、字符串、另一份同类句柄比。
// 这条曾经整条缺席 —— view 上一个 operator== 都没有，`j["a"] == 1` 直接编译不过；
// 而 value_ref/value 会悄悄把 1 隐式转成 value，每次比较新建一份 mut_doc（31.9 ns/次）。
MJS_HAS(has_eq_scalar, std::declval<const T&>() == 1);
MJS_HAS(has_eq_str, std::declval<const T&>() == std::declval<std::string_view>());
MJS_HAS(has_eq_null, std::declval<const T&>() == nullptr);
MJS_HAS(has_ne_scalar, std::declval<const T&>() != 1);
MJS_HAS(has_eq_self, std::declval<const T&>() == std::declval<const T&>());
#undef MJS_HAS

// 内核指针只能从 detail::raw() 出，不能挂在 view/value_ref 上：
// 挂在成员上等于把 yyjson 的类型写进公开契约，下次换内核就断。
static_assert(!has_raw_member<mjs::view>::value, "view 不该有 raw() 成员，用 detail::raw(v)");
static_assert(!has_raw_member<mjs::value_ref>::value, "value_ref 不该有 raw() 成员，用 detail::raw(r)");
static_assert(!has_raw_member<mjs::value>::value, "value 不该有 raw() 成员");
// 后门本身要真的存在，且只以 detail::raw 的形式存在（重载吃两种游标）
static_assert(std::is_same_v<decltype(mjs::detail::raw(std::declval<mjs::view>())), yyjson_val*>);
static_assert(std::is_same_v<decltype(mjs::detail::raw(std::declval<mjs::value_ref>())),
                             yyjson_mut_val*>);

// 随机访问索引：一个名字 mjs::index、三个接收者（view / value_ref / value），返回普通
// vector，不引入新的句柄类型，也不收 doc（doc 走 root()）。
static_assert(std::is_same_v<decltype(mjs::index(std::declval<mjs::view>())), std::vector<mjs::view>>,
              "mjs::index(view) 必须返回 std::vector<view>");
static_assert(std::is_same_v<decltype(mjs::index(std::declval<mjs::value_ref>())),
                             std::vector<mjs::value_ref>>, "mjs::index(value_ref) 必须返回 std::vector<value_ref>");
static_assert(std::is_same_v<decltype(mjs::index(std::declval<const mjs::value&>())),
                             std::vector<mjs::value_ref>>, "mjs::index(value) 必须返回 std::vector<value_ref>");
// "收哪些类型"用一条从实参类型推的探测（std::declval<From>() 依赖模板参数，才走 SFINAE）。
template <class From, class = void>
struct accepts_index : std::false_type {};
template <class From>
struct accepts_index<From, std::void_t<decltype(mjs::index(std::declval<From>()))>> : std::true_type {};
static_assert(accepts_index<mjs::view>::value && accepts_index<mjs::value_ref>::value &&
                  accepts_index<mjs::value>::value,
              "mjs::index 必须正好收 view / value_ref / value 三种句柄");
static_assert(!accepts_index<mjs::doc>::value, "mjs::index 不收 doc：写 mjs::index(d.root())");
static_assert(!accepts_index<int>::value && !accepts_index<std::string_view>::value,
              "mjs::index 只收三种句柄，不收裸值/字符串");

// valid() 是四个类型唯一的"我手里有没有文档"入口。doc 里曾有一个同名同义的 ok()，
// 那是两次拼写同一个意图，已删；value 曾完全没有这个入口，导致"解析失败"与"合法 null"
// 从外部无法区分（dump 都写 null，is_null 都为真），已补上。
static_assert(!has_ok_member<mjs::doc>::value, "doc 不该再有 ok()，只用 valid()");
static_assert(has_valid_member<mjs::doc>::value, "doc 必须有 valid()");
static_assert(has_valid_member<mjs::view>::value, "view 必须有 valid()");
static_assert(has_valid_member<mjs::value_ref>::value, "value_ref 必须有 valid()");
static_assert(has_valid_member<mjs::value>::value, "value 必须有 valid()：失败态必须能区分");

// 解析选项只有一个形状：doc 与 value 收同一个聚合体，两个开关不再各自变成位置参数。
// 这里同时钉住"聚合体、无隐式转换构造"—— 否则 parse(s, source_policy::keep) 会二义。
static_assert(std::is_aggregate_v<mjs::parse_opts>, "parse_opts 必须是聚合体（可写 {policy, cs}）");
static_assert(!std::is_convertible_v<mjs::source_policy, mjs::parse_opts>,
              "parse_opts 不能由 source_policy 隐式构造，否则 parse(s, sp) 与 parse(s, opts) 二义");
static_assert(!std::is_convertible_v<mjs::comments, mjs::parse_opts>, "parse_opts 不能由 comments 隐式构造");
static_assert(std::is_same_v<decltype(mjs::parse_opts{}.policy), mjs::source_policy>, "parse_opts::policy 类型");
static_assert(std::is_same_v<decltype(mjs::parse_opts{}.cs), mjs::comments>, "parse_opts::cs 类型");
static_assert(mjs::parse_opts{}.policy == mjs::source_policy::drop &&
              mjs::parse_opts{}.cs == mjs::comments::reject,
              "parse_opts 的默认值必须是 drop + reject（默认档 = 推荐用法）");
// 注释是能力不是风格：读侧写侧都要能开（1.0.0 之前 doc 开不了，是缺口）。
// 3.0.0 起两边的第二位置都只收 parse_opts：doc 的两个开关都有意义（policy 决定
// source() 能不能回放、cs 决定放不放注释），value 只取 cs（树在自己的 arena 里，
// 没有源文本）。只打开一个开关用 mjs::keep_source() / mjs::comments_on()。
static_assert(has_opts_parse<mjs::doc>::value, "doc::parse 要收 parse_opts（含 comments）");
static_assert(has_opts_parse<mjs::value>::value,
              "value::parse 要收 parse_opts（只取 cs，policy 被忽略是写在文档里的契约）");
// 本批新增的四条规则要自己一段探测宏（上面的 MJS_HAS 已经 #undef）
template <class T, class = void> struct MJS_HAS2_impl : std::false_type {};
#define MJS_HAS2(name, expr) \
  template <class T, class = void> struct name : std::false_type {}; \
  template <class T> struct name<T, std::void_t<decltype(expr)>> : std::true_type {}; \
  static_assert(true, "")
MJS_HAS2(has_parse_err_plain, T::parse(std::declval<std::string_view>(), std::declval<mjs::err&>()));
MJS_HAS2(has_reload_err_plain, std::declval<T&>().reload(std::declval<std::string_view>(), std::declval<mjs::err&>()));
MJS_HAS2(has_parse_err_sp, T::parse(std::declval<std::string_view>(), std::declval<mjs::err&>(),
                                   std::declval<mjs::source_policy>()));
MJS_HAS2(has_reload_err_sp, std::declval<T&>().reload(std::declval<std::string_view>(), std::declval<mjs::err&>(),
                                                     std::declval<mjs::source_policy>()));
MJS_HAS2(has_parse_badpos_sp, T::parse(std::declval<std::string_view>(), std::declval<mjs::err&>(),
                                      std::declval<size_t&>(), std::declval<mjs::source_policy>()));
MJS_HAS2(has_parse_opts4, T::parse(std::declval<std::string_view>(), std::declval<mjs::err&>(),
                                  std::declval<size_t&>(), std::declval<const mjs::parse_opts&>()));
// 3.0.0：第二位置按枚举写的便捷重载全部删除，一个位置只有 parse_opts 一个类型。
MJS_HAS2(has_parse_sp1, T::parse(std::declval<std::string_view>(), std::declval<mjs::source_policy>()));
MJS_HAS2(has_reload_sp1, std::declval<T&>().reload(std::declval<std::string_view>(),
                                                  std::declval<mjs::source_policy>()));
MJS_HAS2(has_parse_cs1, T::parse(std::declval<std::string_view>(), std::declval<mjs::comments>()));
MJS_HAS2(has_reload_cs1, std::declval<T&>().reload(std::declval<std::string_view>(),
                                                   std::declval<mjs::comments>()));
MJS_HAS2(has_i64, std::declval<const T&>().i64(std::declval<int64_t>()));
MJS_HAS2(has_u64, std::declval<const T&>().u64(std::declval<uint64_t>()));
MJS_HAS2(has_dbl, std::declval<const T&>().dbl(std::declval<double>()));
MJS_HAS2(has_bl, std::declval<const T&>().bl(std::declval<bool>()));
#undef MJS_HAS2
// 诊断形态只收结构体：带 err / bad_pos 的入口不再各复制一份 source_policy 简写，
// 否则"诊断 × 开关"就是 2×2 个名字（这曾经是 8 个重载的来源）。
static_assert(!has_parse_err_sp<mjs::doc>::value, "doc::parse(s, ec, sp) 不该存在：诊断形态收 parse_opts");
static_assert(!has_parse_sp1<mjs::doc>::value && !has_reload_sp1<mjs::doc>::value,
              "doc 的第二位置不该再收 source_policy：写 mjs::keep_source()");
static_assert(!has_parse_cs1<mjs::doc>::value && !has_parse_cs1<mjs::value>::value,
              "第二位置不该再收 comments：写 mjs::comments_on()");
static_assert(!has_reload_cs1<mjs::doc>::value && !has_reload_cs1<mjs::value>::value,
              "同上：reload 的第二位置也只收 parse_opts");
// 两个工厂必须正好等价于"只翻一个开关"，否则删掉便捷重载就是净损失。
static_assert(std::is_same_v<decltype(mjs::keep_source()), mjs::parse_opts> &&
              mjs::keep_source().policy == mjs::source_policy::keep &&
              mjs::keep_source().cs == mjs::comments::reject,
              "keep_source() == {keep, reject}");
static_assert(std::is_same_v<decltype(mjs::comments_on()), mjs::parse_opts> &&
              mjs::comments_on().cs == mjs::comments::allow &&
              mjs::comments_on().policy == mjs::source_policy::drop,
              "comments_on() == {drop, allow}");
static_assert(!has_reload_err_sp<mjs::doc>::value, "doc::reload(s, ec, sp) 不该存在：诊断形态收 parse_opts");
static_assert(!has_parse_badpos_sp<mjs::doc>::value, "doc::parse(s, ec, bp, sp) 不该存在：诊断形态收 parse_opts");
static_assert(has_parse_opts4<mjs::doc>::value, "doc::parse(s, ec, bp, opts) 必须有：唯一带偏移的入口");
static_assert(has_parse_err_plain<mjs::doc>::value && has_reload_err_plain<mjs::doc>::value,
              "doc::parse(s, ec) 与 doc::reload(s, ec) 必须保留：最常见的那一格不给简写就是倒退");


// 标量读取对外只有一个名字：as<T>(def)。i64/u64/dbl/bl 是四个类型各自的私有分支实现，
// 谁都不许把它们摆到公开面上（曾经 view 与 value_ref 各有一套私有拼法 i64 / i64_）。
static_assert(!has_i64<mjs::view>::value && !has_u64<mjs::view>::value && !has_dbl<mjs::view>::value &&
              !has_bl<mjs::view>::value, "view 不该公开 i64/u64/dbl/bl：公开名只有 as<T>()");
static_assert(!has_i64<mjs::value_ref>::value && !has_u64<mjs::value_ref>::value &&
              !has_dbl<mjs::value_ref>::value && !has_bl<mjs::value_ref>::value,
              "value_ref 不该公开 i64/u64/dbl/bl");
static_assert(!has_i64<mjs::value>::value && !has_u64<mjs::value>::value && !has_dbl<mjs::value>::value &&
              !has_bl<mjs::value>::value, "value 不该公开 i64/u64/dbl/bl");
static_assert(!has_i64<mjs::doc>::value && !has_u64<mjs::doc>::value, "doc 不该公开 i64/u64");

// const 的对象只能拿到只读句柄：写它必须是编译错误，不是运行期才炸，也不是悄悄改树。
static_assert(std::is_same_v<decltype(std::declval<const mjs::value&>()[std::declval<std::string_view>()]),
                             const mjs::value_ref>,
              "const value 的 [] 必须返回 const value_ref");
static_assert(std::is_same_v<decltype(std::declval<const mjs::value_ref&>()[size_t(0)]),
                             const mjs::value_ref>,
              "const value_ref 的 [] 必须返回 const value_ref");
static_assert(!std::is_assignable_v<
                  decltype(std::declval<const mjs::value&>()[std::declval<std::string_view>()]), int>,
              "const value 的 [] 结果不可赋值：const 对象不可写");
// to_value 的右值形态：移动而不是深拷贝
static_assert(std::is_same_v<decltype(std::declval<mjs::value&&>().to_value()), mjs::value>,
              "value::to_value() && 必须返回值（移动），不是 const&");

// 就地重解析与就地解析对称：parse_insitu 有，reload 侧就必须有 reload_insitu
static_assert(has_reload_insitu<mjs::doc>::value, "doc::reload_insitu 要有（与 parse_insitu 对称）");
static_assert(!has_reload_insitu<mjs::value>::value,
              "value 不该有 reload_insitu：树在自己的 arena 里，没有就地解析这回事");
// 写侧追加返回句柄：四个写动词（push_back / emplace_back / add / insert）同一套返回值，
// 否则 push_back(x) 之后还得再 v[v.size()-1] 查一次
static_assert(std::is_same_v<decltype(std::declval<mjs::value&>().push_back(1)), mjs::value_ref>,
              "value::push_back 必须返回 value_ref");
static_assert(std::is_same_v<decltype(std::declval<mjs::value_ref&>().push_back(1)), mjs::value_ref>,
              "value_ref::push_back 必须返回 value_ref");
static_assert(std::is_same_v<decltype(std::declval<mjs::value&>().push_back(std::declval<const mjs::value&>())),
                             mjs::value_ref>,
              "value::push_back(value) 也要返回 value_ref");

// path 只回答"编译成功了吗"：size/operator[]/token 都是内部遍历用的名字
template <class T, class = void> struct has_path_size : std::false_type {};
template <class T> struct has_path_size<T, std::void_t<decltype(std::declval<const T&>().size())>> : std::true_type {};
template <class T, class = void> struct has_path_empty : std::false_type {};
template <class T> struct has_path_empty<T, std::void_t<decltype(std::declval<const T&>().empty())>> : std::true_type {};
template <class T, class = void> struct has_path_index : std::false_type {};
template <class T> struct has_path_index<T, std::void_t<decltype(std::declval<const T&>()[size_t(0)])>> : std::true_type {};
template <class T, class = void> struct has_path_token : std::false_type {};
template <class T> struct has_path_token<T, std::void_t<typename T::token>> : std::true_type {};
// 遍历范围类型不该被调用方命名（私有嵌套 + auto 返回值）
template <class T, class = void> struct has_elements_t : std::false_type {};
template <class T> struct has_elements_t<T, std::void_t<typename T::elements_t>> : std::true_type {};
template <class T, class = void> struct has_items_t : std::false_type {};
template <class T> struct has_items_t<T, std::void_t<typename T::items_t>> : std::true_type {};
template <class T, class = void> struct has_citems_t : std::false_type {};
template <class T> struct has_citems_t<T, std::void_t<typename T::citems_t>> : std::true_type {};
template <class T, class = void> struct has_celements_t : std::false_type {};
template <class T> struct has_celements_t<T, std::void_t<typename T::celements_t>> : std::true_type {};

template <class T, class = void> struct has_parse_into : std::false_type {};
template <class T>
struct has_parse_into<T, std::void_t<decltype(T::parse_into(std::string_view{}, std::declval<mjs::value&>()))>>
    : std::true_type {};

// find 只属于 value：视图/doc 的 [] 本来就不插入，find 只是 [] 的重复
static_assert(has_eq_scalar<mjs::view>::value && has_eq_scalar<mjs::value>::value &&
                  has_eq_scalar<mjs::value_ref>::value,
              "三条值句柄都必须能和标量直接比，不许绕道 value");
static_assert(has_eq_null<mjs::view>::value && has_eq_null<mjs::value>::value &&
                  has_eq_null<mjs::value_ref>::value,
              "== nullptr 是「缺这个键 / 它是 null」的唯一写法，四层都得有");
static_assert(!has_eq_scalar<mjs::doc>::value && !has_eq_self<mjs::doc>::value,
              "doc 不该有 operator==：文档与文档要比就比 root()，doc 是生命周期容器不是值");
static_assert(!has_find_key<mjs::doc>::value, "doc 不该有 find");
static_assert(!has_find_key<mjs::view>::value, "view 不该有 find");
static_assert(has_find_key<mjs::value>::value, "value 必须有 find");
// 带默认值的 get / get_path 一律不存在：默认值只有一个机制 as<T>(def)
static_assert(!has_get_keydef<mjs::doc>::value, "doc 不该有 get(key, def)");
static_assert(!has_get_keydef<mjs::view>::value, "view 不该有 get(key, def)");
static_assert(!has_get_keydef<mjs::value>::value, "value 不该有 get(key, def)");
static_assert(!has_get_pathdef<mjs::doc>::value, "doc 不该有 get_path(p, def)");
static_assert(!has_get_pathdef<mjs::view>::value, "view 不该有 get_path(p, def)");
// 取值只有两条路：sv(def) 借一个 string_view、as<T>(def) 造一个值。
// 按类型命名的 as_int / as_uint / as_double / as_bool / str 是同一意图的第二拼写，已删。
static_assert(has_sv<mjs::view>::value && has_sv<mjs::doc>::value && has_sv<mjs::value>::value, "sv 三个类型都要有");
static_assert(has_as<mjs::view>::value && has_as<mjs::doc>::value && has_as<mjs::value>::value, "as<T> 三个类型都要有");
static_assert(!has_as_int<mjs::view>::value && !has_as_int<mjs::doc>::value && !has_as_int<mjs::value>::value, "as_int 已删");
static_assert(!has_as_uint<mjs::view>::value && !has_as_uint<mjs::doc>::value && !has_as_uint<mjs::value>::value, "as_uint 已删");
static_assert(!has_as_double<mjs::view>::value && !has_as_double<mjs::doc>::value && !has_as_double<mjs::value>::value, "as_double 已删");
static_assert(!has_as_bool<mjs::view>::value && !has_as_bool<mjs::doc>::value && !has_as_bool<mjs::value>::value, "as_bool 已删");
static_assert(!has_str<mjs::view>::value && !has_str<mjs::doc>::value && !has_str<mjs::value>::value, "str 已删");
// 序列化只有两种 sink：现成 string（最快）、任意 ostream（文件/套接字都覆盖）。
// FILE* sink 与 operator<< 都是 ostream 的第二拼写，已删。
static_assert(!has_file_sink<mjs::view>::value && !has_file_sink<mjs::doc>::value && !has_file_sink<mjs::value>::value, "FILE* sink 已删");
static_assert(has_string_sink<mjs::view>::value && has_string_sink<mjs::doc>::value && has_string_sink<mjs::value>::value, "string sink 三个类型都要有");
static_assert(has_ostream_sink<mjs::view>::value && has_ostream_sink<mjs::doc>::value && has_ostream_sink<mjs::value>::value, "ostream sink 三个类型都要有");
static_assert(has_cbuf_sink<mjs::view>::value && has_cbuf_sink<mjs::doc>::value &&
              has_cbuf_sink<mjs::value>::value && has_cbuf_sink<mjs::value_ref>::value,
              "四层都要有 dump_to(char*, cap)：这是 0 分配的出口，少一层用户就得先 dump 成 string");
static_assert(has_cbuf_sink_i<mjs::view>::value && has_cbuf_sink_i<mjs::doc>::value &&
              has_cbuf_sink_i<mjs::value>::value && has_cbuf_sink_i<mjs::value_ref>::value,
              "四层的 dump_to(char*, cap, indent) 都要在");
static_assert(has_dump_view_i<mjs::view>::value && has_dump_view_i<mjs::doc>::value &&
              has_dump_view_i<mjs::value>::value && has_dump_view_i<mjs::value_ref>::value,
              "四层都要有 dump_view(indent)");
static_assert(!has_shl<mjs::value>::value && !has_shl<mjs::view>::value, "value/view 不该有 operator<<（dump_to(os) 已是唯一出路）");
static_assert(!has_shr<mjs::value>::value, "value 不该有 operator>>（reload 已是唯一入口）");
// 解析入口在 doc 与 value 上完全对称：造新值 parse，覆盖自身 reload；不带 out 形参
static_assert(!has_parse_into<mjs::value>::value, "value::parse_into 已并入 reload");
// 往数组里"加一个"是两个意图：push_back(x) 追加一个已有的值；emplace_back() 先长一个空位、
// 把句柄交出来就地填。两个都要——只有前者时，建数组元素必须先造一份完整 value 再深拷
// （实测 18.6×）。带值调 emplace_back(x) 仍是第二拼写，保持不存在。
static_assert(!has_emplace_back<mjs::value>::value, "emplace_back(x) 不存在，值走 push_back");
static_assert(has_emplace_back0<mjs::value>::value && has_emplace_back0<mjs::value_ref>::value,
              "value/value_ref 都要有 emplace_back()");
// 物化只有一个入口，而且是成员：调用方手上只有句柄，成员能被补全提示看到。
// 三个类型同名词：view/doc 是"借 -> 造"，value 是"自身"，于是泛型代码三层通吃。
static_assert(has_to_value<mjs::view>::value && has_to_value<mjs::doc>::value &&
              has_to_value<mjs::value>::value, "view/doc/value 都要有 to_value()");
static_assert(std::is_same_v<decltype(std::declval<const mjs::value&>().to_value()), const mjs::value&>,
              "value::to_value() 必须返回自身引用（零成本），不能是拷贝");
// key(i) 没有配对的"按下标取值"，是半个 API；clear() 在三种 kind 上是三种意思 —— 都删
static_assert(!has_key_index<mjs::value>::value, "value::key(i) 已删");
// clear() 只有一个意思：把本节点承载的容器内容清空（数组 / 对象），标量不动。
static_assert(has_clear<mjs::value>::value && has_clear<mjs::value_ref>::value,
              "value/value_ref 都要有 clear()");
// 写口动词表：append(push_back / emplace_back)、insert(index, x)、add(key, x)（O(1) 追加不查重）、
// erase(key) / erase(index)、clear、merge_patch（RFC 7396）、update（成员并入）—— 一个意图一种拼写
static_assert(has_add<mjs::value>::value && has_add<mjs::value_ref>::value, "add(key, x) 两个写类型都要有");
static_assert(has_insert<mjs::value>::value && has_insert<mjs::value_ref>::value, "insert(index, x) 要有");
static_assert(has_erase_index<mjs::value>::value && has_erase_index<mjs::value_ref>::value, "erase(index) 要有");
static_assert(has_merge_patch<mjs::value>::value && has_merge_patch<mjs::value_ref>::value,
              "merge_patch 要有：REST 的 PATCH 语义不能靠用户自己写递归");
// dump 有四个出口、语义各不同：dump() 造一份、dump_to(string&) 复用容量、dump_to(char*,cap) 零分配、
// dump_view() 零拷贝。四层（view/doc/value/value_ref）都要有 dump_view。
static_assert(has_dump_view<mjs::view>::value && has_dump_view<mjs::doc>::value &&
              has_dump_view<mjs::value>::value && has_dump_view<mjs::value_ref>::value,
              "dump_view 四层都要有");
// path 的公开面只剩构造 + valid()/operator bool
static_assert(!has_path_size<mjs::path>::value, "path::size() 已删");
static_assert(!has_path_empty<mjs::path>::value, "path::empty() 已删");
static_assert(!has_path_index<mjs::path>::value, "path::operator[] 已删");
static_assert(!has_path_token<mjs::path>::value, "path::token 已内部化");
// 六个遍历范围类型都不该被命名
static_assert(!has_elements_t<mjs::view>::value && !has_items_t<mjs::view>::value, "view 的范围类型已内部化");
static_assert(!has_elements_t<mjs::value>::value && !has_items_t<mjs::value>::value &&
              !has_citems_t<mjs::value>::value && !has_celements_t<mjs::value>::value,
              "value 的范围类型已内部化");

// ============================================================================
//  三层同义面：doc / view / value 上都支持的操作必须同名同义存在，
//  少一处就等于"同一行代码换掉接收者就编不过或答案不同"。
// ============================================================================
#define MJS_HAS(NAME, EXPR)                                         \
  template <class T, class = void> struct NAME : std::false_type {}; \
  template <class T>                                                \
  struct NAME<T, std::void_t<decltype(EXPR)>> : std::true_type {}
#define MJS_ALL_THREE(NAME)                                                          \
  static_assert(NAME<mjs::view>::value, "view 缺 " #NAME);                            \
  static_assert(NAME<mjs::doc>::value, "doc 缺 " #NAME);                              \
  static_assert(NAME<mjs::value>::value, "value 缺 " #NAME)

MJS_HAS(sy_type, std::declval<const T&>().type());
MJS_HAS(sy_is_number, std::declval<const T&>().is_number());
MJS_HAS(sy_is_structured, std::declval<const T&>().is_structured());
MJS_HAS(sy_size, std::declval<const T&>().size());
MJS_HAS(sy_empty, std::declval<const T&>().empty());
MJS_HAS(sy_contains, std::declval<const T&>().contains(std::declval<std::string_view>()));
MJS_HAS(sy_index_key, std::declval<const T&>()[std::declval<std::string_view>()]);
MJS_HAS(sy_index_pos, std::declval<const T&>()[size_t(0)]);
MJS_HAS(sy_get_ec, std::declval<const T&>().get(std::declval<std::string_view>(), std::declval<mjs::err&>()));
MJS_HAS(sy_find_path_sv, std::declval<const T&>().find_path(std::declval<std::string_view>()));
MJS_HAS(sy_get_path_ec, std::declval<const T&>().get_path(std::declval<std::string_view>(), std::declval<mjs::err&>()));
MJS_HAS(sy_elements, std::declval<const T&>().elements());
MJS_HAS(sy_items, std::declval<const T&>().items());
MJS_HAS(sy_dump_indent, std::declval<const T&>().dump(2));
MJS_HAS(sy_dump_to_string, std::declval<const T&>().dump_to(std::declval<std::string&>()));
MJS_HAS(sy_to_value, std::declval<const T&>().to_value());
MJS_HAS(sy_elements_size, std::declval<const T&>().elements().size());
MJS_HAS(sy_items_empty, std::declval<const T&>().items().empty());
MJS_HAS(sy_valid, std::declval<const T&>().valid());

MJS_ALL_THREE(sy_type);
MJS_ALL_THREE(sy_is_number);
MJS_ALL_THREE(sy_is_structured);
MJS_ALL_THREE(sy_size);
MJS_ALL_THREE(sy_empty);
MJS_ALL_THREE(sy_contains);
MJS_ALL_THREE(sy_index_key);
MJS_ALL_THREE(sy_index_pos);
MJS_ALL_THREE(sy_get_ec);
MJS_ALL_THREE(sy_find_path_sv);
MJS_ALL_THREE(sy_get_path_ec);
MJS_ALL_THREE(sy_elements);
MJS_ALL_THREE(sy_items);
MJS_ALL_THREE(sy_dump_indent);
MJS_ALL_THREE(sy_dump_to_string);
MJS_ALL_THREE(sy_to_value);
MJS_ALL_THREE(sy_elements_size);   // 遍历范围自己回答 size()/empty()，三层同形
MJS_ALL_THREE(sy_items_empty);
// 四个类型都有 valid()，语义统一为"我手里有没有一份文档"，不是"值是不是 null"。
// value 一度被定为"必须缺"：理由是 null 是合法 JSON。但那样一来 parse 失败交回的
// 默认构造 value 与合法 "null" 文档从外部不可区分（is_null 都为真、dump 都写 null），
// 失败态变成静默的。所以改为必须有，并在下面第 14 段把它钉死。
static_assert(sy_valid<mjs::view>::value && sy_valid<mjs::doc>::value, "view/doc 必须有 valid()");
static_assert(sy_valid<mjs::value>::value, "value 必须有 valid()：否则失败态无法区分");
#undef MJS_ALL_THREE
#undef MJS_HAS

int main() {
  std::printf("api_gate：命名契约\n");

  // ---- 1. 路径绝不嗅探 ------------------------------------------------
  const mjs::doc d = mjs::doc::parse(R"({"a.b":1,"a":{"b":2},"s":"hello","n":-3,"f":1.5,"t":[1,2]})");
  ck(d["a.b"].as<int64_t>() == 1, "d[\"a.b\"] 取字面键，不是路径");
  ck(d.find_path("a.b").as<int64_t>() == 2, "find_path(\"a.b\") 才走路径");
  ck(!d.find_path("a.zz").valid(), "find_path 死路给无效视图");
  const mjs::path p("a.b");
  ck(d.find_path(p).as<int64_t>() == 2, "预编译 path 走 find_path");

  // ---- 2. 取值两条路：sv() 借、as<T>(def) 造 --------------------------
  ck(d["s"].sv() == "hello", "sv() 借一个 string_view");
  ck(d["s"].as<std::string>() == "hello", "as<std::string>() 造一个 string");
  ck(d["zz"].sv() == "", "缺键 sv() 给空");
  ck(d["zz"].as<std::string>("D") == "D", "缺键 as<string>(def) 给 def");
  ck(d["n"].as<int>() == -3 && d["n"].as<int64_t>() == -3, "as<int> 与 as<int64_t> 同值");
  ck(d["n"].as<int64_t>(-1) == -3 && d["zz"].as<int64_t>(-1) == -1, "缺省只需 as<T>(def)");
  ck(d.find_path("a.b").as<int64_t>(-1) == 2 && d.find_path("a.zz").as<int64_t>(-1) == -1, "路径缺省也只需 as<T>(def)");
  ck(d["f"].as<double>() == 1.5, "as<double>");
  ck(d["n"].as<double>() == -3.0, "as<double> 跨整数（判定从严、取值放宽）");
  ck(d["s"].as<bool>() == false, "as<bool> 类型不符给 false");

  // ---- 3. 三种意图三种拼写：给默认 / 给无效 / 给原因 -------------------
  mjs::err ec = mjs::err::ok;
  ck(d.get("n", ec).as<int64_t>() == -3 && ec == mjs::err::ok, "doc::get(key,ec) 命中");
  ck(!d.get("zz", ec) && ec == mjs::err::no_such_key, "doc::get(key,ec) 缺键");
  ck(!d["s"].get("n", ec) && ec == mjs::err::type_mismatch, "view::get(key,ec) 非对象");
  ck(d.get_path("a.b", ec).as<int64_t>() == 2 && ec == mjs::err::ok, "get_path(sv,ec) 命中");
  ck(d.root().get_path(p, ec).as<int64_t>() == 2 && ec == mjs::err::ok, "get_path(path,ec) 与 doc 同义");

  // ---- 4. 每个错误码都能被真实产出，且与 err_name 同名 ------------------
  ck(!d.get_path("a.zz", ec) && ec == mjs::err::no_such_key, "路径缺键 -> no_such_key");
  ck(!d.get_path("t[9]", ec) && ec == mjs::err::no_such_index, "下标越界 -> no_such_index");
  ck(!d.get_path("s.x", ec) && ec == mjs::err::type_mismatch, "中途撞上标量 -> type_mismatch");
  ck(!d.get_path("a..b", ec) && ec == mjs::err::bad_path, "路径写错 -> bad_path");
  ck(!mjs::doc::parse("{oops", ec) && ec == mjs::err::bad_syntax, "语法错 -> bad_syntax");
  ck(d.get_path("a.b", ec) && ec == mjs::err::ok, "命中 -> ok");
  for (int i = 0; i <= int(mjs::err::bad_syntax); ++i) {
    const mjs::err e = static_cast<mjs::err>(i);
    ck(std::strcmp(mjs::err_name(e), "?") != 0, "每个错误码都有名字");
  }

  // ---- 5. size()/empty() 跨类型同答案 ---------------------------------
  const mjs::value v = d.root().to_value();
  ck(d["s"].size() == 0 && v["s"].size() == 0, "字符串 size 在两侧都是 0");
  ck(d["s"].empty() == v["s"].empty(), "字符串 empty 在两侧同答案");
  ck(d["s"].sv().size() == 5, "字符串长度走 sv().size()");
  ck(d.size() == v.size() && d.size() == 6, "对象 size 在两侧一致");
  ck(d.empty() == v.empty(), "对象 empty 在两侧一致");

  // ---- 6. is_* 与 kind 一一对应，两侧同集 ------------------------------
  ck(d.is_null() == false && d["n"].is_int() && !d["n"].is_uint(), "负整数是 integer");
  ck(d["f"].is_double() && !d["f"].is_int(), "小数是 real");
  ck(d["s"].is_string() && !d["s"].is_structured(), "字符串不是结构化");
  ck(d["a"].is_structured() && d["a"].is_object(), "对象是结构化");
  const mjs::doc du = mjs::doc::parse(R"({"big":18446744073709551615})");
  ck(du["big"].is_uint() && !du["big"].is_int(), "超 int64 才是 uinteger");
  ck(du["big"].as<uint64_t>() == 18446744073709551615ull, "as<uint64_t> 取到原值");
  ck(d["n"].is_number() == v["n"].is_number() && d["n"].is_int() == v["n"].is_int(), "is_number/is_int 两侧一致");
  ck(d["f"].is_double() == v["f"].is_double(), "is_double 两侧一致");
  ck(d.root().is_object() == v.is_object() && d.root().is_structured() == v.is_structured(), "is_object/is_structured 两侧一致");

  // ---- 7. 序列化：一个签名、两种 sink，内容必须一致 ---------------------
  ck(d.dump() == d.dump(-1) && d.root().dump() == d.root().dump(-1), "dump() 与 dump(-1) 同内容");
  std::string s1;
  std::ostringstream os1;
  d.dump_to(s1, -1);
  d.dump_to(os1, -1);
  ck(!s1.empty() && os1.str() == s1, "doc::dump_to 两种 sink 同内容");
  std::string s2, s3;
  std::ostringstream os2, os3;
  d.root().dump_to(s2, 2);
  d.root().dump_to(os2, 2);
  v.dump_to(s3, 2);
  v.dump_to(os3, 2);
  ck(os2.str() == s2 && os3.str() == s3 && s2 == s3, "view/value 的两种 sink 同内容且彼此一致");

  // ---- 8. 缺键的指针 / 原因：value 侧 get 与 get_path 分开 --------------
  ck(v.get("n", ec) && ec == mjs::err::ok, "value::get(key,ec) 命中");
  ck(!v.get("zz", ec) && ec == mjs::err::no_such_key, "value::get(key,ec) 缺键");
  const mjs::value nonobj;
  ck(!nonobj.get("x", ec) && ec == mjs::err::type_mismatch, "value::get(key,ec) 非对象");
  ck(v.get_path("a.b", ec) && ec == mjs::err::ok && v.get_path("a.b", ec).as<int64_t>() == 2, "value::get_path 命中");
  ck(!v.get_path("a.zz", ec).valid() && ec == mjs::err::no_such_key, "value::get_path 缺键");
  ck(!v.get_path("t[9]", ec).valid() && ec == mjs::err::no_such_index, "value::get_path 越界");
  ck(!v.get_path("n.x", ec).valid() && ec == mjs::err::type_mismatch, "value::get_path 撞标量");
  ck(!v.get_path("a..b", ec).valid() && ec == mjs::err::bad_path, "value::get_path 路径写错");

  // ---- 9. find / find_path 在 value 上也分开 --------------------------
  ck(v.find("a.b").valid() && v.find("a.b").as<int64_t>() == 1, "value::find 键语义");
  ck(v.find_path("a.b").valid() && v.find_path("a.b").as<int64_t>() == 2, "value::find_path 路径语义");
  ck(!v.find_path("a.zz").valid(), "value::find_path 死路给 nullptr");
  ck(!v.find("zz").valid(), "value::find 缺键给 nullptr");

  // ---- 10. 物化只有一条路：成员 to_value() ----------------------------
  ck(d.to_value() == v, "doc::to_value() 与 root().to_value() 同答案");
  ck(!d.find_path("a.zz").to_value().valid() &&
     d.find_path("a.zz").to_value().type() == mjs::kind::invalid,
     "无效视图物化成 invalid（插进容器时才被规约成 null）");
  ck(d["t"].to_value().size() == 2 && d["t"].to_value()[1].as<int64_t>() == 2, "数组物化逐元素拷贝");
  // path 只回答一个问题：编译成功了吗。空源码合法（表示根），无效源码才 valid()==false
  ck(mjs::path().valid() && mjs::path("$").valid() && mjs::path("a.b[2]").valid(), "合法 path 都 valid");
  ck(!mjs::path("a..b").valid() && !mjs::path("a[2").valid() && !mjs::path("a[x]").valid(), "写错的 path 一律 invalid");

  // ---- 11. 工厂 / 构造 / 比较：不留第二拼写 ---------------------------
  ck(mjs::value::empty_array().is_array() && mjs::value::empty_array().empty(), "empty_array");
  ck(mjs::value::empty_object().is_object() && mjs::value::empty_object().empty(), "empty_object");
  ck(mjs::value(1.5f).is_double() && mjs::value(1.5f).as<double>() == double(1.5f), "float 由 double 隐式提升，不需要独立重载");
  ck(mjs::value(5) == 5 && mjs::value("s") == "s" && mjs::value(true) == true, "与原生类型比较走隐式构造，不需要 operator==(T)");
  mjs::value arr = mjs::value::empty_array();
  arr.push_back(1);
  arr.push_back(mjs::value("x"));
  ck(arr.size() == 2 && arr[1].as<std::string>() == "x", "push_back 是唯一追加拼写");

  // ---- 12. 解析入口在 doc 与 value 上完全对称 -------------------------
  //   造新值：parse(s) / parse(s, ec)；覆盖自身：reload(s) / reload(s, ec)
  const mjs::value withc = mjs::value::parse(R"({"a":1, /*c*/ "b":2})", mjs::comments_on());
  ck(withc.is_object() && withc.size() == 2, "comments::allow");
  ck(!mjs::value::parse(R"({"a":1} // x)").is_object(), "默认拒绝注释");
  ec = mjs::err::ok;
  ck(!mjs::value::parse("{oops", ec).is_object() && ec == mjs::err::bad_syntax, "value::parse(s,ec)");
  mjs::value reuse = mjs::value::parse("[9]");
  ck(reuse.reload(R"({"k":1})") && reuse["k"].as<int64_t>() == 1, "value::reload 覆盖自身");
  ec = mjs::err::ok;
  ck(!reuse.reload("{oops", ec) && ec == mjs::err::bad_syntax && reuse["k"].as<int64_t>() == 1, "value::reload 失败时内容不变");

  mjs::doc adopted = mjs::doc::adopt(std::string(R"({"k":7})"));
  ck(adopted.valid() && adopted["k"].as<int64_t>() == 7 && adopted.source().size() == 7, "doc::adopt 接管缓冲（doc 独有：只有它持有缓冲）");
  mjs::doc reused;
  ck(reused.reload(R"({"k":1})") && reused["k"].as<int64_t>() == 1, "doc::reload 复用 parser");
  ec = mjs::err::ok;
  ck(!reused.reload("{oops", ec) && ec == mjs::err::bad_syntax, "doc::reload(s,ec) 给 bad_syntax");
  ck(reused.reload(R"({"k":2})", ec) && ec == mjs::err::ok, "doc::reload(s,ec) 给 ok");

  // ---- 12b. 三层同义面：同一份文档、同一条路径，三种接收者给出同一个答案 ----
  {
    const mjs::doc td = mjs::doc::parse(R"({"k":[1,{"z":2}],"s":"txt","n":-3,"nil":null})");
    const mjs::view tv = td.root();
    const mjs::value tval = td.to_value();
    ck(td["s"].sv() == tv["s"].sv() && tv["s"].sv() == tval["s"].sv(), "三层 sv() 同值");
    ck(td["n"].as<int64_t>() == tv["n"].as<int64_t>() && tv["n"].as<int64_t>() == tval["n"].as<int64_t>(),
       "三层 as<T> 同值");
    ck(td["k"][1]["z"].as<int64_t>() == 2 && tv["k"][1]["z"].as<int64_t>() == 2 &&
           tval["k"][1]["z"].as<int64_t>() == 2, "三层嵌套下沉同值");
    ck(td.dump() == tv.dump() && tv.dump() == tval.dump(), "三层 dump() 逐字节一致");
    ck(td.dump(2) == tval.dump(2), "三层 dump(indent) 逐字节一致");
    ck(td.size() == tval.size() && td.contains("k") == tval.contains("k"), "三层 size()/contains() 一致");
    ck(td.find_path("k[1].z").as<int64_t>() == tval.find_path("k[1].z").as<int64_t>(), "三层 find_path 同值");
    // 物化：三层同一个动词，结果可互换
    ck(td.to_value().dump() == tv.to_value().dump() && tv.to_value().dump() == tval.to_value().dump(),
       "三层 to_value() 结果一致（value 上返回自身）");
    // 读单键永不插入：view/doc 与 const value 上都要保持 size 不变
    const mjs::value& cval = tval;
    const std::size_t before = cval.size();
    ck(!tv["zz"].valid(), "view 读缺失给无效视图");
    ck(!td["zz"].valid(), "doc 读缺失给无效视图");
    ck(!cval["zz"].valid() && cval["zz"].type() == mjs::kind::invalid, "const value 读缺失给无效引用");
    ck(cval.size() == before, "const value 上 operator[] 绝不插入");
    // 写只在非 const value 上发生，且是同一个运算符
    mjs::value& mval = const_cast<mjs::value&>(tval);
    mval["zz"] = 1;
    ck(mval.size() == before + 1 && mval["zz"].as<int64_t>() == 1, "非 const value 的 operator[] 才插入");
  }

  // ---- 13. 默认源策略：drop 是默认，has_source() 是唯一的查询入口 -------
  {
    const std::string body = R"({"a":[1,2],"b":"x"})";
    auto dflt = mjs::doc::parse(body);
    ck(!dflt.has_source() && dflt.source().empty(), "doc::parse 默认 = drop（不回放原文）");
    ck(dflt.dump() == body, "默认 drop 仍然能原样写回");
    auto kept = mjs::doc::parse(body, mjs::keep_source());
    ck(kept.has_source() && kept.source() == body, "keep 才回放原文");
    ck(!mjs::doc::parse(body).has_source(), "显式 drop 不回放原文");

    // 只读算法必须对 view 和 value_ref 都能实例化，并给出同一个答案：
    // 这样"同一段只读代码吃两种句柄"是被断言保证的，而不是靠巧合。
    auto d = mjs::doc::parse(body);
    auto v = d.to_value();
    const auto rv = read_probe(d["a"]);          // view（同一节点）
    const auto rr = read_probe(v["a"]);          // value_ref
    ck(rv == rr, "同一段只读算法对 view 与 value_ref 结果一致");
    auto sub = mjs::doc::parse("[1,2,3]");
    ck(read_probe(sub.root()) == read_probe(sub.to_value()), "同一段只读算法对 view 与 value 结果一致");
  }

  // ---- 14. value 的失败态必须可区分：valid() 区分"解析失败"与"合法 null" ----
  {
    auto bad = mjs::value::parse("not json");
    auto nul = mjs::value::parse("null");
    ck(!bad.valid(), "解析失败 → valid() 为假");
    ck(nul.valid(), "合法 null → valid() 为真");
    ck(bad.type() == mjs::kind::invalid, "解析失败 → kind::invalid");
    ck(nul.type() == mjs::kind::null, "合法 null → kind::null（2.0.0 起类型能区分）");
    ck(bad.dump() == "null" && nul.dump() == "null", "两者 dump 都是 null：这正是需要 valid() 的原因");
    mjs::err ec{};
    auto bad2 = mjs::value::parse("not json", ec);
    ck(ec == mjs::err::bad_syntax && !bad2.valid(), "错误码路径同样给 valid()==false");
    auto good = mjs::value::parse(R"({"a":1})");
    ck(good.valid(), "成功解析 → valid() 为真");
  }

  // ---- 16. mjs::index：把数组摊平成 vector，语义与 elements() 完全一致 ----
  {
    auto d = mjs::doc::parse(R"({"items":[{"id":1},{"id":2},{"id":3}],"n":7})");
    auto ix = mjs::index(d["items"]);
    ck(ix.size() == 3, "只读：索引长度 = 数组长度");
    ck(ix[0]["id"].as<int>() == 1 && ix[2]["id"].as<int>() == 3, "只读：索引按下标命中同一个节点");
    ck(mjs::index(d["n"]).empty(), "非数组 → 空 vector（与 elements() 对非数组给空范围一致）");
    ck(mjs::index(d["nope"]).empty(), "不存在的键 → 空 vector");

    mjs::value v = mjs::value::empty_array();
    v.push_back(10);
    v.push_back(20);
    v.push_back(30);
    auto mi = mjs::index(v);
    ck(mi.size() == 3 && mi[1].as<int>() == 20, "可变：索引指向原节点");
    mi[1] = 99;
    ck(v[1].as<int>() == 99, "可变：写索引里的句柄就是写原节点");
    v.push_back(40);
    ck(mi.size() == 3 && mi[2].as<int>() == 30, "可变：追加不会让索引失效");
    mjs::value obj = mjs::value::empty_object();
    obj.add("a", 1);
    ck(mjs::index(obj).empty(), "可变对象 → 空 vector");

    auto big = mjs::doc::parse(R"([0,1,2,3,4,5,6,7,8,9])");
    auto bi = mjs::index(big.root());
    bool same = bi.size() == 10;
    int k = 0;
    for (mjs::view e : big.root().elements()) same = same && (bi[k++].as<int>() == e.as<int>());
    ck(same && k == 10, "索引与 elements() 逐元素一致");
  }

  // ---- 15. 版本号 -----------------------------------------------------
  ck(std::strcmp(MINIJSON_VERSION_STRING, "3.1.0") == 0, "版本 3.1.0");

  if (g_bad == 0) {
    std::printf("api_gate 全部通过\n");
    return 0;
  }
  std::printf("api_gate 失败 %d 项\n", g_bad);
  return 1;
}
