// 病历（EM）：模板、段落、完整性检查（UI-54 第 7 项）、复制页（CB-20）
#pragma once
#include <map>

#include "util.hpp"

namespace bei {

class EmrTemplates {
 public:
  void load(const std::string& dir);  // data/emr-templates/*.json
  const json& get(const std::string& id) const;
  json list() const;
  void put(const json& t);
 private:
  std::map<std::string, json> t_;
};

namespace emr {
// emr 文档：{template, sections:{key:{text,source,confirmed,locked,aiPending}}, versions:[...]}
json empty(const std::string& templateId);
void ensureSections(json& emr, const json& tpl);
// 把一句内容追加到段落（EM-22）；已存在则不重复
void append(json& emr, const std::string& key, const std::string& text, const std::string& source);
void setText(json& emr, const std::string& key, const std::string& text, const std::string& source);
// AI 提议写入：医生改过或已锁定的段落不覆盖，改放 aiPending（EM-26 第 3 条）
void proposeAi(json& emr, const std::string& key, const std::string& text);
void snapshotVersion(json& emr, const std::string& by);
json sectionsView(const json& emr, const json& tpl);           // 给界面：按模板顺序
json check(const json& emr, const json& tpl);                   // 完整性检查
std::string plainText(const json& emr, const json& tpl, const std::vector<std::string>& keys);
std::string copyPage(const json& emr, const json& tpl, const std::vector<std::string>& keys, int seq, int64_t at);
}  // namespace emr

}  // namespace bei
