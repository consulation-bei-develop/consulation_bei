// 声纹分离（DA-30）：pyannote 分段 + 3D-Speaker 声纹 + 聚类，经 sherpa-onnx C 接口运行时加载
// 只在 AI 赋能模式使用；基础模式只转录不分角色（DA-29）
#pragma once
#include <string>
#include <vector>

#include "util.hpp"

namespace bei {

struct DiarSeg {
  int64_t startMs, endMs;
  int speaker;
};

// Returns the stable speaker ID only when the voice covers most of the utterance.
int dominantSpeaker(const std::vector<DiarSeg>& segments, int64_t startMs, int64_t endMs);

struct DiarApi;

class Diarizer {
 public:
  ~Diarizer();
  // cfg: {libPath?, segmentationModel, speakerModel, threshold?, threads?}
  bool load(const json& cfg, std::string* err);
  void unload();
  bool ready() const { return sd_ != nullptr; }
  // pcm 为 16 kHz 单声道，startMs 为第一个样本的时刻；返回按时间排序的片段（聚类编号只在这一次结果里有意义）
  std::vector<DiarSeg> run(const std::vector<int16_t>& pcm, int64_t startMs);

 private:
  DiarApi* api_ = nullptr;
  const void* sd_ = nullptr;
};

// DiarizationLM 的“保留原文的说话人转移”（TPST，DA-31）：
// tagged 形如 "<1>哪里不舒服<2>肚子痛"，把其中的说话人标记按字对齐转移到原文 text 上。
// 返回每个原文字符（按 UTF-32）的说话人；文字改动超过 maxEditRatio 时返回空。
std::vector<int> tpst(const std::string& text, const std::string& tagged, double maxEditRatio = 0.2);

}  // namespace bei
