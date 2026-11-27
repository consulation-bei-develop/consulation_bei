#include "asr.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "sherpa-onnx/c-api/c-api.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace bei {

// 只解析用到的函数；类型取自官方头文件，库在运行时加载（AR-60）
struct SherpaApi {
  void* lib = nullptr;
#define BEI_FN(name) decltype(&::name) name = nullptr;
  BEI_FN(SherpaOnnxCreateOnlineRecognizer)
  BEI_FN(SherpaOnnxDestroyOnlineRecognizer)
  BEI_FN(SherpaOnnxCreateOnlineStream)
  BEI_FN(SherpaOnnxDestroyOnlineStream)
  BEI_FN(SherpaOnnxOnlineStreamAcceptWaveform)
  BEI_FN(SherpaOnnxIsOnlineStreamReady)
  BEI_FN(SherpaOnnxDecodeOnlineStream)
  BEI_FN(SherpaOnnxGetOnlineStreamResult)
  BEI_FN(SherpaOnnxDestroyOnlineRecognizerResult)
  BEI_FN(SherpaOnnxOnlineStreamIsEndpoint)
  BEI_FN(SherpaOnnxOnlineStreamReset)
  BEI_FN(SherpaOnnxOnlineStreamInputFinished)
  BEI_FN(SherpaOnnxCreateSpeakerEmbeddingExtractor)
  BEI_FN(SherpaOnnxDestroySpeakerEmbeddingExtractor)
  BEI_FN(SherpaOnnxSpeakerEmbeddingExtractorDim)
  BEI_FN(SherpaOnnxSpeakerEmbeddingExtractorCreateStream)
  BEI_FN(SherpaOnnxSpeakerEmbeddingExtractorIsReady)
  BEI_FN(SherpaOnnxSpeakerEmbeddingExtractorComputeEmbedding)
  BEI_FN(SherpaOnnxSpeakerEmbeddingExtractorDestroyEmbedding)
#undef BEI_FN

