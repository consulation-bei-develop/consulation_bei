// 识别路径上的降噪与人声增强（DA-35 ~ DA-37）。存证录音不经过这里。
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bei {

class AudioFront {
 public:
  void configure(const std::string& denoise, bool voiceEnhance);  // denoise: off | weak | strong
  void reset();
  // 原地处理，输出样本数与输入相同。
  void process(int16_t* pcm, size_t n, int rate);
  int lastMs() const { return lastMs_; }

 private:
  void highpass(float x, float& y);
  void frame(const float* x);

  std::string denoise_ = "weak";
  bool voice_ = true;
  int rate_ = 16000;
  int lastMs_ = 0;
  float b0_ = 1, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0;
  float x1_ = 0, x2_ = 0, y1_ = 0, y2_ = 0;
  std::vector<float> buf_;
  size_t bufRead_ = 0;
  std::vector<float> out_;
  size_t outRead_ = 0;
  std::vector<float> noise_;
  std::vector<float> window_, overlap_;
  float agc_ = 1;
  int frames_ = 0;
};

}  // namespace bei
