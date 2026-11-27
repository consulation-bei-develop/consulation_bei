# 狈助手共享主干（AR-41、AR-42、AR-56）
# 同一份 CMake 供三处使用：电脑上的单元测试（MSVC / clang）、Android NDK、鸿蒙 NDK。
cmake_minimum_required(VERSION 3.20)
project(bei_core LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(BEI_WITH_QUICKJS "内嵌 QuickJS 运行 agent（AR-62）" ON)
option(BEI_BUILD_TESTS "编译电脑端单元测试" OFF)

include(FetchContent)
set(FETCHCONTENT_QUIET ON)
# 依赖锁定版本（AG-40 同样的原则：不自动跟随上游）
FetchContent_Declare(nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/include.zip
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR _none_)
FetchContent_Declare(sqlite3mc
  URL https://github.com/utelle/SQLite3MultipleCiphers/releases/download/v2.7.1/sqlite3mc-2.7.1-sqlite-3.54.1-amalgamation.zip
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR _none_)
FetchContent_MakeAvailable(nlohmann_json sqlite3mc)
if(BEI_WITH_QUICKJS)
  FetchContent_Declare(quickjs
    URL https://github.com/quickjs-ng/quickjs/archive/refs/tags/v0.18.0.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR _none_)
  FetchContent_MakeAvailable(quickjs)
endif()

# ---- SQLite3 Multiple Ciphers（SQLCipher v4 兼容格式，AR-57）----
file(GLOB _mc_src "${sqlite3mc_SOURCE_DIR}/sqlite3mc_amalgamation.c" "${sqlite3mc_SOURCE_DIR}/src/sqlite3mc_amalgamation.c")
list(GET _mc_src 0 _mc_c)
get_filename_component(_mc_dir "${_mc_c}" DIRECTORY)
add_library(bei_sqlite STATIC "${_mc_c}")
target_include_directories(bei_sqlite PUBLIC "${_mc_dir}")
target_compile_definitions(bei_sqlite PUBLIC
  SQLITE_THREADSAFE=1 SQLITE_DEFAULT_MEMSTATUS=0 SQLITE_TEMP_STORE=2
  SQLITE_OMIT_LOAD_EXTENSION=1 SQLITE_DQS=0
  CODEC_TYPE=CODEC_TYPE_SQLCIPHER)
if(MSVC)
  target_compile_options(bei_sqlite PRIVATE /w)
else()
  target_compile_options(bei_sqlite PRIVATE -w)
endif()

# ---- QuickJS（quickjs-ng，MIT）----
if(BEI_WITH_QUICKJS)
  set(_qjs "${quickjs_SOURCE_DIR}")
  set(_qjs_src "${_qjs}/quickjs.c" "${_qjs}/libregexp.c" "${_qjs}/libunicode.c")
  foreach(_f dtoa.c cutils.c xsum.c libbf.c)
    if(EXISTS "${_qjs}/${_f}")
      list(APPEND _qjs_src "${_qjs}/${_f}")
    endif()
  endforeach()
  add_library(bei_quickjs STATIC ${_qjs_src})
  target_include_directories(bei_quickjs PUBLIC "${_qjs}")
  target_compile_definitions(bei_quickjs PRIVATE _GNU_SOURCE)
  if(WIN32)
    target_compile_definitions(bei_quickjs PRIVATE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
  endif()
  if(MSVC)
    target_compile_options(bei_quickjs PRIVATE /std:c11 /experimental:c11atomics /w)
  else()
    target_compile_options(bei_quickjs PRIVATE -w -funsigned-char)
    set_property(TARGET bei_quickjs PROPERTY C_STANDARD 11)
  endif()
  find_package(Threads)
  if(Threads_FOUND)
    target_link_libraries(bei_quickjs PUBLIC Threads::Threads)
  endif()
  if(NOT WIN32)
    target_link_libraries(bei_quickjs PUBLIC m)
  endif()
endif()

# ---- 主干 ----
add_library(bei_core STATIC
  src/util.cpp src/store.cpp src/evidence.cpp src/asr.cpp src/gateway.cpp
  src/agent_host.cpp src/emr.cpp src/calc.cpp src/engine.cpp src/bei_core.cpp src/diarize.cpp src/audio_front.cpp)
target_include_directories(bei_core PUBLIC api PRIVATE src
  "${nlohmann_json_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/sherpa-onnx/include")
target_link_libraries(bei_core PUBLIC bei_sqlite)
if(BEI_WITH_QUICKJS)
  target_link_libraries(bei_core PUBLIC bei_quickjs)
  target_compile_definitions(bei_core PRIVATE BEI_WITH_QUICKJS=1)
endif()
if(NOT WIN32)
  target_link_libraries(bei_core PUBLIC ${CMAKE_DL_LIBS})
endif()
if(MSVC)
  target_compile_options(bei_core PRIVATE /utf-8 /W3 /EHsc /bigobj)
  target_compile_definitions(bei_core PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

if(BEI_BUILD_TESTS)
  add_executable(bei_tests tests/test_main.cpp)
  target_link_libraries(bei_tests PRIVATE bei_core)
  target_include_directories(bei_tests PRIVATE src "${nlohmann_json_SOURCE_DIR}/include")
  if(MSVC)
    target_compile_options(bei_tests PRIVATE /utf-8 /EHsc /bigobj)
    target_compile_definitions(bei_tests PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
  endif()
  # 用合成或真实录音评估端侧识别（tools/dialog_tts）
  add_executable(bei_transcribe tests/transcribe_main.cpp)
  target_link_libraries(bei_transcribe PRIVATE bei_core)
  if(WIN32)
    target_link_libraries(bei_transcribe PRIVATE shell32)
  endif()
  target_include_directories(bei_transcribe PRIVATE src "${nlohmann_json_SOURCE_DIR}/include")
  if(MSVC)
    target_compile_options(bei_transcribe PRIVATE /utf-8 /EHsc)
    target_compile_definitions(bei_transcribe PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
  endif()
endif()
