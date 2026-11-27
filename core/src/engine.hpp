// 主干引擎：持有全部状态（AR-63），处理界面命令与 agent 提议，推送工作台快照
#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <thread>
#include <mutex>
#include <string>
#include <vector>

#include "agent_host.hpp"
#include "asr.hpp"
#include "audio_front.hpp"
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
  json beginWriting(const std::string& kind);
  bool updateWriting(const std::string& id, const std::string& text, const std::string& state);
  json writing_ = json::array();
  void onFinal(const std::string& text, int64_t start, int64_t end, int speaker, double conf);
  std::string addUtterance(const std::string& text, int64_t start, int64_t end, int speaker, double conf, const std::string& kind, bool publish = true, bool cloud = true);
  struct SpanState {
    std::string uid, enc, stage;
    std::string draftText;
    int64_t pcmStart = 0, pcmEnd = 0;
    int version = 1;
    bool reviewArmed = false;
    bool groupReview = false;
    bool reviewSent = false;
    bool externalDraft = false;
    bool told = false;
  };
  void seedLiteral(const std::string& uid, const std::string& text);
  void requestSpanStt(const SpanState& sp, const std::string& target, int64_t deadline, const SpanState* next = nullptr);
  void requestGroupedReviews(int64_t now);
  void applySpanText(const std::string& uid, const std::string& text, const std::string& stage, int64_t deadline);
  void markSpanTimeouts(int64_t now);
  struct PendingSpan {
    std::string id, text;
    int64_t start = 0, end = 0, settleAt = 0;
    double conf = 1;
    bool needDiar = false, needCloud = false, sent = false;
  };
  void trySendSegment(const std::string& id);
  void cloudPending(const std::string& id);
  void commitSpan(const std::string& id, const json& result);
  json voiceFor(int64_t start, int64_t end) const;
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
  // UI-83：长按语音输入。按住期间的音频单独识别，时间段记下来，转录里跳过
  bool voiceOn_ = false;
  int64_t voiceFrom_ = 0;
  std::vector<int16_t> voiceBuf_;
  std::vector<std::pair<int64_t, int64_t>> voiceSpans_;
  std::thread voiceTh_;
  bool inVoiceSpan(int64_t start, int64_t end) const;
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
  std::vector<PendingSpan> pending_;  // DA-38：分句完成前的暂存
  std::vector<SpanState> spans_;      // DA-42：已入库句子的首遍/复核状态
  std::thread diarTh_;
  std::atomic<bool> diarForce_{false}, diarBusy_{false};
  int64_t lastDiarRun_ = 0, lastDiarMs_ = 0;
  size_t lastDiarCount_ = 0;
  int diarRuns_ = 0;
  void cloudTranscribe(const json& u);  // DA-34
  void prepareAsrAudio(std::vector<int16_t>& pcm, int rate);  // DA-35：只处理识别用的副本
  void noteCmd(const std::string& method, int ms);
  AudioFront front_;
  std::mutex perfMu_;
  std::map<std::string, std::vector<int>> cmdMs_;
};

}  // namespace bei
