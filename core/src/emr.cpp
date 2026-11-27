#include "emr.hpp"

#include <algorithm>
#include <filesystem>

namespace bei {

static json builtinTemplate() {
  json secs = json::array();
  const char* rows[][3] = {{"visitTime", "就诊时间", "1"}, {"informant", "病史陈述者及可靠程度", "0"},
                           {"chiefComplaint", "主诉", "1"}, {"presentIllness", "现病史", "1"},
                           {"pastHistory", "既往史", "1"}, {"allergy", "过敏史", "1"},
                           {"personalHistory", "个人史/婚育史", "0"}, {"physicalExam", "体格检查", "1"},
                           {"auxExam", "辅助检查", "0"}, {"diagnosis", "初步诊断", "1"},
                           {"plan", "处理意见", "1"}, {"communication", "医患沟通记录", "0"}};
  // UI-76：按内容多少给默认行数，避免一行高的输入框让人误以为只能写一点
  static const std::map<std::string, int> lines = {{"visitTime", 1}, {"informant", 1}, {"chiefComplaint", 2}, {"presentIllness", 8},
      {"pastHistory", 4}, {"allergy", 2}, {"personalHistory", 3}, {"physicalExam", 6}, {"auxExam", 5}, {"diagnosis", 3},
      {"plan", 5}, {"communication", 4}};
  for (auto& r : rows) secs.push_back({{"key", r[0]}, {"title", r[1]}, {"required", r[2][0] == '1'}, {"lines", lines.at(r[0])}});
  secs[2]["maxChars"] = 20;
  return {{"id", "emergency-default"}, {"name", "急诊病历（默认）"}, {"version", 1}, {"sections", secs}};
}

void EmrTemplates::load(const std::string& dir) {
  t_["emergency-default"] = builtinTemplate();
  std::error_code ec;
  namespace fs = std::filesystem;
  if (dir.empty() || !fs::exists(fs::u8path(dir), ec)) return;
  for (auto& e : fs::directory_iterator(fs::u8path(dir), ec)) {
    if (e.path().extension() != ".json") continue;
    std::string txt;
    if (!read_text(e.path().u8string(), txt)) continue;
    json j = json::parse(txt, nullptr, false);
    if (!j.is_discarded() && j.contains("id") && j.contains("sections")) t_[j["id"].get<std::string>()] = j;
  }
}
const json& EmrTemplates::get(const std::string& id) const {
  auto it = t_.find(id);
  if (it != t_.end()) return it->second;
  return t_.begin()->second;
}
json EmrTemplates::list() const {
  json a = json::array();
  for (auto& [k, v] : t_) a.push_back({{"id", k}, {"name", v.value("name", k)}});
  return a;
}
void EmrTemplates::put(const json& t) { t_[t["id"].get<std::string>()] = t; }

namespace emr {

json empty(const std::string& templateId) {
  return {{"template", templateId}, {"sections", json::object()}, {"versions", json::array()}};
}

void ensureSections(json& e, const json& tpl) {
  if (!e.contains("sections")) e["sections"] = json::object();
  for (auto& s : tpl["sections"]) {
    std::string k = s["key"];
    if (!e["sections"].contains(k))
      e["sections"][k] = {{"text", ""}, {"source", "none"}, {"confirmed", false}, {"locked", false}};
  }
}

static json& sec(json& e, const std::string& key) {
  if (!e["sections"].contains(key))
    e["sections"][key] = {{"text", ""}, {"source", "none"}, {"confirmed", false}, {"locked", false}};
  return e["sections"][key];
}

void append(json& e, const std::string& key, const std::string& text, const std::string& source) {
  if (text.empty()) return;
  json& s = sec(e, key);
  std::string cur = s.value("text", "");
  if (cur.find(text) != std::string::npos) return;
  if (!cur.empty() && cur.back() != '\n') {
    // 中文句读：上一句没有结束符时补“，”
    static const std::vector<std::string> ends = {"。", "；", "，", "\xef\xbc\x9b", ";", ","};
    bool ended = false;
    for (auto& p : ends) if (cur.size() >= p.size() && cur.compare(cur.size() - p.size(), p.size(), p) == 0) ended = true;
    if (!ended) cur += "，";
  }
  s["text"] = cur + text;
  std::string src = s.value("source", "none");
  s["source"] = (src == "none" || src == source) ? source : "mixed";
  s["confirmed"] = false;
}

void setText(json& e, const std::string& key, const std::string& text, const std::string& source) {
  json& s = sec(e, key);
  s["text"] = text;
  s["source"] = source;
  s["confirmed"] = false;
  if (source == "doctor") s.erase("aiPending");
}

void proposeAi(json& e, const std::string& key, const std::string& text) {
  json& s = sec(e, key);
  std::string src = s.value("source", "none");
  bool doctorTouched = (src == "doctor" || src == "mixed" || src == "bubble" || src == "manual");
  if (s.value("locked", false) || (doctorTouched && !s.value("text", "").empty())) {
    if (text != s.value("text", "")) s["aiPending"] = text;
    return;
  }
  s["text"] = text;
  s["source"] = "ai";
  s["confirmed"] = false;
}

void snapshotVersion(json& e, const std::string& by) {
  json snap = json::object();
  for (auto& [k, v] : e["sections"].items()) snap[k] = v.value("text", "");
  if (!e.contains("versions")) e["versions"] = json::array();
  if (!e["versions"].empty() && e["versions"].back()["sections"] == snap) return;
  e["versions"].push_back({{"at", now_ms()}, {"by", by}, {"sections", snap}});
  if (e["versions"].size() > 50) e["versions"].erase(e["versions"].begin());
}

json sectionsView(const json& e, const json& tpl) {
  json out = json::array();
  for (auto& s : tpl["sections"]) {
    std::string k = s["key"];
    json v = e["sections"].contains(k) ? e["sections"][k] : json::object();
    json row = {{"key", k}, {"title", s.value("title", k)}, {"required", s.value("required", false)}, {"lines", s.value("lines", 3)},
                {"text", v.value("text", "")}, {"source", v.value("source", "none")},
                {"confirmed", v.value("confirmed", false)}, {"locked", v.value("locked", false)}};
    if (v.contains("aiPending")) row["aiPending"] = v["aiPending"];
    out.push_back(row);
  }
  return out;
}

json check(const json& e, const json& tpl) {
  json issues = json::array();
  for (auto& s : tpl["sections"]) {
    std::string k = s["key"], title = s.value("title", k);
    std::string text = e["sections"].contains(k) ? e["sections"][k].value("text", "") : "";
    bool blank = text.empty() || text == "未采集";
    if (s.value("required", false) && blank) issues.push_back({{"key", k}, {"issue", title + "未填写"}});
    if (s.contains("maxChars") && utf8_length(text) > s["maxChars"].get<size_t>())
      issues.push_back({{"key", k}, {"issue", title + "超过 " + std::to_string(s["maxChars"].get<int>()) + " 字"}});
    if (text.find("未采集") != std::string::npos && !blank)
      issues.push_back({{"key", k}, {"issue", title + "含“未采集”内容，请核对"}});
  }
  return issues;
}

std::string plainText(const json& e, const json& tpl, const std::vector<std::string>& keys) {
  std::string out;
  for (auto& s : tpl["sections"]) {
    std::string k = s["key"];
    if (std::find(keys.begin(), keys.end(), k) == keys.end()) continue;
    std::string t = e["sections"].contains(k) ? e["sections"][k].value("text", "") : "";
    out += s.value("title", k) + "：" + t + "\r\n";
  }
  return out;
}

// CB-20：本地网页文件，每段一个“复制”按钮，底部“清空剪贴板”；不含患者身份信息（CB-23）
std::string copyPage(const json& e, const json& tpl, const std::vector<std::string>& keys, int seq, int64_t at) {
  std::string rows;
  int i = 0;
  for (auto& s : tpl["sections"]) {
    std::string k = s["key"];
    if (std::find(keys.begin(), keys.end(), k) == keys.end()) continue;
    std::string t = e["sections"].contains(k) ? e["sections"][k].value("text", "") : "";
    std::string id = "s" + std::to_string(i++);
    rows += "<section><div class=\"h\"><span>" + html_escape(s.value("title", k)) +
            "</span><button onclick=\"cp('" + id + "',this)\">复制</button></div><pre id=\"" + id + "\">" +
            html_escape(t) + "</pre></section>\n";
  }
  std::string title = "狈助手 病患 #" + std::to_string(seq) + " " + format_time(at);
  return "<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\"><title>" + html_escape(title) +
         "</title><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><style>"
         "body{font-family:'Noto Sans SC','Microsoft YaHei',sans-serif;background:#f2f2f7;margin:0;padding:24px;color:#1c1c1e}"
         "h1{font-size:18px;font-weight:600}section{background:#fff;border-radius:14px;padding:12px 16px;margin:10px 0}"
         ".h{display:flex;justify-content:space-between;align-items:center;font-weight:600}"
         "pre{white-space:pre-wrap;font-family:inherit;font-size:15px;margin:8px 0 0}"
         "button{border:0;border-radius:10px;background:#0a84ff;color:#fff;padding:6px 16px;font-size:14px;cursor:pointer}"
         "button.done{background:#34c759}#clr{background:#8e8e93;margin-top:12px}.tip{color:#6c6c70;font-size:13px}"
         "</style></head><body><h1>" + html_escape(title) + "</h1><p class=\"tip\">点“复制”后到 HIS 里粘贴（Ctrl+V）。用完点最下面的“清空剪贴板”。</p>\n" +
         rows +
         "<button id=\"clr\" onclick=\"clr()\">清空剪贴板</button>"
         "<script>function put(t){var a=document.createElement('textarea');a.value=t;document.body.appendChild(a);a.select();"
         "var ok=false;try{ok=document.execCommand('copy')}catch(e){}document.body.removeChild(a);"
         "if(!ok&&navigator.clipboard){navigator.clipboard.writeText(t)}}"
         "function cp(id,b){put(document.getElementById(id).innerText);b.className='done';b.innerText='已复制'}"
         "function clr(){put(' ');document.getElementById('clr').innerText='已清空'}</script></body></html>";
}

}  // namespace emr
}  // namespace bei
