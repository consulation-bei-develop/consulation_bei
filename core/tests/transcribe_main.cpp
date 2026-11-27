// bei_transcribe：用主干同一套端侧识别与说话人聚类转写一个 WAV，输出 JSON（TT-5）
// 用法：bei_transcribe <16k单声道.wav> <识别模型目录> <识别库路径> [说话人模型.onnx] > 结果.json
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>

#include "bei_core.h"
#include "util.hpp"

using bei::json;

static json call(bei_core* c, const std::string& m, const json& p = json::object()) {
  json req = {{"method", m}, {"params", p}};
  char* s = bei_core_call(c, req.dump().c_str());
  json r = json::parse(s);
  bei_core_free(s);
  return r;
}

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
static std::vector<std::string> utf8Args() {
  int n = 0;
  LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &n);
  std::vector<std::string> out;
  for (int i = 0; i < n; i++) {
    int len = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, nullptr, 0, nullptr, nullptr);
    std::string s(len > 0 ? len - 1 : 0, ' ');
    WideCharToMultiByte(CP_UTF8, 0, w[i], -1, &s[0], len, nullptr, nullptr);
    out.push_back(s);
  }
  LocalFree(w);
  return out;
}
#endif

int main(int argc, char** argvA) {
#ifdef _WIN32
  std::vector<std::string> args = utf8Args();
#else
  std::vector<std::string> args(argvA, argvA + argc);
#endif
  std::vector<const char*> argvv;
  for (auto& a : args) argvv.push_back(a.c_str());
  const char** argv = argvv.data();
  if (argc < 4) {
    std::fprintf(stderr, "用法：bei_transcribe <wav> <模型目录> <识别库> [说话人模型]\n");
    return 2;
  }
  std::string wavPath = argv[1], dir = argv[2];
  namespace fs = std::filesystem;
  std::string data = (fs::temp_directory_path() / ("bei-tr-" + std::to_string(bei::now_ms()))).string();
  json cfg = {{"dataDir", data}};
  bei_core* c = bei_core_create(cfg.dump().c_str(), nullptr);
  if (!c) return 1;
  json acfg = {{"encoder", dir + "/encoder.int8.onnx"}, {"decoder", dir + "/decoder.int8.onnx"}, {"tokens", dir + "/tokens.txt"},
               {"libPath", argv[3]}, {"threads", 4}};
  if (argc > 4) acfg["speakerModel"] = argv[4];
  if (argc > 5) acfg["segmentationModel"] = argv[5];  // 给了分段模型就跑 DA-30 的声纹分离
  if (const char* ep = getenv("BEI_ENDPOINT")) acfg["endpointSilence"] = atof(ep);  // 断句停顿（秒），调参用
  call(c, "asr.load", acfg);
  if (const char* fr = getenv("BEI_FRONT")) {
    // DA-36：BEI_FRONT=off 关闭前端，weak/strong 选档，用来和不开前端对比
    std::string v = fr;
    json af = v == "off" ? json{{"denoise", "off"}, {"voiceEnhance", false}} : json{{"denoise", v}, {"voiceEnhance", true}};
    call(c, "settings.set", {{"patch", {{"audioFront", af}}}});
  }
  for (int i = 0; i < 600 && call(c, "snapshot")["data"]["asr"]["ready"] != true; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  if (call(c, "snapshot")["data"]["asr"]["ready"] != true) { std::fprintf(stderr, "识别未就绪\n"); return 1; }
  std::vector<uint8_t> wav;
  if (!bei::read_file(wavPath, wav) || wav.size() <= 44) { std::fprintf(stderr, "读不到 wav\n"); return 1; }
  size_t n = (wav.size() - 44) / 2;
  const int16_t* pcm = (const int16_t*)(wav.data() + 44);
  call(c, "recording.set", {{"on", true}});
  call(c, "notice.record", {{"kind", "recording"}, {"target", "本人"}});
  int64_t t0 = bei::now_ms();
  for (size_t i = 0; i < n; i += 1600) {
    bei_core_feed_audio(c, pcm + i, (int32_t)std::min<size_t>(1600, n - i), 16000);
    // 比实时快地喂，但让识别积压不超过 20 秒
    while (call(c, "asr.status")["data"].value("backlogMs", 0) > 20000) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  std::vector<int16_t> silence(16000 * 2, 0);
  bei_core_feed_audio(c, silence.data(), (int32_t)silence.size(), 16000);
  call(c, "recording.set", {{"on", false}});
  size_t last = 0;
  int stable = 0;
  while (stable < 30) {  // 3 秒内没有新句子就算结束
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    size_t k = call(c, "snapshot")["data"]["utterances"].size();
    if (k == last) stable++; else { stable = 0; last = k; }
  }
  int64_t ms = bei::now_ms() - t0;
  int64_t diarMs = 0;
  if (argc > 5) {
    int before = call(c, "snapshot")["data"]["asr"]["diarization"].value("runs", 0);
    call(c, "diarize.run");
    for (int i = 0; i < 1200 && call(c, "snapshot")["data"]["asr"]["diarization"].value("runs", 0) == before; i++)
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    diarMs = call(c, "snapshot")["data"]["asr"]["diarization"].value("lastMs", 0);
  }
  json s = call(c, "snapshot")["data"];
  json out = json::array();
  int64_t base = -1;
  for (auto& u : s["utterances"]) {
    if (u.value("kind", "") != "speech") continue;
    if (base < 0) base = u.value("start", (int64_t)0);
  }
  // 录音时钟从第一个样本开始，这里换算成相对音频开头的秒数
  json asr = s["asr"];
  json rows = call(c, "transcript.rows", {{"withSpeakers", true}})["rows"];  // 按 AI 赋能模式的样子输出（带说话人、拆段）
  for (auto& u : rows) {
    if (u.value("kind", "") != "speech") continue;
    out.push_back({{"start", (u.value("start", (int64_t)0) - s["recording"].value("since", (int64_t)0)) / 1000.0},
                   {"end", (u.value("end", (int64_t)0) - s["recording"].value("since", (int64_t)0)) / 1000.0},
                   {"speaker", u.value("speaker", 0)}, {"label", u.value("label", "")}, {"text", u.value("text", "")}, {"low", u.value("low", false)}});
  }
  std::printf("%s\n", json({{"wav", wavPath}, {"ms", ms}, {"diarMs", diarMs}, {"asr", asr}, {"utterances", out}}).dump(1).c_str());
  bei_core_destroy(c);
  std::error_code ec;
  fs::remove_all(data, ec);
  return 0;
}
