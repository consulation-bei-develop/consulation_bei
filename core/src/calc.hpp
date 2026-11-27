// 评分计算器与剂量计算（CG-5、UI-54 第 5 项、UI-67、MD-4）：医生手动填写，两种模式都可用（OQ-11）
#pragma once
#include "util.hpp"

namespace bei::calc {
json list();                                     // 计算器定义（界面按定义渲染表单）
json compute(const std::string& id, const json& inputs);  // {ok, score, level, text}
}
