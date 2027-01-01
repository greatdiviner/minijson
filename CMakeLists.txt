# minijson —— 单头 JSON 库的 CMake 入口
#
# 三条用法，按需要挑一条：
#   add_subdirectory(minijson)              # 源码内嵌
#   find_package(minijson CONFIG REQUIRED)  # 已安装
#   g++ -I. -Ithird_party/yyjson ...        # 完全不用 CMake，直接编译
#
# 消费方只需要链接一个目标：minijson::minijson
#   target_link_libraries(app PRIVATE minijson::minijson)
# 它同时带来 include 路径、C++ 标准下限，以及随仓库附带的 yyjson 内核实现。
cmake_minimum_required(VERSION 3.16)

# 版本单一来源：从 minijson.h 里的宏读，不在这里再写一遍数字
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/minijson.h" _mj_version_lines
     REGEX "^#define MINIJSON_VERSION_(MAJOR|MINOR|PATCH) ")
foreach(_part MAJOR MINOR PATCH)
  foreach(_line IN LISTS _mj_version_lines)
    if(_line MATCHES "#define MINIJSON_VERSION_${_part} +([0-9]+)")
      set(MINIJSON_VERSION_${_part} "${CMAKE_MATCH_1}")
    endif()
  endforeach()
endforeach()
# 用 "" 判空而不是 NOT：版本号可能是 0，而 CMake 把 "0" 当假值
if(MINIJSON_VERSION_MAJOR STREQUAL "" OR MINIJSON_VERSION_MINOR STREQUAL ""
   OR MINIJSON_VERSION_PATCH STREQUAL "")
  message(FATAL_ERROR "无法从 minijson.h 解析出 MINIJSON_VERSION_* 宏")
endif()

