// 录音证据（RE）：30 秒分段、哈希链、校验、按句取音频、会话清单
#pragma once
#include <cstdio>
#include <functional>
#include <mutex>
#include <vector>

#include "store.hpp"

namespace bei {

class Evidence {
 public:
  explicit Evidence(Store& s) : store_(s) {}
  std::function<void(const AudioSegmentRow&, const int16_t*, size_t)> onSegment;  // RE-25：存档
  void append(const int16_t* pcm, size_t n, int rate, int64_t chunkStartMs);
  void seal();  // 封存当前分段（录音开关关闭、新建病患、退出时，RE-15）
  // RE-26：录音日志。还没满 30 秒的录音边录边写进日志文件；进程被杀后重启时先把它补成一个分段
  void setJournal(const std::string& path);
  int64_t recover();  // 返回补回的最后时刻（毫秒），没有就返回 0
  ~Evidence();
  int64_t clockMs() const;  // 当前录音时钟（最后一个样本对应的时间）
  json verify();            // RE-4、RE-10：重算整条哈希链
  json manifest(const json& ranges);  // RE-18：按区间列出分段与哈希
  // preserveTimeline keeps the requested interval's clock, including silence where samples are missing.
  bool clip(int64_t fromMs, int64_t toMs, std::vector<int16_t>& out, int& rate, bool preserveTimeline = false);
  static std::string chainHash(const std::string& prev, int64_t seq, int64_t startMs, int rate, const int16_t* pcm, size_t n);

  static constexpr int kRate = 16000;
  static constexpr size_t kSegmentSamples = 30 * kRate;  // RE-3

 private:
  Store& store_;
  mutable std::mutex mu_;
  std::vector<int16_t> buf_;
  int64_t bufStartMs_ = 0;
  int64_t lastSampleMs_ = 0;
  std::string journalPath_;
  FILE* journal_ = nullptr;
  void journalReset();
  void insertBuffered();
};

}  // namespace bei
