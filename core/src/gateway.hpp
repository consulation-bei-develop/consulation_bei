// 出网关口（AR-37、AR-59、AG-10、AG-15、AR-36）
// 所有 AI 调用只经这里：模式闸门 → 文字去标识化 → 频率上限 → 审计 → 交给腿发 HTTPS
#pragma once
#include <functional>
#include <map>
#include <set>
#include <mutex>

#include "store.hpp"

namespace bei {

class Gateway {
 public:
  using HttpOut = std::function<void(int64_t id, const json& req)>;
  using Done = std::function<void(int status, const std::string& body)>;
  using OnDegrade = std::function<void(bool degraded)>;

  explicit Gateway(Store& s) : store_(s) {}
  void setHttp(HttpOut h) { http_ = std::move(h); }
  void setOnDegrade(OnDegrade d) { onDegrade_ = std::move(d); }
  void configure(const json& api);   // {baseUrl, apiKey, model, fastModel, modelVision, vision:{baseUrl,apiKey,model}, hourlyLimit}
  void setOpen(bool open);           // 基础模式 = 关闭（AR-52）
  bool open() const { return open_; }
  bool degraded() const { return degraded_; }
  void resetDegrade();
  // spec: {target:"llm"|"vision", tier:"main"|"fast", route?, key?, body:{messages...}}
  // 返回空字符串表示已发出；否则为拒绝原因
  std::string request(const json& spec, Done done);
  void complete(int64_t id, int status, const std::string& body);
  json visionSource() const;         // PI-25：model / plugin / none
  json visionRoutes() const;         // AG-46：识图通道列表（不含密钥）
  bool sttReady() const;             // DA-34：首遍语音转文字已配置
  bool sttReviewReady() const;       // DA-42：二遍复核已配置
  bool sttReviewGroupsWindows() const;
  json stats() const;

 private:
  Store& store_;
  HttpOut http_;
  OnDegrade onDegrade_;
  json api_ = json::object();
  bool open_ = false, degraded_ = false;
  int failures_ = 0;
  std::vector<int64_t> recent_;
  int64_t nextId_ = 1;
  std::map<int64_t, Done> pending_;
  std::set<int64_t> visionIds_;  // 识图通道失败由视觉桥自己切换，不计入降级（AR-36）
  mutable std::mutex mu_;
};

}  // namespace bei
