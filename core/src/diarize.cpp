#include "diarize.hpp"

#include <algorithm>
#include <cstring>
#include <map>

#include "sherpa-onnx/c-api/c-api.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace bei {

int dominantSpeaker(const std::vector<DiarSeg>& segments, int64_t startMs, int64_t endMs) {
  std::map<int, int64_t> coverage;
  for (const auto& segment : segments) {
    int64_t overlap = std::min(endMs, segment.endMs) - std::max(startMs, segment.startMs);
    if (segment.speaker > 0 && overlap > 0) coverage[segment.speaker] += overlap;
  }
  int speaker = 0;
  int64_t best = 0, runnerUp = 0;
  for (const auto& [id, duration] : coverage) {
    if (duration > best) {
      runnerUp = best;
      best = duration;
      speaker = id;
    } else {
      runnerUp = std::max(runnerUp, duration);
    }
  }
  return best >= 200 && best * 5 >= (endMs - startMs) * 3 && best > runnerUp * 2 ? speaker : 0;
}

struct DiarApi {
  void* lib = nullptr;
#define BEI_FN(name) decltype(&::name) name = nullptr;
  BEI_FN(SherpaOnnxCreateOfflineSpeakerDiarization)
  BEI_FN(SherpaOnnxDestroyOfflineSpeakerDiarization)
  BEI_FN(SherpaOnnxOfflineSpeakerDiarizationProcess)
  BEI_FN(SherpaOnnxOfflineSpeakerDiarizationResultGetNumSegments)
  BEI_FN(SherpaOnnxOfflineSpeakerDiarizationResultSortByStartTime)
  BEI_FN(SherpaOnnxOfflineSpeakerDiarizationDestroySegment)
  BEI_FN(SherpaOnnxOfflineSpeakerDiarizationDestroyResult)
#undef BEI_FN
  void* sym(const char* n) {
#ifdef _WIN32
    return (void*)GetProcAddress((HMODULE)lib, n);
#else
    return dlsym(lib, n);
#endif
  }
  bool open(std::string path) {
#ifdef _WIN32
    if (path.empty()) path = "sherpa-onnx-c-api.dll";
    for (auto& ch : path) if (ch == '/') ch = '\\';
    bool full = path.find('\\') != std::string::npos;
    lib = (void*)LoadLibraryExA(path.c_str(), nullptr, full ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
#else
    if (path.empty()) path = "libsherpa-onnx-c-api.so";
    lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
    if (!lib) return false;
#define BEI_LOAD(name) name = reinterpret_cast<decltype(name)>(sym(#name));
    BEI_LOAD(SherpaOnnxCreateOfflineSpeakerDiarization) BEI_LOAD(SherpaOnnxDestroyOfflineSpeakerDiarization)
    BEI_LOAD(SherpaOnnxOfflineSpeakerDiarizationProcess) BEI_LOAD(SherpaOnnxOfflineSpeakerDiarizationResultGetNumSegments)
    BEI_LOAD(SherpaOnnxOfflineSpeakerDiarizationResultSortByStartTime) BEI_LOAD(SherpaOnnxOfflineSpeakerDiarizationDestroySegment)
    BEI_LOAD(SherpaOnnxOfflineSpeakerDiarizationDestroyResult)
#undef BEI_LOAD
    return SherpaOnnxCreateOfflineSpeakerDiarization && SherpaOnnxOfflineSpeakerDiarizationProcess;
  }
  void close() {
    if (!lib) return;
#ifdef _WIN32
    FreeLibrary((HMODULE)lib);
#else
    dlclose(lib);
#endif
    lib = nullptr;
  }
};

Diarizer::~Diarizer() { unload(); }

bool Diarizer::load(const json& cfg, std::string* err) {
  unload();
  std::string seg = cfg.value("segmentationModel", ""), spk = cfg.value("speakerModel", "");
  if (seg.empty() || spk.empty()) { if (err) *err = "缺少分段模型或声纹模型"; return false; }
  api_ = new DiarApi();
  if (!api_->open(cfg.value("libPath", ""))) { if (err) *err = "识别库里没有说话人分离接口"; delete api_; api_ = nullptr; return false; }
  SherpaOnnxOfflineSpeakerDiarizationConfig c;
  std::memset(&c, 0, sizeof c);
  c.segmentation.pyannote.model = seg.c_str();
  c.segmentation.num_threads = cfg.value("threads", 2);
  c.segmentation.provider = "cpu";
  c.embedding.model = spk.c_str();
  c.embedding.num_threads = cfg.value("threads", 2);
  c.embedding.provider = "cpu";
  c.clustering.num_clusters = -1;  // 人数未知
  c.clustering.threshold = cfg.value("diarThreshold", 0.5f);  // 合成对话实测 0.5 时各人都分得开（TT-12）
  c.min_duration_on = 0.3f;
  c.min_duration_off = 0.5f;
  sd_ = api_->SherpaOnnxCreateOfflineSpeakerDiarization(&c);
  if (!sd_) { if (err) *err = "说话人分离模型加载失败"; api_->close(); delete api_; api_ = nullptr; return false; }
  return true;
}

void Diarizer::unload() {
  if (api_) {
    if (sd_) api_->SherpaOnnxDestroyOfflineSpeakerDiarization((const SherpaOnnxOfflineSpeakerDiarization*)sd_);
    api_->close();
    delete api_;
  }
  api_ = nullptr;
  sd_ = nullptr;
}

std::vector<DiarSeg> Diarizer::run(const std::vector<int16_t>& pcm, int64_t startMs) {
  std::vector<DiarSeg> out;
  if (!sd_ || pcm.size() < 16000) return out;
  std::vector<float> f(pcm.size());
  for (size_t i = 0; i < pcm.size(); i++) f[i] = pcm[i] / 32768.0f;
  auto sd = (const SherpaOnnxOfflineSpeakerDiarization*)sd_;
  const SherpaOnnxOfflineSpeakerDiarizationResult* r = api_->SherpaOnnxOfflineSpeakerDiarizationProcess(sd, f.data(), (int32_t)f.size());
  if (!r) return out;
  int n = api_->SherpaOnnxOfflineSpeakerDiarizationResultGetNumSegments(r);
  const SherpaOnnxOfflineSpeakerDiarizationSegment* s = api_->SherpaOnnxOfflineSpeakerDiarizationResultSortByStartTime(r);
  for (int i = 0; i < n && s; i++)
    out.push_back({startMs + (int64_t)(s[i].start * 1000), startMs + (int64_t)(s[i].end * 1000), s[i].speaker});
  if (s) api_->SherpaOnnxOfflineSpeakerDiarizationDestroySegment(s);
  api_->SherpaOnnxOfflineSpeakerDiarizationDestroyResult(r);
  return out;
}

std::vector<int> tpst(const std::string& text, const std::string& tagged, double maxEditRatio) {
  std::u32string ref = utf8_to_u32(text), tg = utf8_to_u32(tagged);
  std::u32string hyp;
  std::vector<int> hypSpk;
  int cur = 0;
  for (size_t i = 0; i < tg.size(); i++) {
    if (tg[i] == U'<') {  // <数字>
      size_t j = i + 1;
      int v = 0;
      bool num = false;
      while (j < tg.size() && tg[j] >= U'0' && tg[j] <= U'9') { v = v * 10 + (int)(tg[j] - U'0'); j++; num = true; }
      if (num && j < tg.size() && tg[j] == U'>') { cur = v; i = j; continue; }
    }
    if (tg[i] == U' ') continue;
    hyp.push_back(tg[i]);
    hypSpk.push_back(cur);
  }
  size_t n = ref.size(), m = hyp.size();
  if (n == 0 || m == 0) return {};
  // 编辑距离对齐，回溯得到原文每个字对应的模型输出字
  std::vector<std::vector<int>> d(n + 1, std::vector<int>(m + 1));
  for (size_t i = 0; i <= n; i++) d[i][0] = (int)i;
  for (size_t j = 0; j <= m; j++) d[0][j] = (int)j;
  for (size_t i = 1; i <= n; i++)
    for (size_t j = 1; j <= m; j++)
      d[i][j] = std::min({d[i - 1][j] + 1, d[i][j - 1] + 1, d[i - 1][j - 1] + (ref[i - 1] != hyp[j - 1])});
  if (d[n][m] > maxEditRatio * (double)n) return {};
  std::vector<int> spk(n, -1);
  size_t i = n, j = m;
  while (i > 0 && j > 0) {
    if (d[i][j] == d[i - 1][j - 1] + (ref[i - 1] != hyp[j - 1])) { spk[i - 1] = hypSpk[j - 1]; i--; j--; }
    else if (d[i][j] == d[i - 1][j] + 1) { i--; }
    else { j--; }
  }
  // 没对上的字沿用前一个字（开头的沿用后一个）的说话人
  for (size_t k = 0; k < n; k++) if (spk[k] < 0 && k > 0) spk[k] = spk[k - 1];
  for (size_t k = n; k-- > 0;) if (spk[k] < 0 && k + 1 < n) spk[k] = spk[k + 1];
  for (auto& v : spk) if (v < 0) v = hypSpk.empty() ? 0 : hypSpk[0];
  return spk;
}

}  // namespace bei
