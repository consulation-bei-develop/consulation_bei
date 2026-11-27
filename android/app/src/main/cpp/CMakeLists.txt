# Android 腿的原生库：共享主干 + JNI 绑定（AR-44）
cmake_minimum_required(VERSION 3.20)
project(bei_jni LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

# 共享主干（core/），与电脑测试、鸿蒙腿是同一份源码
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core ${CMAKE_BINARY_DIR}/bei_core)

add_library(bei_jni SHARED bei_jni.cpp)
target_link_libraries(bei_jni PRIVATE bei_core log)
