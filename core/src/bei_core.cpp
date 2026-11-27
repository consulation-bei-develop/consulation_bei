#include "bei_core.h"

#include <cstdlib>
#include <cstring>

#include "engine.hpp"

struct bei_core {
  bei::Engine* engine;
};

static char* dup(const std::string& s) {
  char* p = (char*)std::malloc(s.size() + 1);
  std::memcpy(p, s.data(), s.size());
  p[s.size()] = 0;
  return p;
}

extern "C" {

bei_core* bei_core_create(const char* config_json, char** error_out) {
  bei::json cfg = bei::json::parse(config_json ? config_json : "{}", nullptr, false);
  if (cfg.is_discarded()) {
    if (error_out) *error_out = dup("config 不是合法 JSON");
    return nullptr;
  }
  auto* e = new bei::Engine(cfg);
  if (!e->ok()) {
    if (error_out) *error_out = dup(e->error());
    delete e;
    return nullptr;
  }
  return new bei_core{e};
}

void bei_core_destroy(bei_core* c) {
  if (!c) return;
  delete c->engine;
  delete c;
}

void bei_core_set_callbacks(bei_core* c, void* user, bei_event_cb ev, bei_http_cb http, bei_ocr_cb ocr) {
  if (!c) return;
  bei::HostCallbacks cb;
  cb.user = user;
  cb.event = ev;
  cb.http = http;
  cb.ocr = ocr;
  c->engine->setCallbacks(cb);
}

char* bei_core_call(bei_core* c, const char* request_json) {
  if (!c) return dup("{\"ok\":false,\"error\":\"core is null\"}");
  bei::json req = bei::json::parse(request_json ? request_json : "{}", nullptr, false);
  if (req.is_discarded() || !req.contains("method")) return dup("{\"ok\":false,\"error\":\"bad request\"}");
  bei::json r = c->engine->call(req["method"].get<std::string>(), req.value("params", bei::json::object()));
  return dup(r.dump(-1, ' ', false, bei::json::error_handler_t::replace));
}

void bei_core_free(char* s) { std::free(s); }

void bei_core_feed_audio(bei_core* c, const int16_t* pcm, int32_t n, int32_t rate) {
  if (c && pcm) c->engine->feedAudio(pcm, n, rate);
}
void bei_core_http_done(bei_core* c, int64_t id, int32_t status, const char* body) {
  if (c) c->engine->httpDone(id, status, body ? body : "");
}
void bei_core_ocr_done(bei_core* c, int64_t id, const char* text) {
  if (c) c->engine->ocrDone(id, text ? text : "");
}
const char* bei_core_version(void) { return "0.1.0"; }

}  // extern "C"
