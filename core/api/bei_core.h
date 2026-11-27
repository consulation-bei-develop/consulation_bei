/* 狈助手共享主干对外 C 接口（AR-44、AR-56）
 * 两条腿（Android JNI、鸿蒙 Node-API）只通过这几个函数与主干通信。
 * 所有业务命令走 bei_core_call：请求 {"method": "...", "params": {...}}，返回 {"ok": bool, ...}。
 * 字符串一律 UTF-8；bei_core_call 返回的字符串用 bei_core_free 释放。 */
#ifndef BEI_CORE_H
#define BEI_CORE_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bei_core bei_core;

/* 主干 → 腿的事件：{"type":"snapshot"|"partial"|"toast"|"vibrate", ...} */
typedef void (*bei_event_cb)(void* user, const char* event_json);
/* 主干请腿发 HTTPS：{"url","method","headers":{},"body","timeoutMs"}；完成后调用 bei_core_http_done */
typedef void (*bei_http_cb)(void* user, int64_t request_id, const char* request_json);
/* 主干请腿做本地 OCR（AR-61）；完成后调用 bei_core_ocr_done */
typedef void (*bei_ocr_cb)(void* user, int64_t request_id, const char* image_path);

/* config_json：{"dataDir","cacheDir","assetsDir","dbKeyHex","agentBundleJs"|"agentBundlePath"}
 * 失败时返回 NULL，并把原因写进 error_out（可为 NULL，用 bei_core_free 释放）。 */
bei_core* bei_core_create(const char* config_json, char** error_out);
void bei_core_destroy(bei_core* core);
void bei_core_set_callbacks(bei_core* core, void* user, bei_event_cb on_event, bei_http_cb on_http, bei_ocr_cb on_ocr);

char* bei_core_call(bei_core* core, const char* request_json);
void bei_core_free(char* s);

/* 录音：16 kHz 单声道 16 位 PCM（AR-58） */
void bei_core_feed_audio(bei_core* core, const int16_t* pcm, int32_t samples, int32_t sample_rate);
void bei_core_http_done(bei_core* core, int64_t request_id, int32_t status, const char* body);
void bei_core_ocr_done(bei_core* core, int64_t request_id, const char* text);

const char* bei_core_version(void);

#ifdef __cplusplus
}
#endif
#endif
