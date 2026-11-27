#include "gateway.hpp"

#include <algorithm>

namespace bei {

void Gateway::configure(const json& api) {
  std::lock_guard<std::mutex> g(mu_);
  api_ = api.is_object() ? api : json::object();
}

void Gateway::setOpen(bool open) {
  std::lock_guard<std::mutex> g(mu_);
  open_ = open;
}

void Gateway::resetDegrade() {
  std::lock_guard<std::mutex> g(mu_);
  degraded_ = false;
  failures_ = 0;
}

// 视觉桥的识图通道（AG-46 第 3 条）：兼容旧的单通道写法
static json routesOf(const json& api) {
  json v = api.value("vision", json::object());
  json routes = v.value("routes", json::array());
  if (routes.empty() && !v.value("baseUrl", "").empty()) routes.push_back({{"name", "识图通道"}, {"baseUrl", v["baseUrl"]}, {"apiKey", v.value("apiKey", "")}, {"model", v.value("model", "")}});
  json ok = json::array();
  for (auto& r : routes) if (!r.value("baseUrl", "").empty() && !r.value("model", "").empty()) ok.push_back(r);
  return ok;
}
static std::vector<std::string> splitKeys(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s + ",") {
    if (c == ',') { while (!cur.empty() && cur.back() == ' ') cur.pop_back(); size_t a = cur.find_first_not_of(' '); if (a != std::string::npos) out.push_back(cur.substr(a)); cur.clear(); }
    else cur += c;
  }
  if (out.empty()) out.push_back("");
  return out;
}

json Gateway::visionSource() const {
  std::lock_guard<std::mutex> g(mu_);
  if (api_.value("modelVision", false)) return {{"source", "model"}};
  if (!routesOf(api_).empty()) return {{"source", "plugin"}};
  return {{"source", "none"}};
}

static bool sttConfigured(const json& api, const char* key) {
  json st = api.value(key, json::object());
  return !st.value("baseUrl", "").empty() && !st.value("apiKey", "").empty() && !st.value("model", "").empty();
}
bool Gateway::sttReady() const {
  std::lock_guard<std::mutex> g(mu_);
  return open_ && sttConfigured(api_, "stt");
}
bool Gateway::sttReviewReady() const {
  std::lock_guard<std::mutex> g(mu_);
  return open_ && sttConfigured(api_, "sttReview");
}

bool Gateway::sttReviewGroupsWindows() const {
  std::lock_guard<std::mutex> g(mu_);
  return open_ && sttConfigured(api_, "sttReview") && api_["sttReview"].value("groupAdjacent", false);
}

json Gateway::visionRoutes() const {
  std::lock_guard<std::mutex> g(mu_);
  json out = json::array();
  for (auto& r : routesOf(api_))  // 不把密钥交给 JS，只给数量
    out.push_back({{"name", r.value("name", "")}, {"model", r.value("model", "")}, {"keys", splitKeys(r.value("apiKey", "")).size()}});
  return out;
}

json Gateway::stats() const {
  std::lock_guard<std::mutex> g(mu_);
  return {{"open", open_}, {"degraded", degraded_}, {"failures", failures_}, {"lastHour", recent_.size()},
          {"configured", !api_.value("baseUrl", "").empty()}};
}

static void deidMessages(json& body, int& replaced) {
  if (!body.contains("messages")) return;
  for (auto& m : body["messages"]) {
    if (m.contains("content") && m["content"].is_string()) {
      int n = 0;
      m["content"] = deidentify(m["content"].get<std::string>(), &n);
      replaced += n;
    } else if (m.contains("content") && m["content"].is_array()) {
      for (auto& part : m["content"]) {
        if (part.value("type", "") == "text" && part.contains("text")) {
          int n = 0;
          part["text"] = deidentify(part["text"].get<std::string>(), &n);
          replaced += n;
        }
        // 图片部分不做自动遮盖（AG-10 调整、PI-25：靠首次隐私警告）
      }
    }
  }
}

