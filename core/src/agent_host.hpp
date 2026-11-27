// agent 运行时宿主（AR-49、AR-62、AG-37）：在独立线程里运行内嵌 QuickJS
// 提供给 JS 的能力只有：调主干命令、经出网关口发请求、计时器、日志。没有文件写入、子进程、任意联网。
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "util.hpp"

namespace bei {

class AgentHost {
 public:
  using CallFn = std::function<json(const std::string& method, const json& params)>;
  // 返回空字符串 = 已发出（之后由 resolve 回填）；否则为拒绝原因
  using RequestFn = std::function<std::string(int64_t jsId, const json& spec)>;
  using LogFn = std::function<void(const std::string& level, const std::string& msg)>;

  ~AgentHost();
  bool start(const std::string& bundleJs, CallFn call, RequestFn req, LogFn log, std::string* err);
  void stop();
  bool running() const { return running_; }
  void dispatch(const json& event);
  void resolve(int64_t jsId, int status, const std::string& body);
  json stats() const;

 // 以下供 JS 绑定函数使用（agent_host.cpp 内部）
  CallFn call_;
  RequestFn req_;
  LogFn log_;
  mutable std::mutex mu_;
  std::multimap<int64_t, int64_t> timers_;  // due -> timerId

 private:
  struct Task { int kind; std::string a; int64_t id; int status; };
  void loop(std::string bundle);
  void post(Task t);

  std::thread th_;
  std::condition_variable cv_;
  std::deque<Task> q_;
  std::atomic<bool> running_{false}, stop_{false};
  std::string startError_;
  std::atomic<int64_t> events_{0}, jsErrors_{0};
  std::atomic<int64_t> busyMs_{0};

  friend struct AgentHostAccess;
};

}  // namespace bei