project(minijson
        VERSION ${MINIJSON_VERSION_MAJOR}.${MINIJSON_VERSION_MINOR}.${MINIJSON_VERSION_PATCH}
        DESCRIPTION "Single-header JSON: yyjson-speed parse and write, nlohmann-style API"
        HOMEPAGE_URL "https://github.com/greatdiviner/minijson"
        LANGUAGES C CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(MINIJSON_IS_TOP_LEVEL ON)
else()
  set(MINIJSON_IS_TOP_LEVEL OFF)
endif()

option(MINIJSON_BUILD_TESTS "构建门禁程序（view_gate / value_gate / api_gate）与基准程序" ${MINIJSON_IS_TOP_LEVEL})
option(MINIJSON_USE_VENDORED_YYJSON "编译并链接仓库内附带的 yyjson 内核；关闭时由调用方提供 yyjson 实现" ON)
option(MINIJSON_USE_VENDORED_SIMDJSON "仅基准用：编译仓库内附带的 simdjson（对比列，不是库依赖）" ON)

# ---------------------------------------------------------------------------
#  唯一的公开头
# ---------------------------------------------------------------------------
add_library(minijson INTERFACE)
add_library(minijson::minijson ALIAS minijson)
target_include_directories(minijson INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
  $<INSTALL_INTERFACE:include>)
# 头本身只需要 C++17；基准程序用 23，但那是它的选择，不该变成消费方的负担
target_compile_features(minijson INTERFACE cxx_std_17)

# ---------------------------------------------------------------------------
#  yyjson 内核：解析与写出的实现，必须被编译一次（头只声明）
# ---------------------------------------------------------------------------
if(MINIJSON_USE_VENDORED_YYJSON)
  add_library(minijson_yyjson STATIC third_party/yyjson/yyjson.c)
  add_library(minijson::yyjson ALIAS minijson_yyjson)
  target_include_directories(minijson_yyjson
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/yyjson>
           $<INSTALL_INTERFACE:include>)
  set_target_properties(minijson_yyjson PROPERTIES
    C_STANDARD 99
    POSITION_INDEPENDENT_CODE ON)
  if(MSVC)
    target_compile_options(minijson_yyjson PRIVATE /W0)
  else()
    target_compile_options(minijson_yyjson PRIVATE -w)
  endif()
  target_link_libraries(minijson INTERFACE minijson_yyjson)
endif()

# ---------------------------------------------------------------------------
#  simdjson 实现：只给基准的对比列用，不是库依赖
# ---------------------------------------------------------------------------
if(MINIJSON_BUILD_TESTS AND MINIJSON_USE_VENDORED_SIMDJSON)
  add_library(minijson_simdjson STATIC third_party/simdjson/simdjson.cpp)
  add_library(minijson::simdjson ALIAS minijson_simdjson)
  target_include_directories(minijson_simdjson
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/simdjson>
           $<INSTALL_INTERFACE:include>)
  target_compile_features(minijson_simdjson PUBLIC cxx_std_17)
  set_target_properties(minijson_simdjson PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden)
  if(MSVC)
    target_compile_options(minijson_simdjson PRIVATE /W0)
  else()
    target_compile_options(minijson_simdjson PRIVATE -w)
  endif()
endif()

# ---------------------------------------------------------------------------
#  门禁与基准（只有顶层构建、或显式开启时才有）
# ---------------------------------------------------------------------------
if(MINIJSON_BUILD_TESTS)
  enable_testing()

  set(MJ_TEST_FLAGS "")
  if(NOT MSVC)
    list(APPEND MJ_TEST_FLAGS -O2 -Wno-unused-result)
  endif()

  add_executable(mj_api_gate dev/api_gate.cpp)
  add_executable(mj_value_gate dev/value_gate.cpp)
  add_executable(mj_view_gate dev/view_gate.cpp)
  add_executable(mj_conformance dev/conformance.cpp)
  foreach(_t mj_api_gate mj_value_gate mj_view_gate mj_conformance)
    target_link_libraries(${_t} PRIVATE minijson::minijson)
    target_compile_options(${_t} PRIVATE ${MJ_TEST_FLAGS})
    target_compile_features(${_t} PRIVATE cxx_std_17)
  endforeach()

  add_test(NAME api_gate   COMMAND mj_api_gate)
  # conformance 在仓库根跑：语料走相对路径 data/，缺失则相关分组自报「跳过」
  add_test(NAME conformance COMMAND mj_conformance
           WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  # 两个门禁都按相对路径读 data/，工作目录必须是仓库根
  add_test(NAME value_gate COMMAND mj_value_gate
           WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  # view_gate 要整篇语料，语料不入库（dev/gen_data.py 生成）；没有就跳过
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/data/twitter.json")
    add_test(NAME view_gate COMMAND mj_view_gate
             twitter.json tw_indent.json nums.json s32.json esc.json
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/data")
  else()
    message(STATUS "minijson: data/ 语料缺失，跳过 view_gate（先跑 python3 dev/gen_data.py）")
  endif()

  # 有 nlohmann 单头时，conformance 额外跑一遍与它的差分（不影响库本身依赖）
  if(NLOHMANN_INC)
    target_include_directories(mj_conformance PRIVATE "${NLOHMANN_INC}")
  endif()

  # 基准必须和 dev/bench.sh 用同一套优化开关，否则 CMake 路径跑出来的数字不可比
  add_executable(mj_bench dev/bench.cpp)
  target_link_libraries(mj_bench PRIVATE minijson::minijson)
  if(MINIJSON_USE_VENDORED_SIMDJSON)
    target_link_libraries(mj_bench PRIVATE minijson_simdjson)
  endif()
  if(MSVC)
    target_compile_options(mj_bench PRIVATE /O2)
  else()
    # -march=native 只对 x86 有意义；arm64 上要用 -mcpu=native
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$")
      set(MJ_NATIVE -mcpu=native)
    else()
      set(MJ_NATIVE -march=native)
    endif()
    target_compile_options(mj_bench PRIVATE -O3 ${MJ_NATIVE} -DNDEBUG -Wno-unused-result)
  endif()
  target_compile_features(mj_bench PRIVATE cxx_std_17)
  set(MINIJSON_NLOHMANN_INC "" CACHE PATH "含 nlohmann/json.hpp 的目录；留空则基准跳过 nlohmann 列")
  if(MINIJSON_NLOHMANN_INC)
    target_include_directories(mj_bench PRIVATE ${MINIJSON_NLOHMANN_INC})
  endif()
endif()

# ---------------------------------------------------------------------------
#  安装：头 + 内核头/实现 + 目标导出，find_package(minijson CONFIG) 即可用
# ---------------------------------------------------------------------------
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(_mj_targets minijson)
if(MINIJSON_USE_VENDORED_YYJSON)
  list(APPEND _mj_targets minijson_yyjson)
endif()

install(TARGETS ${_mj_targets} EXPORT minijsonTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES minijson.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
if(MINIJSON_USE_VENDORED_YYJSON)
  install(FILES third_party/yyjson/yyjson.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(FILES third_party/yyjson/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/minijson)
endif()
install(EXPORT minijsonTargets
        FILE minijsonTargets.cmake
        NAMESPACE minijson::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/minijson)

write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/minijsonConfigVersion.cmake"
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion)
configure_package_config_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/minijsonConfig.cmake.in"
  "${CMAKE_CURRENT_BINARY_DIR}/minijsonConfig.cmake"
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/minijson)
install(FILES
  "${CMAKE_CURRENT_BINARY_DIR}/minijsonConfig.cmake"
  "${CMAKE_CURRENT_BINARY_DIR}/minijsonConfigVersion.cmake"
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/minijson)
