// 端侧语音识别（DA、AR-60）：运行时加载 sherpa-onnx C 接口；说话人在线聚类（DA-18）
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "util.hpp"

namespace bei {

struct SherpaApi;

class Asr {
 public:
  using OnFinal = std::function<void(const std::string& text, int64_t startMs, int64_t endMs, int speaker, double conf)>;
  using OnPartial = std::function<void(const std::string& text)>;

  ~Asr();
  void setCallbacks(OnFinal f, OnPartial p) { onFinal_ = std::move(f); onPartial_ = std::move(p); }
  // cfg: {libPath?, encoder, decoder, tokens, speakerModel?, threads?}
  bool load(const json& cfg, std::string* err);
  void unload();
  bool ready() const { return ready_; }
  void feed(const int16_t* pcm, size_t n, int64_t startMs);
  void flush();  // 录音关闭时把正在说的一句收尾
  // UI-83：长按底栏说的那一段，单独识别一次（不进转录）
  std::string recognize(const std::vector<int16_t>& pcm, int timeoutMs);
  json status() const;

 private:
  void loop();
  void decodeChunk(const std::vector<float>& f, int64_t startMs);
  void finishUtterance(int64_t endMs);
  std::string rescore(const std::vector<float>& pcm, int64_t deadlineMs);  // DA-38
  int assignSpeaker(const std::vector<float>& pcm);

  OnFinal onFinal_;
  OnPartial onPartial_;
  SherpaApi* api_ = nullptr;
  const void* recognizer_ = nullptr;
  const void* stream_ = nullptr;
  const void* extractor_ = nullptr;
  std::atomic<bool> ready_{false}, stop_{false};
  std::string lastError_, modelName_;

  std::thread th_;
  std::mutex mu_;
  std::condition_variable cv_;
  struct Chunk { std::vector<float> f; int64_t startMs; bool flush; };
  std::deque<Chunk> q_;
  size_t queued_ = 0;                                  // 排队中的样本数
  std::vector<std::pair<int64_t, int64_t>> gaps_;      // 溢出丢弃的时间段（毫秒）

  // 当前这句话
  std::string partial_;
  int64_t uttStartMs_ = -1, lastMs_ = 0;
  std::vector<float> uttPcm_, preroll_;
  float peakRms_ = 0;
  // 说话人聚类
  std::vector<std::vector<float>> centroids_;
  std::vector<int> counts_;
};

}  // namespace bei
