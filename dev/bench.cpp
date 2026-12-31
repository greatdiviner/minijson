// 三方对比：minijson(view 只读层) / minijson(jv 可写层) / 裸 simdjson / nlohmann
#include "minijson.h"
#if __has_include(<nlohmann/json.hpp>)
#include <nlohmann/json.hpp>
#define MJ_HAVE_NLOHMANN 1
#else
#define MJ_HAVE_NLOHMANN 0
#endif
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
using namespace simdjson;
#if MJ_HAVE_NLOHMANN
using njson = nlohmann::json;
#endif

static std::string slurp(const char* p){ FILE* f=fopen(p,"rb"); std::string s; char b[1<<16]; size_t n; while((n=fread(b,1,sizeof b,f))>0) s.append(b,n); fclose(f); return s; }
template<class F> double best(int iters,F&&f){ double b=1e9; for(int i=0;i<iters;i++){ auto t0=std::chrono::steady_clock::now(); f(); auto t1=std::chrono::steady_clock::now(); double ms=std::chrono::duration<double,std::milli>(t1-t0).count(); if(ms<b)b=ms;} return b; }
volatile long long g_sink = 0;

int main(int argc, char** argv){
  std::string s = slurp(argv[1]);
  const char* key = argv[2];
  const int N = argc > 3 ? atoi(argv[3]) : 40;
  const double mb = double(s.size()) / 1e6;

  // 1. 纯解析
  auto t_sj_p = best(N,[&]{ padded_string pad(s); dom::parser p; dom::element e; (void)!p.parse(pad).get(e); });
  auto t_mj_p = best(N,[&]{ auto d = mjs::doc::parse(s); g_sink += d ? 1 : 0; });
  auto t_jv_p = best(N,[&]{ mjs::jv v; if(mjs::jv::try_parse(s, v)) g_sink += 1; });
  double t_nl_p = 0;
#if MJ_HAVE_NLOHMANN
  t_nl_p = best(N,[&]{ auto j = njson::parse(s); g_sink += j.is_array() ? 1 : 0; });
#endif

  // 2. 解析 + 遍历取数值字段
  auto t_sj_i = best(N,[&]{ padded_string pad(s); dom::parser p; dom::element e; if(p.parse(pad).get(e)) return;
    dom::array a; if(e[key].get_array().get(a)) return; long long sum=0;
    for(auto el : a){ int64_t v; if(!el["id"].get_int64().get(v)) sum+=v; } g_sink += sum; });
  auto t_mj_i = best(N,[&]{ auto d = mjs::doc::parse(s); if(!d) return; long long sum=0;
    for(auto v : d[key].items()) if (v.contains("id")) sum += v["id"].as_int(); g_sink += sum; });
  auto t_jv_i = best(N,[&]{ mjs::jv j; if(!mjs::jv::try_parse(s, j)) return; long long sum=0;
    if(!j[key].is_array()) return; for(auto& v : j[key].array_items()){ const mjs::jv* it=v.find("id"); if(it) sum += it->get<int64_t>(); } g_sink += sum; });
  double t_nl_i = 0;
#if MJ_HAVE_NLOHMANN
  t_nl_i = best(N,[&]{ auto j = njson::parse(s); long long sum=0;
    for(auto& v : j[key]){ if(!v.is_object()) continue; auto it=v.find("id"); if(it!=v.end()) sum += it->get<int64_t>(); } g_sink += sum; });
#endif

  // 3. 解析 + 遍历取字符串字段
  auto t_sj_s = best(N,[&]{ padded_string pad(s); dom::parser p; dom::element e; if(p.parse(pad).get(e)) return;
    dom::array a; if(e[key].get_array().get(a)) return; size_t t=0;
    for(auto el : a){ std::string_view sv; if(!el["text"].get_string().get(sv)) t+=sv.size(); } g_sink += (long long)t; });
  auto t_mj_s = best(N,[&]{ auto d = mjs::doc::parse(s); if(!d) return; size_t t=0;
    for(auto v : d[key].items()) if (v.contains("text")) t += v["text"].sv().size(); g_sink += (long long)t; });
  auto t_jv_s = best(N,[&]{ mjs::jv j; if(!mjs::jv::try_parse(s, j)) return; size_t t=0;
    if(!j[key].is_array()) return; for(auto& v : j[key].array_items()){ const mjs::jv* it=v.find("text"); if(it && it->is_string()) t += it->get<std::string_view>().size(); } g_sink += (long long)t; });
  double t_nl_s = 0;
#if MJ_HAVE_NLOHMANN
  t_nl_s = best(N,[&]{ auto j = njson::parse(s); size_t t=0;
    for(auto& v : j[key]){ if(!v.is_object()) continue; auto it=v.find("text"); if(it!=v.end() && it->is_string()) t += it->get_ref<const std::string&>().size(); } g_sink += (long long)t; });
#endif

  // 4. 序列化
  auto mj_doc = mjs::doc::parse(s);
  auto mj_jv  = mjs::jv::parse(s);
#if MJ_HAVE_NLOHMANN
  auto nl_j   = njson::parse(s);
#endif
  auto t_mj_d = best(N,[&]{ std::string o = mj_doc.dump(); g_sink += (long long)o.size(); });
  auto t_jv_d = best(N,[&]{ std::string o = mj_jv.dump(); g_sink += (long long)o.size(); });
  double t_nl_d = 0;
#if MJ_HAVE_NLOHMANN
  t_nl_d = best(N,[&]{ auto o = nl_j.dump(); g_sink += (long long)o.size(); });
#endif

  auto gb=[](double ms,double m){ return m/ms*1000.0; };
  printf("== %s  %.2f MB ==\n", argv[1], mb);
  printf("%-18s %9s %9s %9s %9s %11s %11s %8s\n","场景","view","jv","simdjson","nlohmann","view GB/s","nl GB/s","view/nl");
  printf("%-18s %9.4f %9.4f %9.4f %9.4f %11.2f %11.2f %7.1fx\n","parse", t_mj_p,t_jv_p,t_sj_p,t_nl_p, gb(t_mj_p,mb), gb(t_nl_p,mb), t_nl_p/t_mj_p);
  printf("%-18s %9.4f %9.4f %9.4f %9.4f\n","parse+遍历数值", t_mj_i,t_jv_i,t_sj_i,t_nl_i);
  printf("%-18s %9.4f %9.4f %9.4f %9.4f\n","parse+遍历字符串", t_mj_s,t_jv_s,t_sj_s,t_nl_s);
  printf("%-18s %9.4f %9.4f %9s %9.4f\n","序列化", t_mj_d,t_jv_d,"-",t_nl_d);
  printf("view 相对裸 simdjson: parse %+.2f%%  遍历数值 %+.2f%%  遍历字符串 %+.2f%%\n",
    100.0*(t_mj_p/t_sj_p-1), 100.0*(t_mj_i/t_sj_i-1), 100.0*(t_mj_s/t_sj_s-1));
  return 0;
}
