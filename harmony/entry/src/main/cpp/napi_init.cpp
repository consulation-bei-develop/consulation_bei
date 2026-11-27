// 鸿蒙腿的 Node-API 绑定（AR-44、AR-56）：只转发 bei_core.h 的几个函数。
// 主干从识别线程、agent 线程回调时，经线程安全函数切回 ArkTS 主线程。
#include <cstdlib>
#include <cstring>
#include <string>

#include "bei_core.h"
#include "napi/native_api.h"

namespace {

struct Msg {
  int kind;  // 0 事件 1 HTTP 2 OCR
  int64_t id;
  std::string text;
};

struct Ctx {
  bei_core* core = nullptr;
  napi_threadsafe_function tsfn[3] = {nullptr, nullptr, nullptr};
};

std::string str(napi_env env, napi_value v) {
  size_t n = 0;
  napi_get_value_string_utf8(env, v, nullptr, 0, &n);
  std::string s(n, '\0');
  napi_get_value_string_utf8(env, v, &s[0], n + 1, &n);
  return s;
}

napi_value mkstr(napi_env env, const std::string& s) {
  napi_value v;
  napi_create_string_utf8(env, s.data(), s.size(), &v);
  return v;
}

void callJs(napi_env env, napi_value fn, void*, void* data) {
  Msg* m = (Msg*)data;
  if (env && fn) {
    napi_value undefined, args[2];
    napi_get_undefined(env, &undefined);
    if (m->kind == 0) {
      args[0] = mkstr(env, m->text);
      napi_call_function(env, undefined, fn, 1, args, nullptr);
    } else {
      napi_create_int64(env, m->id, &args[0]);
      args[1] = mkstr(env, m->text);
      napi_call_function(env, undefined, fn, 2, args, nullptr);
    }
  }
  delete m;
}

void post(Ctx* c, int kind, int64_t id, const char* s) {
  if (!c->tsfn[kind]) return;
  napi_call_threadsafe_function(c->tsfn[kind], new Msg{kind, id, s ? s : ""}, napi_tsfn_nonblocking);
}
void onEvent(void* u, const char* json) { post((Ctx*)u, 0, 0, json); }
void onHttp(void* u, int64_t id, const char* json) { post((Ctx*)u, 1, id, json); }
void onOcr(void* u, int64_t id, const char* path) { post((Ctx*)u, 2, id, path); }

Ctx* ctxOf(napi_env env, napi_value v) {
  int64_t h = 0;
  napi_get_value_int64(env, v, &h);
  return (Ctx*)(intptr_t)h;
}

// create(config, onEvent, onHttp, onOcr): number
napi_value Create(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value args[4];
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  std::string cfg = str(env, args[0]);
  char* err = nullptr;
  bei_core* core = bei_core_create(cfg.c_str(), &err);
  if (!core) {
    napi_throw_error(env, nullptr, err ? err : "主干初始化失败");
    if (err) bei_core_free(err);
    return nullptr;
  }
  Ctx* c = new Ctx();
  c->core = core;
  const char* names[3] = {"bei_event", "bei_http", "bei_ocr"};
  for (int i = 0; i < 3; i++) {
    napi_value name = mkstr(env, names[i]);
    napi_create_threadsafe_function(env, args[i + 1], nullptr, name, 0, 1, nullptr, nullptr, nullptr, callJs, &c->tsfn[i]);
  }
  bei_core_set_callbacks(core, c, onEvent, onHttp, onOcr);
  napi_value out;
  napi_create_int64(env, (int64_t)(intptr_t)c, &out);
  return out;
}

napi_value Call(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2];
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  Ctx* c = ctxOf(env, args[0]);
  std::string req = str(env, args[1]);
  char* r = bei_core_call(c->core, req.c_str());
  napi_value out = mkstr(env, r);
  bei_core_free(r);
  return out;
}

napi_value FeedAudio(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2];
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  Ctx* c = ctxOf(env, args[0]);
  void* data = nullptr;
  size_t len = 0;
  napi_get_arraybuffer_info(env, args[1], &data, &len);
  if (data && len >= 2) bei_core_feed_audio(c->core, (const int16_t*)data, (int32_t)(len / 2), 16000);
  return nullptr;
}

napi_value HttpDone(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value args[4];
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  Ctx* c = ctxOf(env, args[0]);
  int64_t id = 0;
  int32_t status = 0;
  napi_get_value_int64(env, args[1], &id);
  napi_get_value_int32(env, args[2], &status);
  std::string body = str(env, args[3]);
  bei_core_http_done(c->core, id, status, body.c_str());
  return nullptr;
}

napi_value OcrDone(napi_env env, napi_callback_info info) {
  size_t argc = 3;
  napi_value args[3];
  napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
  Ctx* c = ctxOf(env, args[0]);
  int64_t id = 0;
  napi_get_value_int64(env, args[1], &id);
  std::string text = str(env, args[2]);
  bei_core_ocr_done(c->core, id, text.c_str());
  return nullptr;
}

napi_value Init(napi_env env, napi_value exports) {
  napi_property_descriptor desc[] = {
      {"create", nullptr, Create, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"call", nullptr, Call, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"feedAudio", nullptr, FeedAudio, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"httpDone", nullptr, HttpDone, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"ocrDone", nullptr, OcrDone, nullptr, nullptr, nullptr, napi_default, nullptr},
  };
  napi_define_properties(env, exports, sizeof(desc) / sizeof(desc[0]), desc);
  return exports;
}

napi_module beiModule = {1, 0, nullptr, Init, "bei", nullptr, {0}};
}  // namespace

extern "C" __attribute__((constructor)) void RegisterBeiModule(void) { napi_module_register(&beiModule); }
