# 鸿蒙腿的原生库：共享主干 + Node-API 绑定（AR-44）
cmake_minimum_required(VERSION 3.16)
project(bei LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core ${CMAKE_BINARY_DIR}/bei_core)

add_library(bei SHARED napi_init.cpp)
target_link_libraries(bei PRIVATE bei_core libace_napi.z.so libhilog_ndk.z.so)
