#include "calc.hpp"

#include <cmath>
#include <cstdio>

namespace bei::calc {

static json choice(const char* key, const char* label, std::vector<std::pair<const char*, int>> opts) {
  json o = json::array();
  for (auto& [l, v] : opts) o.push_back({{"label", l}, {"value", v}});
  return {{"key", key}, {"label", label}, {"type", "choice"}, {"options", o}};
}
static json yesno(const char* key, const char* label, int pts = 1) {
  return choice(key, label, {{"否", 0}, {"是", pts}});
}
static json number(const char* key, const char* label, const char* unit) {
  return {{"key", key}, {"label", label}, {"type", "number"}, {"unit", unit}};
}

json list() {
  json a = json::array();
  a.push_back({{"id", "gcs"}, {"name", "GCS 昏迷评分"}, {"fields", {
      choice("e", "睁眼", {{"自发睁眼 4", 4}, {"呼唤睁眼 3", 3}, {"疼痛刺激睁眼 2", 2}, {"无睁眼 1", 1}}),
      choice("v", "言语", {{"回答正确 5", 5}, {"回答错乱 4", 4}, {"用词不当 3", 3}, {"只能发音 2", 2}, {"无言语 1", 1}}),
      choice("m", "运动", {{"遵嘱动作 6", 6}, {"定位疼痛 5", 5}, {"躲避疼痛 4", 4}, {"异常屈曲 3", 3}, {"异常伸展 2", 2}, {"无反应 1", 1}})}}});
  a.push_back({{"id", "qsofa"}, {"name", "qSOFA"}, {"fields", {
      yesno("rr", "呼吸频率 ≥ 22 次/分"), yesno("mental", "意识改变"), yesno("sbp", "收缩压 ≤ 100 mmHg")}}});
  a.push_back({{"id", "curb65"}, {"name", "CURB-65"}, {"fields", {
      yesno("c", "意识模糊"), yesno("u", "尿素氮 > 7 mmol/L"), yesno("r", "呼吸频率 ≥ 30 次/分"),
      yesno("b", "收缩压 < 90 或舒张压 ≤ 60 mmHg"), yesno("age", "年龄 ≥ 65 岁")}}});
  a.push_back({{"id", "heart"}, {"name", "HEART 评分"}, {"fields", {
      choice("h", "病史", {{"轻度可疑 0", 0}, {"中度可疑 1", 1}, {"高度可疑 2", 2}}),
      choice("e", "心电图", {{"正常 0", 0}, {"非特异性复极异常 1", 1}, {"明显 ST 压低 2", 2}}),
      choice("a", "年龄", {{"< 45 岁 0", 0}, {"45–64 岁 1", 1}, {"≥ 65 岁 2", 2}}),
      choice("r", "危险因素", {{"无 0", 0}, {"1–2 个 1", 1}, {"≥ 3 个或已知动脉粥样硬化 2", 2}}),
      choice("t", "肌钙蛋白", {{"≤ 正常上限 0", 0}, {"1–3 倍上限 1", 1}, {"> 3 倍上限 2", 2}})}}});
  a.push_back({{"id", "wellspe"}, {"name", "Wells 评分（肺栓塞）"}, {"fields", {
      choice("dvt", "深静脉血栓的临床表现", {{"否", 0}, {"是 3", 30}}),
      choice("alt", "肺栓塞可能性大于其他诊断", {{"否", 0}, {"是 3", 30}}),
      choice("hr", "心率 > 100 次/分", {{"否", 0}, {"是 1.5", 15}}),
      choice("imm", "制动 ≥ 3 天或 4 周内手术", {{"否", 0}, {"是 1.5", 15}}),
      choice("prev", "既往深静脉血栓或肺栓塞", {{"否", 0}, {"是 1.5", 15}}),
      choice("hemo", "咯血", {{"否", 0}, {"是 1", 10}}),
      choice("ca", "恶性肿瘤（治疗中或 6 个月内）", {{"否", 0}, {"是 1", 10}})}}});
  a.push_back({{"id", "news2"}, {"name", "NEWS2"}, {"fields", {
      number("rr", "呼吸频率", "次/分"), number("spo2", "血氧饱和度", "%"),
      choice("o2", "吸氧", {{"未吸氧", 0}, {"吸氧", 1}}), number("sbp", "收缩压", "mmHg"), number("hr", "心率", "次/分"),
      choice("avpu", "意识", {{"清醒 A", 0}, {"新发意识模糊/对声音/疼痛有反应/无反应", 1}}), number("temp", "体温", "℃")}}});
  a.push_back({{"id", "nihss"}, {"name", "NIHSS 卒中量表"}, {"fields", {
      choice("1a", "1a 意识水平", {{"清醒 0", 0}, {"嗜睡 1", 1}, {"昏睡 2", 2}, {"昏迷 3", 3}}),
      choice("1b", "1b 定向提问（月份、年龄）", {{"都对 0", 0}, {"对一个 1", 1}, {"都不对 2", 2}}),
      choice("1c", "1c 执行指令（睁闭眼、握拳）", {{"都完成 0", 0}, {"完成一个 1", 1}, {"都不能 2", 2}}),
      choice("2", "2 凝视", {{"正常 0", 0}, {"部分凝视麻痹 1", 1}, {"完全凝视麻痹 2", 2}}),
      choice("3", "3 视野", {{"无缺损 0", 0}, {"部分偏盲 1", 1}, {"完全偏盲 2", 2}, {"双侧偏盲 3", 3}}),
      choice("4", "4 面瘫", {{"正常 0", 0}, {"轻微 1", 1}, {"部分 2", 2}, {"完全 3", 3}}),
      choice("5a", "5a 左上肢", {{"无下落 0", 0}, {"下落 1", 1}, {"能抗重力 2", 2}, {"不能抗重力 3", 3}, {"无运动 4", 4}}),
      choice("5b", "5b 右上肢", {{"无下落 0", 0}, {"下落 1", 1}, {"能抗重力 2", 2}, {"不能抗重力 3", 3}, {"无运动 4", 4}}),
      choice("6a", "6a 左下肢", {{"无下落 0", 0}, {"下落 1", 1}, {"能抗重力 2", 2}, {"不能抗重力 3", 3}, {"无运动 4", 4}}),
      choice("6b", "6b 右下肢", {{"无下落 0", 0}, {"下落 1", 1}, {"能抗重力 2", 2}, {"不能抗重力 3", 3}, {"无运动 4", 4}}),
      choice("7", "7 肢体共济失调", {{"无 0", 0}, {"一侧 1", 1}, {"两侧 2", 2}}),
      choice("8", "8 感觉", {{"正常 0", 0}, {"轻中度减退 1", 1}, {"重度缺失 2", 2}}),
      choice("9", "9 语言", {{"正常 0", 0}, {"轻中度失语 1", 1}, {"重度失语 2", 2}, {"完全失语 3", 3}}),
      choice("10", "10 构音障碍", {{"正常 0", 0}, {"轻中度 1", 1}, {"重度 2", 2}}),
      choice("11", "11 忽视", {{"无 0", 0}, {"一种感觉忽视 1", 1}, {"严重忽视 2", 2}})}}});
  a.push_back({{"id", "dose"}, {"name", "按体重剂量计算"}, {"fields", {
      {{"key", "drug"}, {"label", "药名"}, {"type", "text"}}, number("weight", "体重", "kg"),
      number("perKg", "剂量", "mg/kg"), number("max", "单次最大量（可空）", "mg")}}});
  return a;
}

static int iv(const json& in, const char* k) {
  if (!in.contains(k)) return 0;
  if (in[k].is_number()) return in[k].get<int>();
  if (in[k].is_string()) return std::atoi(in[k].get<std::string>().c_str());
  return 0;
}
static double dv(const json& in, const char* k, bool* has = nullptr) {
  bool ok = in.contains(k) && (in[k].is_number() || (in[k].is_string() && !in[k].get<std::string>().empty()));
  if (has) *has = ok;
  if (!ok) return 0;
  return in[k].is_number() ? in[k].get<double>() : std::atof(in[k].get<std::string>().c_str());
}
static std::string fmt(double v) {
  char b[32];
  if (std::fabs(v - std::round(v)) < 1e-9) std::snprintf(b, sizeof b, "%.0f", v);
  else std::snprintf(b, sizeof b, "%.1f", v);
  return b;
}

// 评分的原始文献（AG-50：结果带出处）
static std::string sourceOf(const std::string& id) {
  if (id == "gcs") return "Teasdale 1974";
  if (id == "qsofa") return "Seymour 2016";
  if (id == "curb65") return "Lim 2003";
  if (id == "heart") return "Six 2008";
  if (id == "wellspe") return "Wells 2000";
  if (id == "news2") return "RCP 2017";
  if (id == "nihss") return "Brott 1989";
  return "";
}

// CG-51：内置参考区间。数值须按标准原文逐条核对后才算定稿（OQ-49），所以 verified 先为 false
struct RefItem { const char* key; std::vector<const char*> names; const char* unit; double lo, hi, loF, hiF; const char* source; };
static const std::vector<RefItem>& refTable() {
  static const std::vector<RefItem> t = {
      {"K", {"血钾", "钾", "K", "k"}, "mmol/L", 3.5, 5.3, 3.5, 5.3, "WS/T 404.3"},
      {"Na", {"血钠", "钠", "Na", "na"}, "mmol/L", 137, 147, 137, 147, "WS/T 404.3"},
      {"Cl", {"血氯", "氯", "Cl", "cl"}, "mmol/L", 99, 110, 99, 110, "WS/T 404.3"},
      {"WBC", {"白细胞", "WBC", "wbc"}, "×10^9/L", 3.5, 9.5, 3.5, 9.5, "WS/T 405"},
      {"Hb", {"血红蛋白", "Hb", "hb", "HGB"}, "g/L", 130, 175, 115, 150, "WS/T 405"},
      {"PLT", {"血小板", "PLT", "plt"}, "×10^9/L", 125, 350, 125, 350, "WS/T 405"},
  };
  return t;
}

static std::string num(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%g", v);
  return b;
}

json refLookup(const std::string& item, double value, const std::string& sex, int age) {
  (void)age;  // 儿童区间（WS/T 779、780）待 OQ-49 定下后再加
  for (auto& r : refTable()) {
    bool hit = false;
    for (auto* n : r.names) if (item == n) hit = true;
    if (!hit) continue;
    bool female = sex == "女" || sex == "F" || sex == "f";
    double lo = female ? r.loF : r.lo, hi = female ? r.hiF : r.hi;
    std::string flag = value < lo ? "偏低" : value > hi ? "偏高" : "在参考区间内";
    std::string name = r.names[0];
    std::string text = name + " " + num(value) + " " + r.unit + " " + flag + " · 参考区间 " + num(lo) + "–" + num(hi) + "（" + r.source + "）";
    return {{"ok", true}, {"item", r.key}, {"value", value}, {"unit", r.unit}, {"low", lo}, {"high", hi}, {"flag", flag},
            {"source", r.source}, {"verified", false}, {"text", text}};
  }
  return {{"ok", false}, {"error", "没有这个指标的参考区间：" + item}};
}

static json computeRaw(const std::string& id, const json& in);
json compute(const std::string& id, const json& in) {
  json r = computeRaw(id, in);
  if (r.value("ok", false) && !sourceOf(id).empty()) r["source"] = sourceOf(id);
  return r;
}

static json computeRaw(const std::string& id, const json& in) {
  if (id == "gcs") {
    int e = iv(in, "e"), v = iv(in, "v"), m = iv(in, "m"), s = e + v + m;
    std::string lv = s <= 8 ? "重度" : s <= 12 ? "中度" : "轻度";
    return {{"ok", true}, {"score", s}, {"level", lv},
            {"text", "GCS " + std::to_string(s) + " 分（E" + std::to_string(e) + "V" + std::to_string(v) + "M" + std::to_string(m) + "）"}};
  }
  if (id == "qsofa") {
    int s = iv(in, "rr") + iv(in, "mental") + iv(in, "sbp");
    return {{"ok", true}, {"score", s}, {"level", s >= 2 ? "阳性" : "阴性"}, {"text", "qSOFA " + std::to_string(s) + " 分"}};
  }
  if (id == "curb65") {
    int s = iv(in, "c") + iv(in, "u") + iv(in, "r") + iv(in, "b") + iv(in, "age");
    std::string lv = s <= 1 ? "低危" : s == 2 ? "中危" : "高危";
    return {{"ok", true}, {"score", s}, {"level", lv}, {"text", "CURB-65 " + std::to_string(s) + " 分（" + lv + "）"}};
  }
  if (id == "heart") {
    int s = iv(in, "h") + iv(in, "e") + iv(in, "a") + iv(in, "r") + iv(in, "t");
    std::string lv = s <= 3 ? "低危" : s <= 6 ? "中危" : "高危";
    return {{"ok", true}, {"score", s}, {"level", lv}, {"text", "HEART " + std::to_string(s) + " 分（" + lv + "）"}};
  }
  if (id == "wellspe") {
    int t = iv(in, "dvt") + iv(in, "alt") + iv(in, "hr") + iv(in, "imm") + iv(in, "prev") + iv(in, "hemo") + iv(in, "ca");
    double s = t / 10.0;
    std::string lv = s > 6 ? "高度可能" : s >= 2 ? "中度可能" : "低度可能";
    std::string two = s > 4 ? "可能（>4）" : "不太可能（≤4）";
    return {{"ok", true}, {"score", s}, {"level", lv}, {"text", "Wells(PE) " + fmt(s) + " 分（三分法：" + lv + "；二分法：" + two + "）"}};
  }
  if (id == "news2") {
    bool h[6];
    double rr = dv(in, "rr", &h[0]), sp = dv(in, "spo2", &h[1]), sbp = dv(in, "sbp", &h[2]), hr = dv(in, "hr", &h[3]), t = dv(in, "temp", &h[4]);
    for (int i = 0; i < 5; i++) if (!h[i]) return {{"ok", false}, {"error", "请填写全部生命体征"}};
    int a = rr <= 8 ? 3 : rr <= 11 ? 1 : rr <= 20 ? 0 : rr <= 24 ? 2 : 3;
    int b = sp <= 91 ? 3 : sp <= 93 ? 2 : sp <= 95 ? 1 : 0;
    int c = iv(in, "o2") ? 2 : 0;
    int d = sbp <= 90 ? 3 : sbp <= 100 ? 2 : sbp <= 110 ? 1 : sbp <= 219 ? 0 : 3;
    int e = hr <= 40 ? 3 : hr <= 50 ? 1 : hr <= 90 ? 0 : hr <= 110 ? 1 : hr <= 130 ? 2 : 3;
    int f = iv(in, "avpu") ? 3 : 0;
    int g = t <= 35.0 ? 3 : t <= 36.0 ? 1 : t <= 38.0 ? 0 : t <= 39.0 ? 1 : 2;
    int s = a + b + c + d + e + f + g;
    bool single3 = a == 3 || b == 3 || d == 3 || e == 3 || f == 3 || g == 3;
    std::string lv = s >= 7 ? "高风险" : s >= 5 ? "中风险" : single3 ? "低-中风险（单项 3 分）" : "低风险";
    return {{"ok", true}, {"score", s}, {"level", lv}, {"text", "NEWS2 " + std::to_string(s) + " 分（" + lv + "）"}};
  }
  if (id == "nihss") {
    int s = 0;
    for (const char* k : {"1a", "1b", "1c", "2", "3", "4", "5a", "5b", "6a", "6b", "7", "8", "9", "10", "11"}) s += iv(in, k);
    std::string lv = s == 0 ? "无卒中症状" : s <= 4 ? "轻度" : s <= 15 ? "中度" : s <= 20 ? "中重度" : "重度";
    return {{"ok", true}, {"score", s}, {"level", lv}, {"text", "NIHSS " + std::to_string(s) + " 分（" + lv + "）"}};
  }
  if (id == "dose") {
    bool hw, hp, hm;
    double w = dv(in, "weight", &hw), p = dv(in, "perKg", &hp), mx = dv(in, "max", &hm);
    if (!hw || !hp || w <= 0 || p <= 0) return {{"ok", false}, {"error", "请填写体重和每公斤剂量"}};
    double d = w * p;
    bool capped = hm && mx > 0 && d > mx;
    if (capped) d = mx;
    std::string drug = in.value("drug", "");
    std::string text = (drug.empty() ? std::string("剂量") : drug) + " " + fmt(d) + " mg（" + fmt(p) + " mg/kg × " + fmt(w) + " kg" +
                       (capped ? "，已按单次最大量封顶" : "") + "）";
    return {{"ok", true}, {"score", d}, {"level", capped ? "已封顶" : ""}, {"text", text}};
  }
  return {{"ok", false}, {"error", "未知计算器"}};
}

}  // namespace bei::calc
