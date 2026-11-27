#include "agent_host.hpp"

#include <chrono>

#ifdef BEI_WITH_QUICKJS
#include "quickjs.h"
#endif

namespace bei {

AgentHost::~AgentHost() { stop(); }

void AgentHost::post(Task t) {
  {
    std::lock_guard<std::mutex> g(mu_);
    q_.push_back(std::move(t));
  }
  cv_.notify_one();
}

void AgentHost::dispatch(const json& event) {
  if (!running_) return;
  events_++;
  post({0, dumps(event), 0, 0});
}

void AgentHost::resolve(int64_t jsId, int status, const std::string& body) {
  if (!running_) return;
  post({1, body, jsId, status});
}

json AgentHost::stats() const {
  return {{"running", running_.load()}, {"events", events_.load()}, {"jsErrors", jsErrors_.load()},
          {"busyMs", busyMs_.load()}, {"error", startError_}};
}

void AgentHost::stop() {
  if (th_.joinable()) {
    { std::lock_guard<std::mutex> g(mu_); stop_ = true; }
    cv_.notify_all();
    th_.join();
  }
  running_ = false;
  std::lock_guard<std::mutex> g(mu_);
  q_.clear();
  timers_.clear();
}

#ifndef BEI_WITH_QUICKJS
bool AgentHost::start(const std::string&, CallFn, RequestFn, LogFn, std::string* err) {
  if (err) *err = "此构建未包含 JavaScript 引擎";
  return false;
}
void AgentHost::loop(std::string) {}
#else

struct AgentHostAccess {
  static AgentHost* self(JSContext* ctx) { return (AgentHost*)JS_GetContextOpaque(ctx); }
};

static std::string toStr(JSContext* ctx, JSValueConst v) {
  size_t n = 0;
  const char* s = JS_ToCStringLen(ctx, &n, v);
  if (!s) return {};
  std::string r(s, n);
  JS_FreeCString(ctx, s);
  return r;
}

static std::string exceptionText(JSContext* ctx) {
  JSValue e = JS_GetException(ctx);
  std::string msg = toStr(ctx, e);
  JSValue stack = JS_GetPropertyStr(ctx, e, "stack");
  if (!JS_IsUndefined(stack)) msg += "\n" + toStr(ctx, stack);
  JS_FreeValue(ctx, stack);
  JS_FreeValue(ctx, e);
  return msg;
}

// __bei.call(method, paramsJson) -> resultJson
static JSValue js_call(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  AgentHost* h = AgentHostAccess::self(ctx);
  if (argc < 2) return JS_ThrowTypeError(ctx, "call(method, json)");
  json params = json::parse(toStr(ctx, argv[1]), nullptr, false);
  if (params.is_discarded()) params = json::object();
  json r;
  try {
    r = h->call_(toStr(ctx, argv[0]), params);
  } catch (const std::exception& e) {
    r = {{"ok", false}, {"error", e.what()}};
  }
  std::string s = dumps(r);
  return JS_NewStringLen(ctx, s.data(), s.size());
}

// __bei.request(id, specJson) -> "" | 拒绝原因
static JSValue js_request(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  AgentHost* h = AgentHostAccess::self(ctx);
  if (argc < 2) return JS_ThrowTypeError(ctx, "request(id, json)");
  int64_t id = 0;
  JS_ToInt64(ctx, &id, argv[0]);
  json spec = json::parse(toStr(ctx, argv[1]), nullptr, false);
  std::string err = spec.is_discarded() ? "bad spec" : h->req_(id, spec);
  return JS_NewStringLen(ctx, err.data(), err.size());
}

static JSValue js_set_timer(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  AgentHost* h = AgentHostAccess::self(ctx);
  int64_t id = 0, ms = 0;
  if (argc >= 2) { JS_ToInt64(ctx, &id, argv[0]); JS_ToInt64(ctx, &ms, argv[1]); }
  std::lock_guard<std::mutex> g(h->mu_);
  h->timers_.emplace(now_ms() + (ms < 0 ? 0 : ms), id);
  return JS_UNDEFINED;
}

static JSValue js_clear_timer(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  AgentHost* h = AgentHostAccess::self(ctx);
  int64_t id = 0;
  if (argc >= 1) JS_ToInt64(ctx, &id, argv[0]);
  std::lock_guard<std::mutex> g(h->mu_);
  for (auto it = h->timers_.begin(); it != h->timers_.end();) it = (it->second == id) ? h->timers_.erase(it) : std::next(it);
  return JS_UNDEFINED;
}

static JSValue js_log(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  AgentHost* h = AgentHostAccess::self(ctx);
  if (h->log_ && argc >= 2) h->log_(toStr(ctx, argv[0]), toStr(ctx, argv[1]));
  return JS_UNDEFINED;
}

static JSValue js_now(JSContext* ctx, JSValueConst, int, JSValueConst*) { return JS_NewFloat64(ctx, (double)now_ms()); }

bool AgentHost::start(const std::string& bundleJs, CallFn call, RequestFn req, LogFn log, std::string* err) {
  stop();
  call_ = std::move(call);
  req_ = std::move(req);
  log_ = std::move(log);
  stop_ = false;
  startError_.clear();
  // 在 agent 线程里创建运行时，等它报告加载结果
  th_ = std::thread([this, bundleJs] { loop(bundleJs); });
  for (int i = 0; i < 800 && !running_ && startError_.empty(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  if (!running_) {
    if (err) *err = startError_.empty() ? "agent 启动超时" : startError_;
    stop();
    return false;
  }
  return true;
}

void AgentHost::loop(std::string bundle) {
  JSRuntime* rt = JS_NewRuntime();
  JS_SetMemoryLimit(rt, 96 * 1024 * 1024);
  JS_SetMaxStackSize(rt, 1024 * 1024);
  JSContext* ctx = JS_NewContext(rt);
  JS_SetContextOpaque(ctx, this);
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue bei = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, bei, "call", JS_NewCFunction(ctx, js_call, "call", 2));
  JS_SetPropertyStr(ctx, bei, "request", JS_NewCFunction(ctx, js_request, "request", 2));
  JS_SetPropertyStr(ctx, bei, "setTimer", JS_NewCFunction(ctx, js_set_timer, "setTimer", 2));
  JS_SetPropertyStr(ctx, bei, "clearTimer", JS_NewCFunction(ctx, js_clear_timer, "clearTimer", 1));
  JS_SetPropertyStr(ctx, bei, "log", JS_NewCFunction(ctx, js_log, "log", 2));
  JS_SetPropertyStr(ctx, bei, "now", JS_NewCFunction(ctx, js_now, "now", 0));
  JS_SetPropertyStr(ctx, global, "__bei", bei);

  auto runJobs = [&] {
    JSContext* c2;
    int r;
    while ((r = JS_ExecutePendingJob(rt, &c2)) != 0) {
      if (r < 0) {
        jsErrors_++;
        std::string e = exceptionText(c2);
        if (log_) log_("error", e);
      }
    }
  };

  JSValue res = JS_Eval(ctx, bundle.data(), bundle.size(), "agent.js", JS_EVAL_TYPE_GLOBAL);
  if (JS_IsException(res)) {
    startError_ = "agent 加载失败：" + exceptionText(ctx);
  }
  JS_FreeValue(ctx, res);
  runJobs();
  if (startError_.empty()) running_ = true;

  auto callGlobal = [&](const char* fn, int argc, JSValue* argv) {
    JSValue f = JS_GetPropertyStr(ctx, global, fn);
    if (JS_IsFunction(ctx, f)) {
      JSValue r = JS_Call(ctx, f, global, argc, argv);
      if (JS_IsException(r)) {
        jsErrors_++;
        std::string e = exceptionText(ctx);
        if (log_) log_("error", std::string(fn) + ": " + e);
      }
      JS_FreeValue(ctx, r);
    }
    JS_FreeValue(ctx, f);
    for (int i = 0; i < argc; i++) JS_FreeValue(ctx, argv[i]);
  };

  while (running_) {
    Task t{-1, {}, 0, 0};
    int64_t timerId = -1;
    {
      std::unique_lock<std::mutex> lk(mu_);
      for (;;) {
        if (stop_) break;
        if (!q_.empty()) { t = std::move(q_.front()); q_.pop_front(); break; }
        int64_t now = now_ms();
        if (!timers_.empty() && timers_.begin()->first <= now) {
          timerId = timers_.begin()->second;
          timers_.erase(timers_.begin());
          break;
        }
        if (timers_.empty()) cv_.wait(lk);
        else cv_.wait_for(lk, std::chrono::milliseconds(timers_.begin()->first - now));
      }
      if (stop_) break;
    }
    int64_t t0 = now_ms();
    if (timerId >= 0) {
      JSValue a[1] = {JS_NewInt64(ctx, timerId)};
      callGlobal("__beiTimer", 1, a);
    } else if (t.kind == 0) {
      JSValue a[1] = {JS_NewStringLen(ctx, t.a.data(), t.a.size())};
      callGlobal("__beiDispatch", 1, a);
    } else if (t.kind == 1) {
      JSValue a[3] = {JS_NewInt64(ctx, t.id), JS_NewInt32(ctx, t.status), JS_NewStringLen(ctx, t.a.data(), t.a.size())};
      callGlobal("__beiResolve", 3, a);
    }
    runJobs();
    busyMs_ += now_ms() - t0;
  }
  // 卸载即撤销：通知 JS 侧释放（AG-29 的精神，基础模式时整体停止）
  {
    JSValue a[1] = {JS_NewString(ctx, "stop")};
    callGlobal("__beiDispose", 1, a);
    runJobs();
  }
  JS_FreeValue(ctx, global);
  JS_FreeContext(ctx);
  JS_FreeRuntime(rt);
  running_ = false;
}
#endif

}  // namespace bei
