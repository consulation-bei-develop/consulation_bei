// 主干引擎：持有全部状态（AR-63），处理界面命令与 agent 提议，推送工作台快照
#pragma once
#include <atomic>
#include <functional>
#include <thread>
#include <mutex>
#include <string>
#include <vector>

#include "agent_host.hpp"
#include "asr.hpp"
#include "diarize.hpp"
#include "emr.hpp"
#include "evidence.hpp"
#include "gateway.hpp"
#include "store.hpp"

namespace bei {

struct HostCallbacks {
  void* user = nullptr;
  void (*event)(void* user, const char* json) = nullptr;
  void (*http)(void* user, int64_t id, const char* json) = nullptr;
  void (*ocr)(void* user, int64_t id, const char* path) = nullptr;
};

class Engine {
 public:
  explicit Engine(const json& cfg);
  ~Engine();
  bool ok() const { return ok_; }
  const std::string& error() const { return error_; }
  void setCallbacks(const HostCallbacks& cb);

  json call(const std::string& method, const json& params);  // 界面命令
  void feedAudio(const int16_t* pcm, int n, int rate);
  void httpDone(int64_t id, int status, const std::string& body);
  void ocrDone(int64_t id, const std::string& text);

 private:
  using Deferred = std::vector<std::function<void()>>;
  json dispatch(const std::string& m, const json& p, Deferred& later);
  json agentCall(const std::string& m, const json& p);  // agent → 主干

  // 状态
  bool aiActive() const;
  json defaultSettings() const;
  void loadSettings();
  void saveSettings();
  void startEncounter(int64_t at);
  void closeEncounter(bool save, Deferred& later);
  void persist();
  json& bubble(const std::string& id);
  json* findBubble(const std::string& id);
  bool utteranceExists(const std::string& id) const;
  int keywordCount() const;
  int displayedOrange(const std::string& bubbleId) const;
  std::string roleLabel(const json& u);    // 给 AI 的身份标签（不含称呼）
  std::string displayLabel(const json& u); // 给界面的标签（AI 赋能模式下可带“张某”）
  void learnNames(const json& u);
  json snapshot();
  void emit(const json& ev);
  void emitSnapshot();
  void toast(const std::string& text, const json& action = nullptr);
  void toAgent(const json& ev);
  void onFinal(const std::string& text, int64_t start, int64_t end, int speaker, double conf);
  void addUtterance(const std::string& text, int64_t start, int64_t end, int speaker, double conf, const std::string& kind);
  bool acceptBubble(const std::string& id, std::string* err);
  json applyAnalyze(const json& r);
  json applySplit(size_t idx, const std::string& targetEncId, bool automatic);
  json undoSplit();
  void resumeEncounter(const std::string& id, Deferred& later);
  void startAgent(Deferred& later);
  json contextForAgent(const json& p);
  std::vector<std::string> validEvidence(const json& ids) const;

  json cfg_, settings_;
  bool ok_ = false;
  std::string error_;
  HostCallbacks cb_;
  mutable std::recursive_mutex mu_;
  Store store_;
  Evidence ev_{store_};
  Asr asr_;
  Gateway gw_{store_};
  AgentHost agent_;
  EmrTemplates tpls_;
  json searchSources_, icd_, phrasesDefault_;
  std::string bundleJs_;

  json enc_;                 // 当前病患文档
  json utts_ = json::array();  // 当前病患的话语（含图片、标记条目）
  std::string partial_;
  bool recording_ = false;
  int64_t recordingSince_ = 0, audioClock_ = 0, lastChunkWall_ = 0;
  json splitSuggestion_, lastSplit_;
  json busy_ = json::object();
  json traces_ = json::array();
  int64_t nextOcr_ = 1;
  std::map<int64_t, std::string> ocrPending_;
  // 录音看门狗（RE-24）与存档（RE-25）
  void watchdog();
  void writeArchive(const AudioSegmentRow& r, const int16_t* pcm, size_t n);
  json importArchive(const std::string& dir);
  std::thread wd_;
  std::atomic<bool> wdStop_{false};
  int64_t lastAudioWall_ = 0, stallFrom_ = 0;
  bool stalled_ = false, alarmed_ = false;
  std::vector<uint8_t> archiveKey_;
  // 分角色（DA-29 ~ DA-32）
  json buildRows(bool withSpeakers);
  void diarLoop();
  json runDiarization(bool force);
  void applyDiar(const std::vector<DiarSeg>& segs, int64_t from, int64_t to);
  int clusterOfLocal(int local);
  Diarizer diar_;
  std::thread diarTh_;
  std::atomic<bool> diarForce_{false}, diarBusy_{false};
  int64_t lastDiarRun_ = 0, lastDiarMs_ = 0;
  size_t lastDiarCount_ = 0;
  int diarRuns_ = 0;
  void cloudTranscribe(const json& u);  // DA-34
};

}  // namespace bei
