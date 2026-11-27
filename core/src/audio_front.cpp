#include "audio_front.hpp"
#include "util.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <vector>

namespace bei {
namespace {
constexpr int N = 512;
constexpr int H = 256;

void fft(std::vector<std::complex<float>>& a, bool inv) {
  const int n = (int)a.size();
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  for (int len = 2; len <= n; len <<= 1) {
    float ang = (inv ? 2.f : -2.f) * 3.14159265f / (float)len;
    std::complex<float> wlen(std::cos(ang), std::sin(ang));
    for (int i = 0; i < n; i += len) {
      std::complex<float> w(1.f, 0.f);
      for (int j = 0; j < len / 2; j++) {
        auto u = a[i + j];
        auto v = a[i + j + len / 2] * w;
        a[i + j] = u + v;
        a[i + j + len / 2] = u - v;
        w *= wlen;
      }
    }
  }
  if (inv)
    for (auto& z : a) z /= (float)n;
}
}  // namespace

void AudioFront::configure(const std::string& denoise, bool voiceEnhance) {
  denoise_ = (denoise == "off" || denoise == "strong") ? denoise : "weak";
  voice_ = voiceEnhance;
}

void AudioFront::reset() {
  x1_ = x2_ = y1_ = y2_ = 0;
  buf_.clear();
  bufRead_ = 0;
  out_.clear();
  outRead_ = 0;
  std::fill(overlap_.begin(), overlap_.end(), 0.f);
  noise_.assign(N / 2 + 1, 0);
  agc_ = 1;
  frames_ = 0;
}

void AudioFront::highpass(float x, float& y) {
  y = b0_ * x + b1_ * x1_ + b2_ * x2_ - a1_ * y1_ - a2_ * y2_;
  x2_ = x1_;
  x1_ = x;
  y2_ = y1_;
  y1_ = y;
}

void AudioFront::frame(const float* x) {
  if (window_.empty()) {
    window_.resize(N);
    overlap_.resize(H);
    for (int i = 0; i < N; i++) window_[i] = 0.5f - 0.5f * std::cos(2.f * 3.14159265f * (float)i / (float)N);
  }
  if (noise_.empty()) noise_.assign(N / 2 + 1, 0);
  std::vector<std::complex<float>> a(N);
  for (int i = 0; i < N; i++) a[i] = x[i] * window_[i];
  fft(a, false);
  float speech = 0, floorE = 0;
  int k0 = std::max(1, 300 * N / std::max(1, rate_));
  int k1 = std::min(N / 2, 3400 * N / std::max(1, rate_));
  float atten = denoise_ == "off" ? 1.f : denoise_ == "strong" ? 0.251189f : 0.501187f;  // 12 dB / 6 dB
  for (int k = 0; k <= N / 2; k++) {
    float mag = std::abs(a[k]);
    if (frames_ < 6 || mag < noise_[k]) noise_[k] = noise_[k] == 0 && frames_ == 0 ? mag : std::min(noise_[k] == 0 ? mag : noise_[k], mag);
    else noise_[k] *= 1.0015f;
    float g = 1.f;
    if (denoise_ != "off") g = std::min(1.f, std::max(atten, 1.f - noise_[k] / (mag + 1e-8f)));
    a[k] *= g;
    if (k > 0 && k < N / 2) a[N - k] = std::conj(a[k]);
    if (k >= k0 && k <= k1) {
      speech += mag;
      floorE += noise_[k];
    }
  }
  a[0] = 0;
  fft(a, true);
  // DA-41：频谱人声检测不亮时，小声仍要放大，否则低音量整段被当成静音
  bool voiced = speech > floorE * 1.4f && speech > 1e-5f;
  double e = 0;
  for (int i = 0; i < H; i++) {
    double sample = a[i].real() + overlap_[i];
    e += sample * sample;
  }
  float rms = std::sqrt((float)(e / H) + 1e-12f);
  bool quiet = rms > 0.0018f && rms < 0.08f;
  if (!voice_) agc_ = 1;
  else if (voiced || quiet) {
    float want = std::min(15.8489f, 0.1f / std::max(rms, 1e-4f));  // 目标约 -20 dBFS，最多 +24 dB
    float aA = voiced ? 0.22f : 0.12f;
    agc_ = agc_ * (1.f - aA) + want * aA;
  } else if (rms < 0.0012f) {
    agc_ = agc_ * 0.9f + 0.1f;
  } else {
    agc_ = agc_ * 0.98f + 0.02f;
  }
  // #region agent log
  if (voice_ && quiet && agc_ > 3.f) {
    static int64_t lastBoost = 0;
    int64_t now = now_ms();
    if (now - lastBoost > 2000) {
      lastBoost = now;
      debug_log("audio_front.cpp:frame", "quiet boost",
                json{{"agcMilli", (int)(agc_ * 1000)}, {"rmsMilli", (int)(rms * 1000)}, {"voiced", voiced}}, "H2");
    }
  }
  // #endregion
  // 50% 重叠相加，避免每一帧重新起幅导致周期性调幅。
  for (int i = 0; i < H; i++) {
    out_.push_back((a[i].real() + overlap_[i]) * agc_);
    overlap_[i] = a[i + H].real();
  }
  frames_++;
}

void AudioFront::process(int16_t* pcm, size_t n, int rate) {
  auto t0 = std::chrono::steady_clock::now();
  if (!pcm || n == 0) return;
  if (rate != rate_) {
    rate_ = rate > 0 ? rate : 16000;
    reset();
  }
  if (b0_ == 1 && b1_ == 0) {
    float fs = (float)std::max(1, rate_);
    float w0 = 2.f * 3.14159265f * 80.f / fs;
    float cw = std::cos(w0), sw = std::sin(w0);
    float alpha = sw / 1.41421356f;
    float a0 = 1.f + alpha;
    b0_ = ((1.f + cw) / 2.f) / a0;
    b1_ = (-(1.f + cw)) / a0;
    b2_ = ((1.f + cw) / 2.f) / a0;
    a1_ = (-2.f * cw) / a0;
    a2_ = (1.f - alpha) / a0;
  }
  std::vector<float> hp(n);
  for (size_t i = 0; i < n; i++) {
    float y = 0;
    highpass(pcm[i] / 32768.f, y);
    hp[i] = y;
  }
  buf_.insert(buf_.end(), hp.begin(), hp.end());
  // 固定一帧延迟，保证累计输出始终够用，也避免下一次又处理已经输出的尾部。
  if (out_.empty()) out_.assign(N, 0.f);
  while (buf_.size() - bufRead_ >= (size_t)N) {
    frame(buf_.data() + bufRead_);
    bufRead_ += (size_t)H;
  }
  if (bufRead_ > 8192) {
    buf_.erase(buf_.begin(), buf_.begin() + (std::ptrdiff_t)bufRead_);
    bufRead_ = 0;
  }
  const float lim = 0.891251f;
  auto emit = [&](float y) {
    y = std::clamp(y, -lim, lim);
    return (int16_t)std::lrintf(std::clamp(y, -1.f, 1.f) * 32767.f);
  };
  for (size_t i = 0; i < n; i++) pcm[i] = emit(out_[outRead_++]);
  if (outRead_ > 8192 && outRead_ * 2 > out_.size()) {
    out_.erase(out_.begin(), out_.begin() + (std::ptrdiff_t)outRead_);
    outRead_ = 0;
  }
  lastMs_ = (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace bei