std::string Gateway::request(const json& spec, Done done) {
  std::unique_lock<std::mutex> lk(mu_);
  if (!open_) return "基础模式：AI 接口无效";
  std::string target = spec.value("target", "llm");
  if (target == "stt" || target == "stt-review") {  // DA-34、DA-42：表单上传 file + model
    json st = api_.value(target == "stt-review" ? "sttReview" : "stt", json::object());
    std::string base = st.value("baseUrl", ""), key = st.value("apiKey", "");
    if (base.empty() || key.empty() || st.value("model", "").empty()) return "未配置语音转文字";
    while (!base.empty() && base.back() == '/') base.pop_back();
    json req = {{"url", base + st.value("path", "/audio/transcriptions")}, {"method", "POST"}, {"lane", target},
                {"headers", {{"Authorization", "Bearer " + key}}},
                {"multipart", {{{"name", "model"}, {"value", st.value("model", "")}},
                               {{"name", "file"}, {"filePath", spec.value("file", "")}, {"filename", "audio.wav"}, {"contentType", "audio/wav"}}}},
                {"timeoutMs", spec.value("timeoutMs", 30000)}};
    int64_t id = nextId_++;
    pending_[id] = std::move(done);
    visionIds_.insert(id);  // 与识图通道一样，失败不计入主模型降级
    auto http = http_;
    lk.unlock();
    store_.audit("ai.request", {{"target", target}, {"ms", spec.value("ms", 0)}});
    if (http) http(id, req);
    else complete(id, 0, "no http host");
    return "";
  }
  if (degraded_) return "AI 暂不可用（已降级，需医生确认后恢复）";
  json cfg = api_;
  std::string key = api_.value("apiKey", "");
  if (target == "vision") {
    json routes = routesOf(api_);
    size_t ri = spec.value("route", 0);
    if (ri >= routes.size()) return "没有这条识图通道";
    cfg = routes[ri];
    auto keys = splitKeys(cfg.value("apiKey", ""));
    size_t ki = spec.value("key", 0);
    if (ki >= keys.size()) return "没有这把密钥";
    key = keys[ki];
    if (key.empty() && cfg.value("useMainKey", false)) key = api_.value("apiKey", "");  // 同一家服务，沿用主密钥
  }
  std::string base = cfg.value("baseUrl", "");
  if (base.empty()) return "未配置 AI 服务地址（⋯ → API）";
  int64_t now = now_ms();
  recent_.erase(std::remove_if(recent_.begin(), recent_.end(), [&](int64_t t) { return now - t > 3600 * 1000; }), recent_.end());
  int limit = api_.value("hourlyLimit", 600);
  if ((int)recent_.size() >= limit) return "已达每小时调用上限";
  recent_.push_back(now);

  json body = spec.value("body", json::object());
  std::string model = cfg.value("model", "");
  if (target != "vision" && spec.value("tier", "main") == "fast" && !cfg.value("fastModel", "").empty()) model = cfg.value("fastModel", "");
  body["model"] = model;
  // 按档位追加服务商特有参数（如 DeepSeek 快速档关闭思考模式），可在设置里改
  if (target != "vision") {
    json extra = api_.value("extraBody", json::object()).value(spec.value("tier", "main"), json::object());
    for (auto& [k, v] : extra.items()) if (!body.contains(k)) body[k] = v;
  }
  int replaced = 0;
  deidMessages(body, replaced);
  while (!base.empty() && base.back() == '/') base.pop_back();
  std::string path = spec.value("path", "/chat/completions");
  json req = {{"url", base + path}, {"method", "POST"},
              {"headers", {{"Content-Type", "application/json"}, {"Authorization", "Bearer " + key}}},
              {"body", dumps(body)}, {"timeoutMs", spec.value("timeoutMs", 60000)}};
  if (spec.value("skill", "") == "writing-opening") req["lane"] = "writing-opening";
  int64_t id = nextId_++;
  pending_[id] = std::move(done);
  if (target == "vision" || req.value("lane", "") == "writing-opening") visionIds_.insert(id);
  auto http = http_;
  lk.unlock();
  // 审计只记元数据（CP-16）
  store_.audit("ai.request", {{"target", target}, {"route", spec.value("route", -1)}, {"tier", spec.value("tier", "main")}, {"skill", spec.value("skill", "")},
                              {"bytes", req["body"].get_ref<const std::string&>().size()}, {"deidReplaced", replaced}});
  if (http) http(id, req);
  else complete(id, 0, "no http host");
  return "";
}

void Gateway::complete(int64_t id, int status, const std::string& body) {
  Done done;
  bool changed = false, deg = false;
  {
    std::lock_guard<std::mutex> g(mu_);
    auto it = pending_.find(id);
    if (it == pending_.end()) return;
    done = std::move(it->second);
    pending_.erase(it);
    bool vision = visionIds_.erase(id) > 0;
    if (status >= 200 && status < 300) {
      if (!vision) failures_ = 0;
    } else if (!vision && ++failures_ >= 3 && !degraded_) {  // AR-36：连续失败转入降级
      degraded_ = true;
      changed = true;
      deg = true;
    }
  }
  if (changed && onDegrade_) onDegrade_(deg);
  if (done) done(status, body);
}

}  // namespace bei