  void* sym(const char* n) {
#ifdef _WIN32
    return (void*)GetProcAddress((HMODULE)lib, n);
#else
    return dlsym(lib, n);
#endif
  }
  bool open(const std::string& path, std::string* err) {
    std::vector<std::string> names;
    if (!path.empty()) names.push_back(path);
#ifdef _WIN32
    names.push_back("sherpa-onnx-c-api.dll");
#else
    names.push_back("libsherpa-onnx-c-api.so");
#endif
    for (auto& n : names) {
#ifdef _WIN32
      // 给了完整路径时，让它的依赖（onnxruntime.dll）从同一目录加载
      bool full = n.find_first_of("\\/") != std::string::npos;
      std::string wpath = n;
      for (auto& ch : wpath) if (ch == '/') ch = '\\';  // 该标志不接受正斜杠
      lib = (void*)LoadLibraryExA(wpath.c_str(), nullptr, full ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
#else
      lib = dlopen(n.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
      if (lib) break;
    }
    if (!lib) { if (err) *err = "找不到 sherpa-onnx 识别库"; return false; }
#define BEI_LOAD(name) name = reinterpret_cast<decltype(name)>(sym(#name));
    BEI_LOAD(SherpaOnnxCreateOnlineRecognizer) BEI_LOAD(SherpaOnnxDestroyOnlineRecognizer)
    BEI_LOAD(SherpaOnnxCreateOnlineStream) BEI_LOAD(SherpaOnnxDestroyOnlineStream)
    BEI_LOAD(SherpaOnnxOnlineStreamAcceptWaveform) BEI_LOAD(SherpaOnnxIsOnlineStreamReady)
    BEI_LOAD(SherpaOnnxDecodeOnlineStream) BEI_LOAD(SherpaOnnxGetOnlineStreamResult)
    BEI_LOAD(SherpaOnnxDestroyOnlineRecognizerResult) BEI_LOAD(SherpaOnnxOnlineStreamIsEndpoint)
    BEI_LOAD(SherpaOnnxOnlineStreamReset) BEI_LOAD(SherpaOnnxOnlineStreamInputFinished)
    BEI_LOAD(SherpaOnnxCreateSpeakerEmbeddingExtractor) BEI_LOAD(SherpaOnnxDestroySpeakerEmbeddingExtractor)
    BEI_LOAD(SherpaOnnxSpeakerEmbeddingExtractorDim) BEI_LOAD(SherpaOnnxSpeakerEmbeddingExtractorCreateStream)
    BEI_LOAD(SherpaOnnxSpeakerEmbeddingExtractorIsReady) BEI_LOAD(SherpaOnnxSpeakerEmbeddingExtractorComputeEmbedding)
    BEI_LOAD(SherpaOnnxSpeakerEmbeddingExtractorDestroyEmbedding)
#undef BEI_LOAD
    if (!SherpaOnnxCreateOnlineRecognizer || !SherpaOnnxGetOnlineStreamResult || !SherpaOnnxOnlineStreamIsEndpoint) {
      if (err) *err = "识别库缺少接口";
      return false;
    }
    return true;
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

Asr::~Asr() { unload(); }

bool Asr::load(const json& cfg, std::string* err) {
  unload();
  api_ = new SherpaApi();
  if (!api_->open(cfg.value("libPath", ""), err)) {
    lastError_ = err ? *err : "load failed";
    delete api_; api_ = nullptr;
    return false;
  }
  std::string enc = cfg.value("encoder", ""), dec = cfg.value("decoder", ""), tok = cfg.value("tokens", "");
  SherpaOnnxOnlineRecognizerConfig c;
  std::memset(&c, 0, sizeof c);
  c.feat_config.sample_rate = 16000;
  c.feat_config.feature_dim = 80;
  c.model_config.paraformer.encoder = enc.c_str();
  c.model_config.paraformer.decoder = dec.c_str();
  c.model_config.tokens = tok.c_str();
  c.model_config.num_threads = cfg.value("threads", 2);
  c.model_config.provider = "cpu";
  c.decoding_method = "greedy_search";
  c.enable_endpoint = 1;
  c.rule1_min_trailing_silence = 2.4f;
  // DA-42 调整：短静音不再收口。端点阈值放到窗长之外，收口只由 2.25 秒窗和能量谷决定
  c.rule2_min_trailing_silence = cfg.value("endpointSilence", 2.5f);
  c.rule3_min_utterance_length = cfg.value("endpointMax", 2.5f);
  recognizer_ = api_->SherpaOnnxCreateOnlineRecognizer(&c);
  if (!recognizer_) {
    lastError_ = "模型加载失败，请检查模型文件";
    if (err) *err = lastError_;
    api_->close(); delete api_; api_ = nullptr;
    return false;
  }
  stream_ = api_->SherpaOnnxCreateOnlineStream((const SherpaOnnxOnlineRecognizer*)recognizer_);
  std::string spk = cfg.value("speakerModel", "");
  if (!spk.empty() && api_->SherpaOnnxCreateSpeakerEmbeddingExtractor) {
    SherpaOnnxSpeakerEmbeddingExtractorConfig sc;
    std::memset(&sc, 0, sizeof sc);
    sc.model = spk.c_str();
    sc.num_threads = 1;
    sc.provider = "cpu";
    extractor_ = api_->SherpaOnnxCreateSpeakerEmbeddingExtractor(&sc);
  }
  modelName_ = cfg.value("name", "paraformer");
  stop_ = false;
  ready_ = true;
  th_ = std::thread([this] { loop(); });
  return true;
}

void Asr::unload() {
  if (th_.joinable()) {
    { std::lock_guard<std::mutex> g(mu_); stop_ = true; }
    cv_.notify_all();
    th_.join();
  }
  ready_ = false;
  if (api_) {
    if (stream_) api_->SherpaOnnxDestroyOnlineStream((const SherpaOnnxOnlineStream*)stream_);
    if (recognizer_) api_->SherpaOnnxDestroyOnlineRecognizer((const SherpaOnnxOnlineRecognizer*)recognizer_);
    if (extractor_ && api_->SherpaOnnxDestroySpeakerEmbeddingExtractor)
      api_->SherpaOnnxDestroySpeakerEmbeddingExtractor((const SherpaOnnxSpeakerEmbeddingExtractor*)extractor_);
    api_->close();
    delete api_;
  }
  api_ = nullptr; stream_ = recognizer_ = extractor_ = nullptr;
  q_.clear();
}

void Asr::feed(const int16_t* pcm, size_t n, int64_t startMs) {
  if (!ready_) return;
  Chunk c;
  c.f.resize(n);
  for (size_t i = 0; i < n; i++) c.f[i] = pcm[i] / 32768.0f;
  c.startMs = startMs;
  c.flush = false;
  {
    std::lock_guard<std::mutex> g(mu_);
    // 识别跟不上时先排队（最多约 10 分钟）；真溢出才丢最旧的，并把缺口记下来提示医生、之后补转（RE-23）
    queued_ += c.f.size();
    q_.push_back(std::move(c));
    while (queued_ > (size_t)16000 * 600 && !q_.empty()) {
      Chunk& old = q_.front();
      int64_t end = old.startMs + (int64_t)old.f.size() * 1000 / 16000;
      if (!gaps_.empty() && gaps_.back().second >= old.startMs - 50) gaps_.back().second = end;
      else gaps_.push_back({old.startMs, end});
      queued_ -= old.f.size();
      q_.pop_front();
    }
  }
  cv_.notify_one();
}

void Asr::flush() {
  if (!ready_) return;
  { std::lock_guard<std::mutex> g(mu_); q_.push_back(Chunk{{}, lastMs_, true}); }
  cv_.notify_one();
}

json Asr::status() const {
  std::lock_guard<std::mutex> g(const_cast<std::mutex&>(mu_));
  json gaps = json::array();
  for (auto& [a, e] : gaps_) gaps.push_back({{"from", a}, {"to", e}});
  return {{"ready", ready_.load()}, {"model", modelName_}, {"speakerModel", extractor_ != nullptr}, {"error", lastError_},
          {"speakers", centroids_.size()}, {"backlogMs", (int64_t)(queued_ * 1000 / 16000)}, {"gaps", gaps}};
}

void Asr::loop() {
  for (;;) {
    Chunk c;
    {
      std::unique_lock<std::mutex> lk(mu_);
      cv_.wait(lk, [&] { return stop_ || !q_.empty(); });
      if (stop_) return;
      c = std::move(q_.front());
      q_.pop_front();
      queued_ -= c.f.size();
    }
    if (c.flush) { finishUtterance(lastMs_); continue; }
    decodeChunk(c.f, c.startMs);
  }
}

void Asr::decodeChunk(const std::vector<float>& f, int64_t startMs) {
  auto rec = (const SherpaOnnxOnlineRecognizer*)recognizer_;
  auto st = (const SherpaOnnxOnlineStream*)stream_;
  api_->SherpaOnnxOnlineStreamAcceptWaveform(st, 16000, f.data(), (int32_t)f.size());
  lastMs_ = startMs + (int64_t)f.size() * 1000 / 16000;
  while (api_->SherpaOnnxIsOnlineStreamReady(rec, st)) api_->SherpaOnnxDecodeOnlineStream(rec, st);
  const SherpaOnnxOnlineRecognizerResult* r = api_->SherpaOnnxGetOnlineStreamResult(rec, st);
  std::string text = (r && r->text) ? r->text : "";
  if (r) api_->SherpaOnnxDestroyOnlineRecognizerResult(r);
  double e = 0;
  for (float x : f) e += (double)x * (double)x;
  float rms = std::sqrt((float)(e / std::max<size_t>(1, f.size())));
  bool speech = rms > 0.02f || !text.empty();
  if (uttStartMs_ < 0) {
    preroll_.insert(preroll_.end(), f.begin(), f.end());
    size_t maxPre = 16000 * 200 / 1000;
    if (preroll_.size() > maxPre) preroll_.erase(preroll_.begin(), preroll_.begin() + (long)(preroll_.size() - maxPre));
    if (!speech) {
      if (api_->SherpaOnnxOnlineStreamIsEndpoint(rec, st)) {
        api_->SherpaOnnxOnlineStreamReset(rec, st);
        partial_.clear();
        if (onPartial_) onPartial_("");
      }
      return;
    }
    size_t pre = preroll_.size() - f.size();
    uttStartMs_ = startMs - (int64_t)pre * 1000 / 16000;
    uttPcm_ = preroll_;
    preroll_.clear();
    peakRms_ = rms;
  } else {
    uttPcm_.insert(uttPcm_.end(), f.begin(), f.end());
    if (rms > peakRms_) peakRms_ = rms;
  }
  if (!text.empty() && text != partial_) {
    partial_ = std::move(text);
    if (onPartial_) onPartial_(partial_);
  }
  int lenMs = (int)(uttPcm_.size() * 1000 / 16000);
  // DA-42 调整：开窗之后不再用 0.45 秒端点收口，只按 2.25 秒窗和能量谷收口
  if (asrWindowShouldClose(lenMs, rms, peakRms_)) finishUtterance(lastMs_);
}

std::string Asr::recognize(const std::vector<int16_t>& pcm, int timeoutMs) {
  if (!ready_) return "";
  std::vector<float> f(pcm.size());
  for (size_t i = 0; i < pcm.size(); i++) f[i] = pcm[i] / 32768.0f;
  return rescore(f, now_ms() + timeoutMs);
}

std::string Asr::rescore(const std::vector<float>& pcm, int64_t deadlineMs) {
  if (!api_ || !recognizer_ || pcm.empty() || !api_->SherpaOnnxCreateOnlineStream || !api_->SherpaOnnxOnlineStreamInputFinished)
    return "";
  if (now_ms() >= deadlineMs) return "";
  auto rec = (const SherpaOnnxOnlineRecognizer*)recognizer_;
  const SherpaOnnxOnlineStream* st = api_->SherpaOnnxCreateOnlineStream(rec);
  if (!st) return "";
  const int step = 16000;
  auto decode = [&] {
    while (now_ms() < deadlineMs && api_->SherpaOnnxIsOnlineStreamReady(rec, st)) api_->SherpaOnnxDecodeOnlineStream(rec, st);
  };
  for (size_t i = 0; i < pcm.size() && now_ms() < deadlineMs; i += (size_t)step) {
    int n = (int)std::min(pcm.size() - i, (size_t)step);
    api_->SherpaOnnxOnlineStreamAcceptWaveform(st, 16000, pcm.data() + i, n);
    decode();
  }
  std::string text;
  if (now_ms() < deadlineMs) {
    api_->SherpaOnnxOnlineStreamInputFinished(st);
    decode();
    if (now_ms() < deadlineMs) {
      const auto* r = api_->SherpaOnnxGetOnlineStreamResult(rec, st);
      if (r && r->text) text = r->text;
      if (r) api_->SherpaOnnxDestroyOnlineRecognizerResult(r);
    }
  }
  api_->SherpaOnnxDestroyOnlineStream(st);
  return text;
}

void Asr::finishUtterance(int64_t endMs) {
  auto rec = (const SherpaOnnxOnlineRecognizer*)recognizer_;
  auto st = (const SherpaOnnxOnlineStream*)stream_;
  int64_t started = now_ms();
  int64_t budget = std::min(uttStartMs_ < 0 ? started : uttStartMs_, started) + 3000;
  // 已有实时预览时，本地重识别最多再占 400 ms，把剩余的 3 秒留给首遍服务
  int64_t deadline = partial_.empty() ? budget : std::min(budget, started + 400);
  std::string pass2 = partial_.empty() ? "" : rescore(uttPcm_, deadline);
  const std::string& text = pass2.empty() ? partial_ : pass2;
  int pcmMs = (int)(uttPcm_.size() * 1000 / 16000);
  // #region agent log
  debug_log("asr.cpp:finishUtterance", "span closed",
            json{{"pcmMs", pcmMs}, {"pass1Chars", (int)utf8_length(partial_)}, {"pass2Chars", (int)utf8_length(pass2)},
                 {"outChars", (int)utf8_length(text)}, {"speaker", 0}, {"rescoreMs", now_ms() - started},
                 {"audioEndMs", endMs}},
            "H1");
  // #endregion
  if (!text.empty() && onFinal_) {
    double dur = std::max(0.3, (endMs - uttStartMs_) / 1000.0);
    double rate = utf8_length(text) / dur;
    double conf = std::min(1.0, rate / 2.0);
    // DA-39：在线声纹聚类不再决定说话人
    onFinal_(text, uttStartMs_ < 0 ? endMs : uttStartMs_, endMs, 0, conf);
  }
  api_->SherpaOnnxOnlineStreamReset(rec, st);
  partial_.clear();
  uttPcm_.clear();
  peakRms_ = 0;
  uttStartMs_ = -1;
  if (onPartial_) onPartial_("");
}

int Asr::assignSpeaker(const std::vector<float>& pcm) {
  if (!extractor_ || pcm.size() < 16000 / 2) return 0;  // 0 = 不判断（基础模式不分角色 DA-29；AI 赋能模式由分离模块 DA-30 判断）
  auto ex = (const SherpaOnnxSpeakerEmbeddingExtractor*)extractor_;
  const SherpaOnnxOnlineStream* s = api_->SherpaOnnxSpeakerEmbeddingExtractorCreateStream(ex);
  api_->SherpaOnnxOnlineStreamAcceptWaveform(s, 16000, pcm.data(), (int32_t)pcm.size());
  api_->SherpaOnnxOnlineStreamInputFinished(s);
  int result = 0;
  if (api_->SherpaOnnxSpeakerEmbeddingExtractorIsReady(ex, s)) {
    const float* e = api_->SherpaOnnxSpeakerEmbeddingExtractorComputeEmbedding(ex, s);
    int dim = api_->SherpaOnnxSpeakerEmbeddingExtractorDim(ex);
    std::vector<float> v(e, e + dim);
    api_->SherpaOnnxSpeakerEmbeddingExtractorDestroyEmbedding(e);
    double n = 0;
    for (float x : v) n += x * x;
    n = std::sqrt(n) + 1e-9;
    for (auto& x : v) x = (float)(x / n);
    int best = -1;
    double bestSim = 0;
    for (size_t k = 0; k < centroids_.size(); k++) {
      double sim = 0, cn = 0;
      for (int i = 0; i < dim; i++) { sim += centroids_[k][i] * v[i]; cn += centroids_[k][i] * centroids_[k][i]; }
      sim /= std::sqrt(cn) + 1e-9;
      if (sim > bestSim) { bestSim = sim; best = (int)k; }
    }
    if (best >= 0 && bestSim >= 0.55) {
      for (int i = 0; i < dim; i++) centroids_[best][i] += v[i];
      counts_[best]++;
      result = best + 1;
    } else if (centroids_.size() < 9) {
      centroids_.push_back(v);
      counts_.push_back(1);
      result = (int)centroids_.size();
    } else {
      result = best + 1;
    }
  }
  api_->SherpaOnnxDestroyOnlineStream(s);
  return result;
}

}  // namespace bei
