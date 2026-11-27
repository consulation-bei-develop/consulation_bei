// 加密存储（AR-57）：SQLite3 Multiple Ciphers，SQLCipher v4 兼容格式
#pragma once
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "util.hpp"

struct sqlite3;

namespace bei {

struct AudioSegmentRow {
  int64_t seq = 0;
  int64_t startMs = 0;
  int64_t samples = 0;
  int rate = 16000;
  std::string sha, prev;
  std::vector<int16_t> pcm;  // 只在需要时读取
};

class Store {
 public:
  ~Store();
  // keyHex 为空时不加密（只用于电脑端测试）
  bool open(const std::string& path, const std::string& keyHex, std::string* err);
  void close();
  bool ok() const { return db_ != nullptr; }

  // 键值（设置、记忆文件、短语、热词、搜索记录）
  std::string kvGet(const std::string& k, const std::string& def = "");
  void kvSet(const std::string& k, const std::string& v);

  // 病患文档（AR-23、AR-51：整份 JSON，含气泡、冲突、病历等）
  void saveEncounter(const json& enc);
  bool loadEncounter(const std::string& id, json& out);
  json listEncounters(const std::string& status, int limit);  // 摘要列表
  int64_t maxEncounterSeq();

  // 话语：原文只追加不修改（AR-2、AR-25），归属可改（PS-5）
  void insertUtterance(const json& u);
  void setUtteranceEncounter(const std::string& uid, const std::string& encId);
  void setUtteranceSpeaker(const std::string& uid, int speaker);
  json utterancesOf(const std::string& encId);
  void insertRevision(const std::string& uid, const std::string& text, const std::string& by);  // AR-26

  // 录音分段（RE-3、RE-4、AR-58）
  void insertSegment(const AudioSegmentRow& s, const int16_t* pcm, size_t n);
  bool lastSegment(AudioSegmentRow& out);
  std::vector<AudioSegmentRow> segmentsBetween(int64_t fromMs, int64_t toMs, bool withPcm);
  std::vector<AudioSegmentRow> allSegments(bool withPcm);
  int64_t audioBytes();
  // 重装前的录音（从卸载后仍保留的存档恢复，RE-25），单独存放，链独立校验
  bool insertArchiveSegment(const AudioSegmentRow& s, const int16_t* pcm, size_t n);
  json archiveSummary();

  // 审计（AR-30、CP-16：只记动作和元数据，不记患者原文）
  void audit(const std::string& action, const json& meta);
  json auditTail(int n);

 private:
  bool exec(const char* sql);
  sqlite3* db_ = nullptr;
  std::recursive_mutex mu_;
};

}  // namespace bei
