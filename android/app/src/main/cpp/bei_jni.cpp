// JNI 绑定（AR-44、AR-56）：只转发 bei_core.h 的几个函数
#include <jni.h>
#include <android/log.h>

#include <string>

#include "bei_core.h"

namespace {
JavaVM* g_vm = nullptr;

struct Bridge {
  jobject listener = nullptr;  // global ref：NativeCore.Listener
  jmethodID onEvent = nullptr, onHttp = nullptr, onOcr = nullptr;
};

JNIEnv* env() {
  JNIEnv* e = nullptr;
  if (g_vm->GetEnv((void**)&e, JNI_VERSION_1_6) == JNI_OK) return e;
  // 主干的识别线程、agent 线程第一次回调时挂到 JVM 上（这些线程常驻，不再卸下）
  g_vm->AttachCurrentThreadAsDaemon(&e, nullptr);
  return e;
}

// UTF-8 → UTF-16（NewStringUTF 只认“改良 UTF-8”，表情等补充平面字符会出错）
jstring toJ(JNIEnv* e, const char* s) {
  std::u16string out;
  const unsigned char* p = (const unsigned char*)s;
  while (*p) {
    uint32_t cp;
    int n;
    if (*p < 0x80) { cp = *p; n = 1; }
    else if ((*p >> 5) == 6) { cp = *p & 0x1f; n = 2; }
    else if ((*p >> 4) == 14) { cp = *p & 0x0f; n = 3; }
    else if ((*p >> 3) == 30) { cp = *p & 0x07; n = 4; }
    else { p++; out.push_back(0xfffd); continue; }
    bool ok = true;
    for (int i = 1; i < n; i++) {
      if ((p[i] & 0xc0) != 0x80) { ok = false; break; }
      cp = (cp << 6) | (p[i] & 0x3f);
    }
    if (!ok) { p++; out.push_back(0xfffd); continue; }
    p += n;
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out.push_back((char16_t)(0xd800 + (cp >> 10)));
      out.push_back((char16_t)(0xdc00 + (cp & 0x3ff)));
    } else {
      out.push_back((char16_t)cp);
    }
  }
  return e->NewString((const jchar*)out.data(), (jsize)out.size());
}

std::string fromJ(JNIEnv* e, jstring s) {
  if (!s) return {};
  const jchar* c = e->GetStringChars(s, nullptr);
  jsize n = e->GetStringLength(s);
  std::string out;
  for (jsize i = 0; i < n; i++) {
    uint32_t cp = c[i];
    if (cp >= 0xd800 && cp < 0xdc00 && i + 1 < n) cp = 0x10000 + ((cp - 0xd800) << 10) + (c[++i] - 0xdc00);
    if (cp < 0x80) out.push_back((char)cp);
    else if (cp < 0x800) { out.push_back((char)(0xc0 | (cp >> 6))); out.push_back((char)(0x80 | (cp & 0x3f))); }
    else if (cp < 0x10000) { out.push_back((char)(0xe0 | (cp >> 12))); out.push_back((char)(0x80 | ((cp >> 6) & 0x3f))); out.push_back((char)(0x80 | (cp & 0x3f))); }
    else { out.push_back((char)(0xf0 | (cp >> 18))); out.push_back((char)(0x80 | ((cp >> 12) & 0x3f))); out.push_back((char)(0x80 | ((cp >> 6) & 0x3f))); out.push_back((char)(0x80 | (cp & 0x3f))); }
  }
  e->ReleaseStringChars(s, c);
  return out;
}

void cbEvent(void* u, const char* json) {
  auto* b = (Bridge*)u;
  JNIEnv* e = env();
  jstring s = toJ(e, json);
  e->CallVoidMethod(b->listener, b->onEvent, s);
  e->DeleteLocalRef(s);
  if (e->ExceptionCheck()) e->ExceptionClear();
}
void cbHttp(void* u, int64_t id, const char* json) {
  auto* b = (Bridge*)u;
  JNIEnv* e = env();
  jstring s = toJ(e, json);
  e->CallVoidMethod(b->listener, b->onHttp, (jlong)id, s);
  e->DeleteLocalRef(s);
  if (e->ExceptionCheck()) e->ExceptionClear();
}
void cbOcr(void* u, int64_t id, const char* path) {
  auto* b = (Bridge*)u;
  JNIEnv* e = env();
  jstring s = toJ(e, path);
  e->CallVoidMethod(b->listener, b->onOcr, (jlong)id, s);
  e->DeleteLocalRef(s);
  if (e->ExceptionCheck()) e->ExceptionClear();
}
}  // namespace

extern "C" {

JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
  g_vm = vm;
  return JNI_VERSION_1_6;
}

JNIEXPORT jlong JNICALL Java_com_consulationbei_app_core_NativeCore_create(JNIEnv* e, jclass, jstring config, jobject listener) {
  char* err = nullptr;
  std::string cfg = fromJ(e, config);
  bei_core* c = bei_core_create(cfg.c_str(), &err);
  if (!c) {
    std::string msg = err ? err : "主干初始化失败";
    if (err) bei_core_free(err);
    e->ThrowNew(e->FindClass("java/lang/IllegalStateException"), msg.c_str());
    return 0;
  }
  auto* b = new Bridge();
  b->listener = e->NewGlobalRef(listener);
  jclass cls = e->GetObjectClass(listener);
  b->onEvent = e->GetMethodID(cls, "onEvent", "(Ljava/lang/String;)V");
  b->onHttp = e->GetMethodID(cls, "onHttp", "(JLjava/lang/String;)V");
  b->onOcr = e->GetMethodID(cls, "onOcr", "(JLjava/lang/String;)V");
  bei_core_set_callbacks(c, b, cbEvent, cbHttp, cbOcr);
  return (jlong)(intptr_t)c;
}

JNIEXPORT jstring JNICALL Java_com_consulationbei_app_core_NativeCore_call(JNIEnv* e, jclass, jlong h, jstring req) {
  std::string r = fromJ(e, req);
  char* out = bei_core_call((bei_core*)(intptr_t)h, r.c_str());
  jstring s = toJ(e, out);
  bei_core_free(out);
  return s;
}

JNIEXPORT void JNICALL Java_com_consulationbei_app_core_NativeCore_feedAudio(JNIEnv* e, jclass, jlong h, jshortArray pcm, jint n, jint rate) {
  jshort* p = e->GetShortArrayElements(pcm, nullptr);
  bei_core_feed_audio((bei_core*)(intptr_t)h, (const int16_t*)p, n, rate);
  e->ReleaseShortArrayElements(pcm, p, JNI_ABORT);
}

JNIEXPORT void JNICALL Java_com_consulationbei_app_core_NativeCore_httpDone(JNIEnv* e, jclass, jlong h, jlong id, jint status, jstring body) {
  std::string b = fromJ(e, body);
  bei_core_http_done((bei_core*)(intptr_t)h, id, status, b.c_str());
}

JNIEXPORT void JNICALL Java_com_consulationbei_app_core_NativeCore_ocrDone(JNIEnv* e, jclass, jlong h, jlong id, jstring text) {
  std::string t = fromJ(e, text);
  bei_core_ocr_done((bei_core*)(intptr_t)h, id, t.c_str());
}

}  // extern "C"
