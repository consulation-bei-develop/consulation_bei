#include "engine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <set>
#include <stdexcept>

#include "calc.hpp"

namespace bei {

namespace {
constexpr int64_t kAsrLatencyMs = 5000;
constexpr int64_t kWatchdogIntervalMs = 500;
const std::set<std::string> kSections = {"chiefComplaint", "presentIllness", "pastHistory", "allergy", "personalHistory",
                                          "physicalExam", "auxExam", "diagnosis", "plan", "communication", "informant"};
bool isKeywordKind(const std::string& k) { return k == "keyword" || k == "manual" || k == "image"; }
std::string bandOfOrange(int lv) { return lv >= 9 ? "clear" : lv >= 5 ? "possible" : "potential"; }
std::string bandOfGreen(int lv) { return lv >= 7 ? "last-missing" : lv >= 5 ? "core" : lv >= 1 ? "edge" : ""; }
int clampLevel(const json& v) {
  if (!v.is_number()) return -1;
  int x = v.get<int>();
  return (x < 0 || x > 10) ? -1 : x;
}
std::string compactText(const std::string& s) {
  std::u32string o;
  for (char32_t c : utf8_to_u32(s))
    if (c != U' ' && c != U'\n' && c != U'\t' && c != U'\r' && c != 0x3000) o.push_back(c);
  return u32_to_utf8(o);
}
int utf8Chars(const std::string& s) {
  int n = 0;
  for (unsigned char c : s) if ((c & 0xC0) != 0x80) n++;
  return n;
}
// UI-82：没有空格、标点和数字，且不超过 6 个字，算一个词
bool isSingleWord(const std::string& s) {
  if (s.empty() || utf8Chars(s) > 6) return false;
  for (unsigned char c : s) {
    if (c <= ' ' || (c >= '0' && c <= '9')) return false;
    if (c == ',' || c == '.' || c == '!' || c == '?' || c == ';' || c == ':' || c == '/') return false;
  }
  const char* marks[] = {"，", "。", "！", "？", "、", "；", "："};
  for (const char* m : marks)
    if (s.find(m) != std::string::npos) return false;
  return true;
}
}  // namespace

static json withTrial(json api);

// ---------------------------------------------------------------- 构造
Engine::Engine(const json& cfg) : cfg_(cfg) {
  std::string dataDir = cfg.value("dataDir", ".");
  make_dirs(dataDir);
  make_dirs(join_path(dataDir, "images"));
  make_dirs(cfg.value("cacheDir", join_path(dataDir, "cache")));
  if (!store_.open(join_path(dataDir, "bei.db"), cfg.value("dbKeyHex", ""), &error_)) return;
  std::string assets = cfg.value("assetsDir", "");
  tpls_.load(join_path(assets, "emr-templates"));
  std::string txt;
  if (read_text(join_path(assets, "search-sources.json"), txt)) searchSources_ = json::parse(txt, nullptr, false);
  if (searchSources_.is_discarded() || !searchSources_.is_object()) searchSources_ = {{"engines", json::array()}, {"pinned", json::array()}};
  if (read_text(join_path(assets, "meddb/icd10-common.json"), txt)) icd_ = json::parse(txt, nullptr, false);
  if (read_text(join_path(assets, "meddb/phrases-default.json"), txt)) phrasesDefault_ = json::parse(txt, nullptr, false);
  bundleJs_ = cfg.value("agentBundleJs", "");
  if (bundleJs_.empty() && cfg.contains("agentBundlePath")) read_text(cfg["agentBundlePath"], bundleJs_);
  loadSettings();
  recording_ = settings_.value("recordingOn", false);  // 录音不自动关：进程重启后照旧在录（RE-21）
  if (recording_) recordingSince_ = now_ms();
  gw_.configure(withTrial(settings_["api"]));
  gw_.setHttp([this](int64_t id, const json& req) {
    if (cb_.http) cb_.http(cb_.user, id, dumps(req).c_str());
  });
  gw_.setOnDegrade([this](bool d) {
    std::lock_guard<std::recursive_mutex> g(mu_);
    if (d) toast("AI 暂不可用：连续请求失败，已退回基础模式显示。网络恢复后点“重试”。");
    emitSnapshot();
  });
  // RE-25：卸载后仍保留的加密录音存档。密钥由腿给的“同一签名重装后不变”的设备标识派生
  if (!cfg.value("archiveSeed", "").empty()) {
    std::string seed = cfg.value("archiveSeed", "");
    archiveKey_ = hmac_sha256(std::vector<uint8_t>(seed.begin(), seed.end()), "bei-evidence-archive-v1");
    ev_.onSegment = [this](const AudioSegmentRow& r, const int16_t* pcm, size_t n) { writeArchive(r, pcm, n); };
  }
  ev_.setJournal(join_path(dataDir, "rec-journal.bin"));
  int64_t recovered = ev_.recover();  // RE-26：上次进程被杀时还没满 30 秒的录音
  if (recording_) {
    // 录音开着时进程重启：从上次最后一个样本到恢复采集之间记为中断，界面会标出（RE-24）
    AudioSegmentRow last;
    int64_t lastEnd = recovered;
    if (!lastEnd && store_.lastSegment(last)) lastEnd = last.startMs + last.samples * 1000 / std::max(1, last.rate);
    stalled_ = true;
    stallFrom_ = lastEnd ? lastEnd : now_ms();
    lastAudioWall_ = now_ms();
  }
  wd_ = std::thread([this] { watchdog(); });
  diarTh_ = std::thread([this] { diarLoop(); });
  asr_.setCallbacks(
      [this](const std::string& t, int64_t s, int64_t e, int spk, double c) { onFinal(t, s, e, spk, c); },
      [this](const std::string& t) {
        std::lock_guard<std::recursive_mutex> g(mu_);
        partial_ = t;
        emit({{"type", "partial"}, {"text", t}});
      });
  // 恢复上次未结束的病患（进程被杀后，RE-11）
  json list = store_.listEncounters("active", 1);
  if (!list.empty() && store_.loadEncounter(list[0]["id"], enc_)) {
    utts_ = store_.utterancesOf(enc_["id"]);
    pending_.clear();
  spans_.clear();
  } else {
    startEncounter(now_ms());
  }
  ok_ = true;
}

Engine::~Engine() {
  if (voiceTh_.joinable()) voiceTh_.join();
  wdStop_ = true;
  if (wd_.joinable()) wd_.join();
  if (diarTh_.joinable()) diarTh_.join();
  agent_.stop();
  asr_.unload();
  std::lock_guard<std::recursive_mutex> g(mu_);
  ev_.seal();
  if (ok_) persist();
}

void Engine::setCallbacks(const HostCallbacks& cb) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  cb_ = cb;
}

// 内测随包地址。用户把服务地址和密钥都填了，才改用用户的；缺一仍走这里。
static const char* kTrialBase = "https://roots-mainly-laden-trusted.trycloudflare.com/v1";
static const char* kTrialKey = "a28056db34b30574aa3c32b97b9fd56e7aa7055604e7111bea66cfca54624879";

static json withTrial(json api) {
  if (!api.is_object()) api = json::object();
  bool mainSet = !api.value("baseUrl", "").empty() && !api.value("apiKey", "").empty();
  if (!mainSet) {
    api["baseUrl"] = kTrialBase;
    api["apiKey"] = kTrialKey;
    json st = api.value("stt", json::object());
    if (!st.is_object()) st = json::object();
    if (st.value("baseUrl", "").empty() || st.value("apiKey", "").empty()) {
      st["baseUrl"] = kTrialBase;
      st["apiKey"] = kTrialKey;
      if (st.value("path", "").empty()) st["path"] = "/audio/transcriptions";
      st["model"] = "local-whisper";
      api["stt"] = st;
    }
  }
  if (!mainSet && api.contains("vision") && api["vision"].is_object() && api["vision"].value("routes", json::array()).is_array()) {
    for (auto& r : api["vision"]["routes"])
      if (r.is_object() && r.value("apiKey", "").empty()) r["baseUrl"] = kTrialBase;
  }
  return api;
}

json Engine::defaultSettings() const {
  return {{"aiEnabled", false},
          // AG-48：模型名仍是 DeepSeek。地址和密钥空着时用随包内测中转（withTrial）
          {"api", {{"baseUrl", ""}, {"apiKey", ""}, {"model", "deepseek-v4-pro"}, {"fastModel", "deepseek-flash"},
                   {"modelVision", false}, {"extraBody", {{"fast", {{"thinking", {{"type", "disabled"}}}}}}},
                   {"vision", {{"routes", json::array({{{"name", "DeepSeek Flash 识图"}, {"baseUrl", "https://api.deepseek.com"},
                                                         {"apiKey", ""}, {"model", "deepseek-flash"}, {"useMainKey", true}}})}}},
                   {"stt", {{"baseUrl", "https://api.siliconflow.cn/v1"}, {"path", "/audio/transcriptions"}, {"apiKey", ""},
                            {"model", "FunAudioLLM/SenseVoiceSmall"}}},  // DA-42：首遍，3 秒内可替换本地草稿
                   {"sttReview", {{"baseUrl", ""}, {"path", "/audio/transcriptions"}, {"apiKey", ""}, {"model", ""}}},  // DA-42：二遍复核，8 秒内回填同一句
                   {"hourlyLimit", 600}}},
          {"recordingOn", false}, {"recordingNoticeShown", false},
          // DA-36：降噪默认弱档，人声增强默认开；系统自带处理默认关，避免叠两次
          {"audioFront", {{"denoise", "weak"}, {"voiceEnhance", true}, {"systemNs", false}, {"systemAgc", false}}},
          {"autoSplit", true}, {"template", "emergency-default"}, {"searchEngine", "bing"},
          {"visionWarned", false}, {"devTools", false}, {"asrMirror", "https://hf-mirror.com"}};
}

void Engine::loadSettings() {
  settings_ = defaultSettings();
  json s = json::parse(store_.kvGet("settings", "{}"), nullptr, false);
  if (s.is_object()) settings_.merge_patch(s);
}
void Engine::saveSettings() { store_.kvSet("settings", dumps(settings_)); }

bool Engine::aiActive() const { return settings_.value("aiEnabled", false) && !gw_.degraded(); }

void Engine::startEncounter(int64_t at) {
  enc_ = {{"id", new_id("e")}, {"seq", store_.maxEncounterSeq() + 1}, {"status", "active"}, {"startedAt", at},
          {"endedAt", 0}, {"brief", json::object()}, {"notice", json::object()}, {"links", json::array()},
          {"speakers", json::object()}, {"roles", json::object()}, {"bubbles", json::array()},
          {"conflicts", json::array()}, {"followups", json::object()}, {"suspectSummary", json::array()},
          {"redFlags", json::array()}, {"timePoints", json::array()}, {"images", json::array()},
          {"marks", json::array()}, {"documents", json::object()}, {"instructionLog", json::array()},
          {"ranges", json::array({{{"from", at}, {"to", 0}}})}, {"emr", emr::empty(settings_.value("template", "emergency-default"))}};
  emr::ensureSections(enc_["emr"], tpls_.get(enc_["emr"]["template"]));
  enc_["emr"]["sections"]["visitTime"]["text"] = format_time(at);
  enc_["emr"]["sections"]["visitTime"]["source"] = "doctor";
  utts_ = json::array();
  pending_.clear();
  spans_.clear();
  lastDiarCount_ = 0;
  lastDiarRun_ = 0;
  splitSuggestion_ = nullptr;
  persist();
}

void Engine::persist() { store_.saveEncounter(enc_); }

// 关闭当前病患：保存 = 归档（UI-9）；不保存 = 录音和原始转写照常封存，丢弃病历草稿、气泡和图像（UI-8 调整、RE-14）
void Engine::closeEncounter(bool save, Deferred& later) {
  pending_.clear();
  spans_.clear();
  ev_.seal();
  int64_t now = now_ms();
  enc_["endedAt"] = now;
  if (!enc_["ranges"].empty()) enc_["ranges"].back()["to"] = now;
  if (save) {
    enc_["status"] = "archived";
    auto& s = enc_["emr"]["sections"];
    enc_["brief"] = {{"chief", s.contains("chiefComplaint") ? s["chiefComplaint"].value("text", "") : ""},
                     {"dx", s.contains("diagnosis") ? s["diagnosis"].value("text", "") : ""},
                     {"utterances", utts_.size()}};
    if (enc_.contains("displayName")) enc_["brief"]["name"] = enc_["displayName"];
    if (enc_["brief"]["chief"].get<std::string>().empty()) {
      for (auto& b : enc_["bubbles"])
        if (b.value("status", "") == "accepted" && isKeywordKind(b.value("kind", ""))) { enc_["brief"]["chief"] = b["text"]; break; }
    }
    if (aiActive()) {
      // MB-22：把最终病历和最近一次 AI 版本一起交给记忆维护（事件处理时当前病患已切换）
      json fin = json::object(), aiv = json::object();
      for (auto& [k, v] : enc_["emr"]["sections"].items()) fin[k] = {{"text", v.value("text", "")}, {"source", v.value("source", "none")}};
      for (auto& ver : enc_["emr"].value("versions", json::array())) if (ver.value("by", "") == "ai") aiv = ver["sections"];
      agent_.dispatch({{"type", "encounterEnd"}, {"encounterId", enc_["id"]}, {"final", fin}, {"aiVersion", aiv}});
    }
  } else {
    enc_["status"] = "unsaved";
    for (auto& im : enc_["images"]) remove_file(im.value("path", ""));
    enc_["images"] = json::array();
    enc_["bubbles"] = json::array();
    enc_["conflicts"] = json::array();
    enc_["followups"] = json::object();
    enc_["suspectSummary"] = json::array();
    enc_["documents"] = json::object();
    enc_["emr"] = emr::empty(enc_["emr"].value("template", "emergency-default"));
    json keep = json::array();
    for (auto& u : utts_) if (u.value("kind", "speech") == "speech") keep.push_back(u);
    utts_ = keep;
  }
  json manifest = ev_.manifest(enc_["ranges"]);
  enc_["manifest"] = {{"sha256", manifest["manifestSha256"]}, {"segments", manifest["segments"].size()}, {"at", now}};
  store_.audit(save ? "encounter.save" : "encounter.discard", {{"seq", enc_["seq"]}, {"utterances", utts_.size()}});
  persist();
  (void)later;
}

// ---------------------------------------------------------------- 快照（AR-63）
json* Engine::findBubble(const std::string& id) {
  for (auto& b : enc_["bubbles"]) if (b.value("id", "") == id) return &b;
  return nullptr;
}
json& Engine::bubble(const std::string& id) {
  json* b = findBubble(id);
  if (!b) throw std::runtime_error("气泡不存在");
  return *b;
}
bool Engine::utteranceExists(const std::string& id) const {
  for (auto& u : utts_) if (u.value("id", "") == id) return true;
  return false;
}
std::vector<std::string> Engine::validEvidence(const json& ids) const {
  std::vector<std::string> out;
  if (!ids.is_array()) return out;
  for (auto& i : ids) if (i.is_string() && utteranceExists(i)) out.push_back(i);
  return out;
}
int Engine::keywordCount() const {
  int n = 0;
  for (auto& b : enc_["bubbles"])
    if (isKeywordKind(b.value("kind", "")) && b.value("status", "") != "rejected") n++;
  return n;
}
int Engine::displayedOrange(const std::string& id) const {
  int mx = 0;
  for (auto& c : enc_["conflicts"])
    if (c.value("status", "open") == "open" && (c.value("a", "") == id || c.value("b", "") == id)) mx = std::max(mx, c.value("level", 0));
  return mx;
}

std::string Engine::roleLabel(const json& u) {
  int cluster = u.value("speaker", 0);
  std::string ck = std::to_string(cluster);
  auto& sp = enc_["speakers"];
  if (!sp.contains(ck)) {
    int next = 1;
    for (auto& [k, v] : sp.items()) next = std::max(next, v.get<int>() + 1);
    sp[ck] = cluster == 0 ? 0 : next;
  }
  int local = sp[ck].get<int>();
  std::string lk = std::to_string(local);
  if (enc_["roles"].contains(lk)) {
    const json& r = enc_["roles"][lk];
    // AI 身份只在 AI 赋能模式下显示；基础模式恢复数字占位但保留灰显（UI-43、UI-74）
    if (r.value("source", "") == "doctor" || aiActive()) return r.value("label", "");
    return r.value("label", "");
  }
  return local == 0 ? "未知" : "角色" + std::to_string(local);
}

// ---------------------------------------------------------------- 称呼：姓氏 + 某（UI-77）
// 只在手机本地从转录里认出姓氏，只保存“张某”这样的称呼；发给 AI 的内容不带称呼（roleLabel 不含称呼）
namespace {
const std::vector<std::u32string>& compoundSurnames() {
  static const std::vector<std::u32string> v = {U"欧阳", U"司马", U"诸葛", U"上官", U"司徒", U"东方", U"皇甫", U"尉迟",
      U"公孙", U"慕容", U"长孙", U"宇文", U"令狐", U"夏侯", U"轩辕", U"端木", U"呼延", U"南宫", U"西门", U"独孤"};
  return v;
}
bool isSurname(char32_t c) {
  static const std::u32string common = U"王李张刘陈杨黄赵吴周徐孙马朱胡郭何高林罗郑梁谢宋唐许韩冯邓曹彭曾肖田董袁潘于蒋蔡余杜叶程苏魏吕丁任沈姚卢姜崔钟谭陆汪范金石廖贾夏韦付方白邹孟熊秦邱江尹薛闫段雷侯龙史陶黎贺顾毛郝龚邵万钱严覃武戴莫孔向汤常温康施文牛樊葛邢安齐易乔伍庞颜倪庄聂章鲁岳翟殷詹申欧耿关兰焦俞左柳甘祝包宁尚符舒阮柯纪梅童凌毕单季裴霍涂成苗谷盛曲翁冉骆蓝路游辛靳管柴蒙鲍华喻祁蒲房滕屈饶解牟艾尤阳时穆农司卓古吉缪简车项连芦麦褚娄窦戚岑景党宫费卜冷晏席卫米柏宗瞿桂全佟应臧闵苟邬边卞姬师和仇栾隋商刁沙荣巫寇桑郎甄丛仲虞敖巩明佘池查麻苑迟邝";
  return common.find(c) != std::u32string::npos;
}
// 从一句话里取出姓氏；firstPerson = 说话人在说自己
struct NameHit { std::string surname; bool firstPerson; };
std::vector<NameHit> detectNames(const std::string& text) {
  std::vector<NameHit> out;
  std::u32string t = utf8_to_u32(text);
  struct Mark { std::u32string w; bool first; bool surnameOnly; };
  static const std::vector<Mark> marks = {
      {U"我叫", true, false}, {U"我的名字叫", true, false}, {U"我名字叫", true, false}, {U"本人叫", true, false},
      {U"我姓", true, true}, {U"本人姓", true, true},
      {U"他叫", false, false}, {U"她叫", false, false}, {U"病人叫", false, false}, {U"患者叫", false, false},
      {U"他姓", false, true}, {U"她姓", false, true}, {U"病人姓", false, true}, {U"患者姓", false, true},
      {U"姓名是", false, false}, {U"姓名：", false, false}, {U"姓名:", false, false}};
  for (auto& m : marks) {
    size_t pos = t.find(m.w);
    if (pos == std::u32string::npos) continue;
    size_t i = pos + m.w.size();
    std::u32string sur;
    for (auto& c : compoundSurnames()) if (t.compare(i, c.size(), c) == 0) sur = c;
    if (sur.empty() && i < t.size() && isSurname(t[i])) sur = std::u32string(1, t[i]);
    if (sur.empty()) continue;
    if (!m.surnameOnly) {  // 姓后面至少还要有一个汉字才像名字
      size_t j = i + sur.size();
      if (j >= t.size() || !is_cjk(t[j])) continue;
    }
    out.push_back({u32_to_utf8(sur), m.first});
    break;
  }
  return out;
}
// “您叫什么名字？”之后另一个人只答了两三个字
bool looksLikeBareName(const std::string& text, std::string& surname) {
  std::u32string t;
  for (char32_t c : utf8_to_u32(text)) if (is_cjk(c)) t.push_back(c); else if (c != U'。' && c != U'，' && c != U' ') return false;
  if (t.size() < 2 || t.size() > 4) return false;
  for (auto& c : compoundSurnames()) if (t.compare(0, c.size(), c) == 0 && t.size() >= 3) { surname = u32_to_utf8(c); return true; }
  if (!isSurname(t[0]) || t.size() > 3) return false;
  surname = u32_to_utf8(std::u32string(1, t[0]));
  return true;
}
}  // namespace

std::string Engine::displayLabel(const json& u) {
  std::string base = roleLabel(u);
  if (!aiActive()) return base;  // 基础模式不显示称呼
  int local = enc_["speakers"].value(std::to_string(u.value("speaker", 0)), 0);
  std::string lk = std::to_string(local);
  if (enc_["roles"].contains(lk) && enc_["roles"][lk].value("source", "") == "doctor") return base;  // 医生改的名优先
  if (!enc_.contains("names") || !enc_["names"].contains(lk)) return base;
  std::string name = enc_["names"][lk];
  for (const char* pre : {"家属", "医", "护", "患"})
    if (base.rfind(pre, 0) == 0) return std::string(pre) + name;
  return name;
}

void Engine::learnNames(const json& u) {
  if (!aiActive() || u.value("kind", "speech") != "speech") return;
  int local = enc_["speakers"].value(std::to_string(u.value("speaker", 0)), 0);
  std::string lk = std::to_string(local);
  std::string role = roleLabel(u);
  bool speakerIsDoctor = role.rfind("医", 0) == 0 || role.rfind("护", 0) == 0;
  if (!enc_.contains("names")) enc_["names"] = json::object();
  std::string text = u.contains("revised") ? u["revised"].get<std::string>() : u.value("text", "");
  for (auto& h : detectNames(text)) {
    std::string call = h.surname + "某";
    if (h.firstPerson) {
      if (speakerIsDoctor) continue;
      enc_["names"][lk] = call;
      if (role.rfind("家属", 0) != 0 && !enc_.contains("displayName")) enc_["displayName"] = call;
    } else if (!enc_.contains("displayName")) {
      enc_["displayName"] = call;
    }
  }
  // 医生刚问过名字，另一个人只答了名字
  if (utts_.size() >= 2) {
    const json& prev = utts_[utts_.size() - 2];
    std::string q = prev.value("text", "");
    bool asked = q.find("叫什么") != std::string::npos || q.find("贵姓") != std::string::npos || q.find("什么名字") != std::string::npos;
    std::string sur;
    if (asked && prev.value("speaker", 0) != u.value("speaker", 0) && !speakerIsDoctor && looksLikeBareName(text, sur)) {
      enc_["names"][lk] = sur + "某";
      if (role.rfind("家属", 0) != 0 && !enc_.contains("displayName")) enc_["displayName"] = sur + "某";
    }
  }
}

json Engine::snapshot() {
  bool ai = aiActive();
  int kw = keywordCount();
  bool coloring = kw > 3;  // CG-24
  json uttsView = buildRows(ai);
  json bubbles = json::array();
  for (auto& b : enc_["bubbles"]) {
    json v = b;
    std::string kind = b.value("kind", "keyword");
    bool kwKind = isKeywordKind(kind);
    v["green"] = (coloring && kwKind) ? b.value("green", 0) : 0;
    v["orange"] = (coloring && kwKind) ? displayedOrange(b["id"]) : 0;
    v["grey"] = !ai && b.value("source", "ai") != "manual";
    json with = json::array();
    for (auto& c : enc_["conflicts"]) {
      if (c.value("status", "open") != "open") continue;
      std::string other = c["a"] == b["id"] ? c.value("b", "") : c["b"] == b["id"] ? c.value("a", "") : "";
      if (!other.empty()) with.push_back({{"id", other}, {"conflictId", c["id"]}, {"level", c["level"]}, {"reason", c.value("reason", "")}});
    }
    v["conflictsWith"] = with;
    bubbles.push_back(v);
  }
  // 疑似疾病区（UI-51）、冲突区（UI-56）、未归属区（UI-57、CG-41）
  json suspects = json::array();
  std::set<std::string> supported;
  std::set<std::string> diseases;
  std::vector<json> sb;
  for (auto& b : enc_["bubbles"])
    if (b.value("kind", "") == "suspect" && b.value("status", "") != "rejected") sb.push_back(b);
  std::stable_sort(sb.begin(), sb.end(), [](const json& x, const json& y) {
    bool ax = x.value("status", "") == "accepted", ay = y.value("status", "") == "accepted";
    if (ax != ay) return ax;
    return x.value("level", 0) > y.value("level", 0);
  });
  auto textOf = [&](const std::string& id) { json* b = findBubble(id); return b ? b->value("text", "") : std::string(); };
  for (auto& b : sb) {
    json sup = json::array();
    for (auto& s : b.value("supporting", json::array())) {
      std::string t = textOf(s);
      if (!t.empty()) { sup.push_back({{"id", s}, {"text", t}}); supported.insert(s); }
    }
    diseases.insert(b.value("disease", ""));
    suspects.push_back({{"bubbleId", b["id"]}, {"disease", b.value("disease", "")}, {"accepted", b.value("status", "") == "accepted"},
                        {"level", b.value("level", 0)}, {"supporting", sup}, {"grey", !ai}});
  }
  for (auto& s : enc_["suspectSummary"]) {
    std::string d = s.value("disease", "");
    if (d.empty() || diseases.count(d)) continue;
    json sup = json::array();
    for (auto& id : s.value("supporting", json::array())) {
      std::string t = textOf(id);
      if (!t.empty()) { sup.push_back({{"id", id}, {"text", t}}); supported.insert(id); }
    }
    diseases.insert(d);
    suspects.push_back({{"disease", d}, {"accepted", false}, {"fromSummary", true}, {"supporting", sup}, {"grey", !ai}});
  }
  json unassigned = json::array();
  json conflictGroups = json::array();
  for (auto& b : enc_["bubbles"]) {
    if (!isKeywordKind(b.value("kind", "")) || b.value("status", "") == "rejected") continue;
    if (!suspects.empty() && !supported.count(b["id"])) {
      int mx = 0;
      for (auto& d : b.value("detail", json::array()))
        if (diseases.count(d.value("disease", ""))) mx = std::max(mx, d.value("level", 0));
      if (mx <= 4) unassigned.push_back({{"id", b["id"]}, {"text", b["text"]}, {"grey", !ai}});
    }
    int o = displayedOrange(b["id"]);
    if (o > 0) {
      json with = json::array();
      for (auto& c : enc_["conflicts"]) {
        if (c.value("status", "open") != "open") continue;
        std::string other = c["a"] == b["id"] ? c.value("b", "") : c["b"] == b["id"] ? c.value("a", "") : "";
        if (!other.empty()) with.push_back({{"id", other}, {"text", textOf(other)}, {"level", c["level"]}, {"conflictId", c["id"]}});
      }
      conflictGroups.push_back({{"bubbleId", b["id"]}, {"text", b["text"]}, {"orange", o}, {"with", with}, {"grey", !ai}});
    }
  }
  json links = json::array();
  for (auto& l : enc_["links"]) {
    json e;
    if (store_.loadEncounter(l, e))
      links.push_back({{"id", l}, {"seq", e["seq"]}, {"startedAt", e["startedAt"]}, {"brief", e["brief"]}});
  }
  const json& tpl = tpls_.get(enc_["emr"].value("template", "emergency-default"));
  json mode = {{"aiEnabled", settings_.value("aiEnabled", false)}, {"degraded", gw_.degraded()}, {"active", ai},
               {"state", !settings_.value("aiEnabled", false) ? "basic" : gw_.degraded() ? "degraded" : "ai"},
               {"agent", agent_.running()}, {"configured", !withTrial(settings_.value("api", json::object())).value("baseUrl", "").empty()},
               {"hasKey", !withTrial(settings_.value("api", json::object())).value("apiKey", "").empty()}};
  json images = json::array();
  for (auto& im : enc_["images"]) images.push_back(im);
  return {{"mode", mode},
          {"recording", {{"on", recording_}, {"since", recordingSince_}, {"needsNotice", recording_ && !settings_.value("recordingNoticeShown", false)},
                         {"healthy", !stalled_}, {"stalledSince", stalled_ ? stallFrom_ : 0},
                         {"gaps", enc_.value("recordingGaps", json::array())}, {"archive", !archiveKey_.empty()}}},
          {"asr", [&] { json a = asr_.status(); a["diarization"] = {{"ready", diar_.ready()}, {"active", ai && diar_.ready()},
                                                                   {"runs", diarRuns_}, {"lastMs", lastDiarMs_}, {"busy", diarBusy_.load()}}; return a; }()},
          {"partial", partial_},
          {"encounter", {{"id", enc_["id"]}, {"seq", enc_["seq"]}, {"startedAt", enc_["startedAt"]}, {"links", links},
                         // UI-77：基础模式始终“病患N”；AI 赋能模式认出姓氏后显示“病患张某”
                         {"title", (ai && enc_.contains("displayName")) ? "病患" + enc_["displayName"].get<std::string>()
                                                                       : "病患" + std::to_string(enc_["seq"].get<int>())},
                         {"notice", enc_["notice"]}}},
          {"utterances", uttsView},
          {"coloringActive", coloring},
          {"keywordCount", kw},
          {"bubbles", bubbles},
          {"followups", enc_["followups"]},
          {"suspects", suspects},
          {"unassigned", unassigned},
          {"conflictGroups", conflictGroups},
          {"redFlags", ai || !enc_["redFlags"].empty() ? enc_["redFlags"] : json::array()},
          {"timePoints", enc_["timePoints"]},
          {"images", images},
          {"marks", enc_["marks"]},
          {"documents", enc_["documents"]},
          {"writing", [&] {
             json visible = json::object();
             for (const auto& job : writing_) if (job["encounter"] == enc_["id"]) visible[job["kind"].get<std::string>()] = job;
             return visible;
           }()},
          {"instructionLog", enc_["instructionLog"]},
          {"emr", {{"template", tpl.value("id", "")}, {"templateName", tpl.value("name", "")}, {"sections", emr::sectionsView(enc_["emr"], tpl)}}},
          {"split", {{"suggestion", splitSuggestion_}, {"last", lastSplit_}}},
          {"busy", busy_},
          {"settings", {{"visionWarned", settings_.value("visionWarned", false)}, {"autoSplit", settings_.value("autoSplit", true)},
                        {"devTools", settings_.value("devTools", false)}, {"visionSource", gw_.visionSource()["source"]},
                        {"denoise", settings_.value("audioFront", json::object()).value("denoise", "weak")},
                        {"voiceEnhance", settings_.value("audioFront", json::object()).value("voiceEnhance", true)},
                        {"systemNs", settings_.value("audioFront", json::object()).value("systemNs", false)},
                        {"systemAgc", settings_.value("audioFront", json::object()).value("systemAgc", false)}}}};
}

void Engine::emit(const json& ev) {
  if (cb_.event) cb_.event(cb_.user, dumps(ev).c_str());
}
void Engine::emitSnapshot() { emit({{"type", "snapshot"}, {"data", snapshot()}}); }
void Engine::toast(const std::string& text, const json& action) {
  json t = {{"type", "toast"}, {"text", text}};
  if (!action.is_null()) t["action"] = action;
  emit(t);
}
void Engine::toAgent(const json& ev) {
  if (!aiActive() || !agent_.running()) return;
  json e = ev;
  e["encounterId"] = enc_["id"];
  agent_.dispatch(e);
}

json Engine::beginWriting(const std::string& kind) {
  for (auto& job : writing_) {
    if (job["encounter"] == enc_["id"] && job["kind"] == kind && kind != "instruction" &&
        (job["state"] == "pending" || job["state"] == "started")) job["state"] = "superseded";
  }
  std::string id = new_id("write");
  int64_t started = now_ms();
  writing_.push_back({{"id", id}, {"encounter", enc_["id"]}, {"kind", kind}, {"startedAt", started}, {"state", "pending"}, {"text", ""}});
  return {{"writeId", id}, {"deadline", started + 6000}};
}

bool Engine::updateWriting(const std::string& id, const std::string& text, const std::string& state) {
  if (id.empty()) return true; // 兼容旧 agent 结果
  for (auto& job : writing_) {
    if (job["id"] != id || job["encounter"] != enc_["id"]) continue;
    std::string current = job.value("state", "");
    if (current != "pending" && current != "started") return false;
    if (state != "keyword" && state != "failed" && !job.contains("firstMs")) {
      int64_t elapsed = now_ms() - job["startedAt"].get<int64_t>();
      if (elapsed >= 6000) return false;
      if (!text.empty()) {
        job["firstMs"] = elapsed;
        store_.audit("writing.first", {{"kind", job["kind"]}, {"elapsedMs", elapsed}});
      } else if (state == "started") return false;
    }
    if (state == "started") job["text"] = text;
    if (state == "done" || state == "keyword") job["text"] = "";
    job["state"] = state;
    return true;
  }
  return false;
}

// ---------------------------------------------------------------- 录音与识别
void Engine::feedAudio(const int16_t* pcm, int n, int rate) {
  if (n <= 0) return;
  int64_t start;
  {
    std::lock_guard<std::recursive_mutex> g(mu_);
    if (voiceOn_ && voiceBuf_.size() < (size_t)16000 * 30) voiceBuf_.insert(voiceBuf_.end(), pcm, pcm + n);  // UI-83
    if (!recording_) return;
    int64_t wall = now_ms();
    int64_t dur = (int64_t)n * 1000 / std::max(1, rate);
    // 录音时钟：连续送入时按样本数推进；暂停超过 1 秒后按墙钟重新对齐
    if (audioClock_ == 0 || wall - lastChunkWall_ > 1000) audioClock_ = wall - dur;
    start = audioClock_;
    audioClock_ += dur;
    lastChunkWall_ = wall;
    lastAudioWall_ = wall;
    if (stalled_) {  // 断流后恢复：把中断时段记进当前病患，界面上能看到（RE-24）
      stalled_ = false;
      alarmed_ = false;
      enc_["recordingGaps"].push_back({{"from", stallFrom_}, {"to", wall}});
      store_.audit("recording.resume", {{"gapMs", wall - stallFrom_}});
      emit({{"type", "recordingResumed"}, {"gapMs", wall - stallFrom_}});
      persist();
      emitSnapshot();
    }
  }
  ev_.append(pcm, (size_t)n, rate, start);  // 存证保持原样（DA-35）
  std::vector<int16_t> shaped(pcm, pcm + n);
  {
    std::lock_guard<std::recursive_mutex> g(mu_);
    json af = settings_.value("audioFront", json::object());
    front_.configure(af.value("denoise", "weak"), af.value("voiceEnhance", true));
  }
  front_.process(shaped.data(), shaped.size(), rate);
  noteCmd("audio.front", front_.lastMs());
  asr_.feed(shaped.data(), shaped.size(), start);
}

bool Engine::inVoiceSpan(int64_t start, int64_t end) const {
  int64_t len = std::max<int64_t>(1, end - start);
  auto over = [&](int64_t a, int64_t b) { return std::max<int64_t>(0, std::min(end, b) - std::max(start, a)); };
  for (auto& [a, b] : voiceSpans_) if (over(a, b) * 2 > len) return true;
  if (voiceOn_ && recording_ && over(voiceFrom_, (int64_t)1 << 60) * 2 > len) return true;
  return false;
}

void Engine::onFinal(const std::string& text, int64_t start, int64_t end, int speaker, double conf) {
  (void)speaker;  // DA-39：声纹聚类不再指定说话人
  std::lock_guard<std::recursive_mutex> g(mu_);
  partial_.clear();
  if (inVoiceSpan(start, end)) {  // UI-83：医生按住说的指令不进问诊转录
    emitSnapshot();
    return;
  }
  if (utf8_length(text) == 0) {
    emitSnapshot();
    return;
  }
  int64_t now = now_ms();
  int64_t anchor = std::min(start, now);
  bool reviewArmed = gw_.sttReviewReady();
  bool second = !reviewArmed;  // DA-44：没配复核时，这一窗的本地再识别就是第二遍
  std::string uid = addUtterance(text, start, end, 0, conf, "speech", false, false);
  SpanState sp;
  sp.uid = uid;
  sp.enc = enc_["id"];
  sp.pcmStart = anchor;
  sp.pcmEnd = end;
  sp.draftText = text;
  sp.stage = second ? "review" : "draft";
  sp.reviewArmed = reviewArmed;
  sp.groupReview = reviewArmed && gw_.sttReviewGroupsWindows();
  sp.told = false;
  if (!enc_.contains("spans") || !enc_["spans"].is_object()) enc_["spans"] = json::object();
  enc_["spans"][uid] = {{"stage", sp.stage}, {"version", sp.version}, {"pcmStart", sp.pcmStart}, {"pcmEnd", sp.pcmEnd}};
  spans_.push_back(sp);
  if (second) {
    seedLiteral(uid, text);
    sp.told = true;
    spans_.back().told = true;
    toAgent({{"type", "utterance"}, {"id", uid}, {"count", utts_.size()}});
  }
  persist();
  emitSnapshot();
  // #region agent log
  debug_log("engine.cpp:onFinal", "span visible",
            json{{"chars", (int)utf8_length(text)}, {"elapsed", (int)std::max<int64_t>(0, now - anchor)}, {"version", sp.version}, {"stage", sp.stage}}, "H5");
  // #endregion
  if (gw_.sttReady() && now < anchor + 3000) requestSpanStt(spans_.back(), "stt", anchor + 3000);
  if (sp.groupReview) requestGroupedReviews(now_ms());
  else if (sp.reviewArmed && now < anchor + 8000) requestSpanStt(spans_.back(), "stt-review", anchor + 8000);
}

std::string Engine::addUtterance(const std::string& text, int64_t start, int64_t end, int speaker, double conf, const std::string& kind, bool publish, bool cloud) {
  json u = {{"id", new_id("u")}, {"encounter", enc_["id"]}, {"start", start}, {"end", end}, {"speaker", speaker},
            {"text", text}, {"conf", conf}, {"kind", kind}};
  store_.insertUtterance(u);
  utts_.push_back(u);
  roleLabel(u);
  learnNames(u);
  persist();
  emitSnapshot();
  if (publish && kind == "speech") toAgent({{"type", "utterance"}, {"id", u["id"]}, {"count", utts_.size()}});
  if (cloud && publish && kind == "speech" && aiActive()) cloudTranscribe(u);
  return u["id"];
}

void Engine::seedLiteral(const std::string& uid, const std::string& text) {
  if (!settings_.value("aiEnabled", false)) return;
  if (!enc_.contains("bubbles") || !enc_["bubbles"].is_array()) enc_["bubbles"] = json::array();
  json kept = json::array();
  for (auto& b : enc_["bubbles"]) {
    bool mine = b.value("source", "") == "literal" && b.value("status", "") == "pending";
    bool thisU = false;
    if (b.contains("evidence") && b["evidence"].is_array())
      for (auto& e : b["evidence"]) if (e.is_string() && e.get<std::string>() == uid) thisU = true;
    if (mine && thisU) continue;
    kept.push_back(b);
  }
  enc_["bubbles"] = kept;
  bool skip = text.find("听不清") != std::string::npos || text.find("？") != std::string::npos || text.find('?') != std::string::npos;
  if (skip) return;
  for (auto& term : literalKeywords(text)) {
    bool dup = false;
    for (auto& b : enc_["bubbles"]) if (b.value("text", "") == term) dup = true;
    if (dup) continue;
    enc_["bubbles"].push_back({{"id", new_id("b")}, {"text", term}, {"kind", "keyword"}, {"status", "pending"}, {"source", "literal"},
                               {"section", "presentIllness"}, {"green", 0}, {"orange", 0}, {"grey", false}, {"evidence", json::array({uid})},
                               {"quote", term}});
  }
}

void Engine::requestSpanStt(const SpanState& sp, const std::string& target, int64_t deadline, const SpanState* next) {
  int64_t from = sp.pcmStart - (target == "stt-review" ? 1400 : 200);
  int64_t to = sp.pcmEnd + (target == "stt-review" ? 1400 : 300);
  if (target == "stt-review" && sp.groupReview) {
    from = sp.pcmStart;
    to = next ? next->pcmEnd : sp.pcmEnd;
  }
  if (to - from > 5000) from = to - 5000;
  std::vector<int16_t> pcm;
  int rate = 16000;
  if (!ev_.clip(from, to, pcm, rate) || pcm.size() < 3200) return;
  prepareAsrAudio(pcm, rate);
  auto wav = make_wav(pcm.data(), pcm.size(), rate);
  std::string path = join_path(cfg_.value("cacheDir", join_path(cfg_.value("dataDir", "."), "cache")), "stt-" + target + "-" + sp.uid + ".wav");
  if (!write_file(path, wav.data(), wav.size())) return;
  int64_t ms = (int64_t)pcm.size() * 1000 / rate;
  int64_t timeout = deadline - now_ms();
  if (timeout <= 0) { remove_file(path); return; }
  std::string uid = sp.uid, stage = target == "stt-review" ? "review" : "draft";
  std::string nextUid = next ? next->uid : "";
  int64_t nextDeadline = next ? next->pcmStart + 8000 : deadline;
  auto error = gw_.request({{"target", target}, {"file", path}, {"ms", ms}, {"timeoutMs", timeout}},
              [this, uid, nextUid, path, stage, deadline, nextDeadline](int st, const std::string& body) {
                remove_file(path);
                json r = json::parse(body, nullptr, false);
                std::string text = (st >= 200 && st < 300 && r.contains("text") && r["text"].is_string()) ? r["text"].get<std::string>() : "";
                if (text.empty()) return;
                if (nextUid.empty()) { applySpanText(uid, text, stage, deadline); return; }
                std::lock_guard<std::recursive_mutex> g(mu_);
                auto first = std::find_if(spans_.begin(), spans_.end(), [&](const SpanState& s) { return s.uid == uid; });
                if (first == spans_.end() || first + 1 == spans_.end() || (first + 1)->uid != nextUid || now_ms() >= deadline) return;
                auto [left, right] = splitReviewText(first->draftText, (first + 1)->draftText, text);
                if (left.empty() || right.empty()) return;
                applySpanText(uid, left, stage, deadline);
                applySpanText(nextUid, right, stage, nextDeadline);
              });
  if (!error.empty()) remove_file(path);
}

void Engine::requestGroupedReviews(int64_t now) {
  auto pending = [&](const SpanState& s) {
    return s.groupReview && !s.reviewSent && s.stage == "draft" && s.enc == enc_["id"] && now < s.pcmStart + 8000;
  };
  size_t from = spans_.size();
  while (from > 0 && spans_[from - 1].pcmStart + 8000 > now) --from;
  for (size_t i = from; i < spans_.size(); ++i) {
    auto& span = spans_[i];
    if (!pending(span)) continue;
    SpanState* next = i + 1 < spans_.size() && pending(spans_[i + 1]) ? &spans_[i + 1] : nullptr;
    if (next && (next->pcmStart < span.pcmEnd - 250 || next->pcmStart > span.pcmEnd + 350 ||
                 next->pcmEnd - span.pcmStart > 4800)) next = nullptr;
    if (!next && recording_ && i + 1 == spans_.size() && now < span.pcmStart + 4850) continue;
    span.reviewSent = true;
    if (next) next->reviewSent = true;
    requestSpanStt(span, "stt-review", span.pcmStart + 8000, next);
  }
}

void Engine::applySpanText(const std::string& uid, const std::string& text, const std::string& stage, int64_t deadline) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (utf8_length(text) == 0 || now_ms() >= deadline) return;
  SpanState* sp = nullptr;
  for (auto& s : spans_) if (s.uid == uid) sp = &s;
  if (!sp || sp->enc != enc_.value("id", "")) return;
  if (stage == "draft" && sp->stage != "draft") return;
  if (stage == "review" && sp->stage == "timeout") return;
  json* u = nullptr;
  for (auto& x : utts_) if (x.value("id", "") == uid) u = &x;
  if (!u || u->contains("revised")) return;
  if (!enc_.contains("cloudText") || !enc_["cloudText"].is_object()) enc_["cloudText"] = json::object();
  enc_["cloudText"][uid] = text;
  sp->version += 1;
  sp->stage = stage;
  if (stage == "draft") { sp->draftText = text; sp->externalDraft = true; }
  if (!enc_.contains("spans") || !enc_["spans"].is_object()) enc_["spans"] = json::object();
  enc_["spans"][uid] = {{"stage", sp->stage}, {"version", sp->version}, {"pcmStart", sp->pcmStart}, {"pcmEnd", sp->pcmEnd}};
  bool tell = false;
  if (stage == "review") {
    seedLiteral(uid, text);
    if (!sp->told) { sp->told = true; tell = true; }
  }
  persist();
  emitSnapshot();
  if (tell) toAgent({{"type", "utterance"}, {"id", uid}, {"count", utts_.size()}});
  else if (stage == "review") toAgent({{"type", "transcript.revised"}, {"id", uid}, {"version", sp->version}});
  // #region agent log
  debug_log("engine.cpp:applySpanText", "span updated",
            json{{"chars", (int)utf8_length(text)}, {"elapsed", (int)std::max<int64_t>(0, now_ms() - sp->pcmStart)}, {"version", sp->version}, {"stage", sp->stage}}, "H5");
  // #endregion
}

void Engine::markSpanTimeouts(int64_t now) {
  bool changed = false;
  for (auto& sp : spans_) {
    if (!sp.reviewArmed || sp.stage != "draft" || sp.enc != enc_.value("id", "") || now < sp.pcmStart + 8000) continue;
    sp.stage = "timeout";
    if (enc_.contains("spans") && enc_["spans"].contains(sp.uid)) enc_["spans"][sp.uid]["stage"] = "timeout";
    changed = true;
    // #region agent log
    debug_log("engine.cpp:markSpanTimeouts", "review timeout",
              json{{"elapsed", (int)(now - sp.pcmStart)}, {"version", sp.version}, {"stage", sp.stage}}, "H5");
    // #endregion
  }
  if (changed) { persist(); emitSnapshot(); }
}

json Engine::voiceFor(int64_t start, int64_t end) const {
  json out = json::array();
  if (!enc_.contains("voiceTimeline") || !enc_["voiceTimeline"].is_array()) return out;
  for (auto& s : enc_["voiceTimeline"]) {
    int64_t a = s.value("start", (int64_t)0), b = s.value("end", (int64_t)0);
    int64_t o0 = std::max(a, start), o1 = std::min(b, end);
    if (o1 - o0 < 200) continue;
    out.push_back({{"startMs", o0 - start}, {"endMs", o1 - start}, {"speaker", s.value("speaker", 0)}});
  }
  return out;
}

void Engine::trySendSegment(const std::string& id) {
  for (auto& p : pending_) {
    if (p.id != id || p.sent || p.needDiar || p.needCloud) continue;
    p.sent = true;
    toAgent({{"type", "segment"}, {"draftId", p.id}, {"text", p.text}, {"start", p.start}, {"end", p.end}, {"voice", voiceFor(p.start, p.end)}});
    return;
  }
}

void Engine::cloudPending(const std::string& id) {
  PendingSpan* p = nullptr;
  for (auto& s : pending_) if (s.id == id) p = &s;
  if (!p) return;
  if (!gw_.sttReady()) { p->needCloud = false; return; }
  std::vector<int16_t> pcm;
  int rate = 16000;
  if (!ev_.clip(p->start - 200, p->end + 300, pcm, rate) || pcm.size() < 3200) { p->needCloud = false; return; }
  prepareAsrAudio(pcm, rate);
  auto wav = make_wav(pcm.data(), pcm.size(), rate);
  std::string path = join_path(cfg_.value("cacheDir", join_path(cfg_.value("dataDir", "."), "cache")), "stt-" + id + ".wav");
  if (!write_file(path, wav.data(), wav.size())) { p->needCloud = false; return; }
  std::string encId = enc_["id"];
  int64_t ms = (int64_t)pcm.size() * 1000 / rate;
  int64_t timeout = p->settleAt - now_ms();
  if (timeout <= 0) { remove_file(path); p->needCloud = false; return; }
  std::string err = gw_.request({{"target", "stt"}, {"file", path}, {"ms", ms}, {"timeoutMs", timeout}}, [this, id, encId, path](int st, const std::string& body) {
    remove_file(path);
    json r = json::parse(body, nullptr, false);
    std::string text = (st >= 200 && st < 300 && r.contains("text") && r["text"].is_string()) ? r["text"].get<std::string>() : "";
    std::lock_guard<std::recursive_mutex> g(mu_);
    if (enc_["id"] != encId) return;
    for (auto& s : pending_) if (s.id == id && !s.sent && now_ms() < s.settleAt) {
      if (!text.empty()) {
        s.text = std::move(text);
        double dur = std::max(0.3, (s.end - s.start) / 1000.0);
        s.conf = std::min(1.0, (double)utf8_length(s.text) / dur / 2.0);
      }
      s.needCloud = false;
      trySendSegment(id);
      emitSnapshot();
      return;
    }
  });
  if (!err.empty()) { remove_file(path); p->needCloud = false; }
}

void Engine::commitSpan(const std::string& id, const json& result) {
  PendingSpan span;
  bool found = false;
  for (auto& s : pending_) if (s.id == id) { span = s; found = true; break; }
  if (!found) return;
  pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [&](const PendingSpan& s) { return s.id == id; }), pending_.end());
  json sentences = result.value("sentences", json::array());
  std::string joined;
  if (sentences.is_array()) for (auto& s : sentences) joined += s.value("text", "");
  bool ok = sentences.is_array() && !sentences.empty() && compactText(joined) == compactText(span.text);
  for (auto& a : result.value("assignments", json::array())) {
    if (!ok || !a.contains("label") || !a["label"].is_string()) continue;
    std::string lk = std::to_string(a.value("speaker", 0));
    if (lk == "0") continue;
    if (enc_["roles"].contains(lk) && enc_["roles"][lk].value("source", "") == "doctor") continue;
    enc_["roles"][lk] = {{"label", a["label"]}, {"source", "ai"}, {"at", now_ms()}};
  }
  int committed = 1;
  if (!ok) {
    addUtterance(span.text, span.start, span.end, 0, span.conf, "speech", false);
  } else {
    std::u32string whole = utf8_to_u32(span.text);
    size_t total = std::max<size_t>(1, whole.size());
    size_t used = 0;
    int64_t dur = span.end - span.start;
    committed = 0;
    size_t nSent = sentences.size();
    size_t idx = 0;
    for (auto& s : sentences) {
      std::string piece = s.value("text", "");
      idx++;
      if (piece.empty()) continue;
      size_t n = utf8_to_u32(piece).size();
      int64_t a = span.start + dur * (int64_t)used / (int64_t)total;
      used += n;
      int64_t b = (idx == nSent) ? span.end : span.start + dur * (int64_t)used / (int64_t)total;
      if (b < a) b = a;
      int spk = s.value("speaker", 0);
      int cluster = spk > 0 ? clusterOfLocal(spk) : 0;
      addUtterance(piece, a, b, cluster, span.conf, "speech", false);
      committed++;
    }
    if (committed == 0) addUtterance(span.text, span.start, span.end, 0, span.conf, "speech", false);
  }
  // #region agent log
  debug_log("engine.cpp:commitSpan", ok ? "segment committed" : "segment rejected, full text kept",
            json{{"sentences", ok ? committed : 0}, {"rejected", ok ? 0 : 1}, {"committed", std::max(1, committed)},
                 {"chars", (int)utf8_length(span.text)}},
            "H3");
  // #endregion
  toAgent({{"type", "utterance"}, {"count", utts_.size()}});
}

// ---------------------------------------------------------------- 气泡
bool Engine::acceptBubble(const std::string& id, std::string* err) {
  json* bp = findBubble(id);
  if (!bp) { if (err) *err = "气泡不存在"; return false; }
  json& b = *bp;
  if (b.value("status", "") == "accepted") return true;
  b["status"] = "accepted";
  b["acceptedAt"] = now_ms();
  std::string kind = b.value("kind", "keyword");
  // EM-22：气泡入病历（本地操作，基础模式的灰显气泡同样可以，UI-74 调整）
  if (kind == "suspect") emr::append(enc_["emr"], "diagnosis", b.value("disease", "") + "？", "bubble");
  else if (kind == "exam") emr::append(enc_["emr"], "plan", "建议完善：" + b.value("text", ""), "bubble");
  else emr::append(enc_["emr"], b.value("section", "presentIllness"), b.value("text", ""), "bubble");
  if (aiActive()) {
    toAgent({{"type", "bubble"}, {"action", "accept"}, {"id", id}});  // CG-35：点选即刷新
    if (isKeywordKind(kind) && b.value("green", 0) >= 7 && keywordCount() > 3) toAgent({{"type", "infer"}, {"bubbleId", id}});  // CG-26、OQ-34
    if (kind == "suspect") toAgent({{"type", "exams"}, {"bubbleId", id}, {"disease", b.value("disease", "")}});  // CG-27
  }
  return true;
}

// ---------------------------------------------------------------- agent 提议的校验与落地（AG-7）
json Engine::applyAnalyze(const json& r) {
  int dropped = 0;
  std::map<std::string, std::string> newIds;
  auto resolve = [&](const json& ref) -> std::string {
    if (!ref.is_string()) return "";
    std::string s = ref;
    if (s.rfind("new:", 0) == 0) return newIds.count(s) ? newIds[s] : "";
    return findBubble(s) ? s : "";
  };
  // 1. 新气泡：必须有原文引用（AG-16），同义不重复（UI-23），曾被拒绝的同名词不再推
  int i = 0;
  for (auto& nb : r.value("newBubbles", json::array())) {
    std::string key = "new:" + std::to_string(i++);
    std::string text = nb.value("text", "");
    auto ev = validEvidence(nb.value("evidence", json::array()));
    if (text.empty() || utf8_length(text) > 40 || ev.empty()) { dropped++; continue; }
    std::string dup;
    for (auto& b : enc_["bubbles"]) if (b.value("text", "") == text) dup = b["id"];
    if (!dup.empty()) { newIds[key] = dup; continue; }
    std::string sec = nb.value("section", "presentIllness");
    if (!kSections.count(sec)) sec = "presentIllness";
    bool fromImage = false;
    for (auto& e : ev) for (auto& u : utts_) if (u["id"] == e && u.value("kind", "") == "image") fromImage = true;
    json b = {{"id", new_id("b")}, {"text", text}, {"kind", fromImage ? "image" : "keyword"}, {"section", sec},
              {"status", "pending"}, {"source", "ai"}, {"evidence", ev}, {"quote", nb.value("quote", "")},
              {"origin", nb.value("source", "")}, {"green", 0}, {"detail", json::array()}, {"createdAt", now_ms()},
              {"rubric", "green.v1/orange.v1"}};
    newIds[key] = b["id"];
    enc_["bubbles"].push_back(b);
  }
  // 2. 绿级（CG-34）
  for (auto& gr : r.value("grades", json::array())) {
    std::string id = resolve(gr.value("bubbleId", json()));
    int g = clampLevel(gr.value("green", json()));
    if (id.empty() || g < 0) { dropped++; continue; }
    json& b = bubble(id);
    if (b.value("status", "") == "rejected") continue;
    json detail = json::array();
    for (auto& d : gr.value("detail", json::array())) {
      int lv = clampLevel(d.value("level", json()));
      if (lv < 0 || d.value("disease", "").empty()) continue;
      detail.push_back({{"disease", d["disease"]}, {"level", lv}, {"band", bandOfGreen(lv)}, {"reason", d.value("reason", "")},
                        {"evidence", validEvidence(d.value("evidence", json::array()))}});
    }
    b["green"] = g;
    b["greenBand"] = bandOfGreen(g);
    b["detail"] = detail;
    if (gr.contains("credibility") && gr["credibility"].is_string()) b["credibility"] = gr["credibility"];
  }
  // 3. 冲突对（CG-33、CG-38）：整体重评；已追问的保留为历史，若再次报出则重新打开（CG-39）
  json fresh = json::array();
  std::set<std::pair<std::string, std::string>> seen;
  for (auto& c : r.value("conflicts", json::array())) {
    std::string a = resolve(c.value("a", json())), b = resolve(c.value("b", json()));
    int lv = clampLevel(c.value("level", json()));
    auto ev = validEvidence(c.value("evidence", json::array()));
    if (a.empty() || b.empty() || a == b || lv < 1 || ev.empty()) { dropped++; continue; }
    auto key = std::minmax(a, b);
    if (seen.count(key)) continue;
    seen.insert(key);
    std::string cid;
    for (auto& old : enc_["conflicts"]) if (std::minmax(old.value("a", ""), old.value("b", "")) == key) cid = old["id"];
    fresh.push_back({{"id", cid.empty() ? new_id("c") : cid}, {"a", a}, {"b", b}, {"level", lv}, {"band", bandOfOrange(lv)},
                     {"reason", c.value("reason", "")}, {"evidence", ev}, {"status", "open"}});
  }
  for (auto& old : enc_["conflicts"]) {
    if (old.value("status", "") != "asked") continue;
    if (!seen.count(std::minmax(old.value("a", ""), old.value("b", "")))) fresh.push_back(old);
  }
  enc_["conflicts"] = fresh;
  for (auto& cid : r.value("askedConflicts", json::array()))
    for (auto& c : enc_["conflicts"]) if (c["id"] == cid) c["status"] = "asked";
  // 4. 危险信号（CG-49）、关键时间点（CG-47）
  if (r.contains("redFlags") && r["redFlags"].is_array()) {
    json flags = json::array();
    for (auto& f : r["redFlags"]) {
      auto ev = validEvidence(f.value("evidence", json::array()));
      if (f.value("text", "").empty() || ev.empty()) continue;
      bool ack = false;
      for (auto& o : enc_["redFlags"]) if (o.value("text", "") == f["text"]) ack = o.value("ack", false);
      flags.push_back({{"text", f["text"]}, {"level", f.value("level", "high")}, {"evidence", ev}, {"ack", ack}});
    }
    bool newHigh = false;
    for (auto& f : flags) if (!f["ack"].get<bool>() && f["level"] == "high") newHigh = true;
    enc_["redFlags"] = flags;
    if (newHigh) emit({{"type", "vibrate"}});
  }
  if (r.contains("timePoints") && r["timePoints"].is_array()) {
    json tps = json::array();
    for (auto& t : r["timePoints"]) {
      auto ev = validEvidence(t.value("evidence", json::array()));
      if (t.value("label", "").empty() || ev.empty()) continue;
      tps.push_back({{"label", t["label"]}, {"value", t.value("value", "")}, {"evidence", ev}, {"conflicting", t.value("conflicting", false)}});
    }
    enc_["timePoints"] = tps;
  }
  return {{"ok", true}, {"dropped", dropped}, {"bubbles", enc_["bubbles"].size()}};
}

// ---------------------------------------------------------------- 自动分病患（PS）
json Engine::applySplit(size_t idx, const std::string& targetEncId, bool automatic) {
  if (idx == 0 || idx >= utts_.size()) return {{"ok", false}, {"error", "分割点无效（之前至少要保留一句）"}};
  json moved = json::array(), keep = json::array();
  for (size_t i = 0; i < utts_.size(); i++) (i < idx ? keep : moved).push_back(utts_[i]);
  std::set<std::string> movedIds;
  for (auto& u : moved) movedIds.insert(u["id"]);
  int64_t cut = moved[0].value("start", now_ms());
  // 旧病患：去掉引用了移走话语的 AI 内容（PS-7 不得引用另一位病患的话）
  json bubbles = json::array();
  std::set<std::string> removed;
  for (auto& b : enc_["bubbles"]) {
    json ev = json::array();
    for (auto& e : b.value("evidence", json::array())) if (!movedIds.count(e)) ev.push_back(e);
    if (ev.empty() && b.value("source", "") != "manual") { removed.insert(b["id"]); continue; }
    b["evidence"] = ev;
    bubbles.push_back(b);
  }
  enc_["bubbles"] = bubbles;
  json cs = json::array();
  for (auto& c : enc_["conflicts"]) if (!removed.count(c["a"]) && !removed.count(c["b"])) cs.push_back(c);
  enc_["conflicts"] = cs;
  ev_.seal();
  std::string oldId = enc_["id"];
  int oldSeq = enc_["seq"];
  utts_ = keep;
  enc_["endedAt"] = cut;
  if (!enc_["ranges"].empty()) enc_["ranges"].back()["to"] = cut;
  Deferred unused;
  // 旧病患按“保存并新建”归档（PS-3）
  {
    bool saveAi = aiActive();
    enc_["status"] = "archived";
    auto& s = enc_["emr"]["sections"];
    enc_["brief"] = {{"chief", s.contains("chiefComplaint") ? s["chiefComplaint"].value("text", "") : ""},
                     {"dx", s.contains("diagnosis") ? s["diagnosis"].value("text", "") : ""}, {"utterances", keep.size()}};
    persist();
    (void)saveAi;
  }
  if (targetEncId.empty()) {
    startEncounter(cut);
  } else {
    json t;
    if (!store_.loadEncounter(targetEncId, t)) return {{"ok", false}, {"error", "目标病患不存在"}};
    enc_ = t;
    enc_["status"] = "active";
    enc_["ranges"].push_back({{"from", cut}, {"to", 0}});
    utts_ = store_.utterancesOf(targetEncId);
    pending_.clear();
  spans_.clear();
  }
  for (auto& u : moved) {
    store_.setUtteranceEncounter(u["id"], enc_["id"]);
    u["encounter"] = enc_["id"];
    utts_.push_back(u);
  }
  std::sort(utts_.begin(), utts_.end(), [](const json& a, const json& b) { return a.value("start", (int64_t)0) < b.value("start", (int64_t)0); });
  for (auto& u : utts_) roleLabel(u);
  enc_["splitFrom"] = {{"encounterId", oldId}, {"seq", oldSeq}, {"atUtterance", moved[0]["id"]}, {"auto", automatic}, {"at", now_ms()}};
  persist();
  lastSplit_ = {{"id", new_id("s")}, {"from", oldId}, {"fromSeq", oldSeq}, {"to", enc_["id"]}, {"toSeq", enc_["seq"]},
                {"newEncounter", targetEncId.empty()}, {"moved", movedIds.size()}, {"auto", automatic}, {"at", now_ms()}};
  splitSuggestion_ = nullptr;
  store_.audit(automatic ? "split.auto" : "split.manual", {{"from", oldSeq}, {"to", enc_["seq"]}, {"moved", movedIds.size()}});
  toAgent({{"type", "reset"}});
  toAgent({{"type", "regrade"}});
  return {{"ok", true}, {"split", lastSplit_}};
}

json Engine::undoSplit() {
  if (lastSplit_.is_null()) return {{"ok", false}, {"error", "没有可撤销的切分"}};
  std::string fromId = lastSplit_["from"], toId = lastSplit_["to"];
  if (enc_["id"] != toId) return {{"ok", false}, {"error", "当前病患已变化，不能撤销"}};
  json moved = utts_;
  json from;
  if (!store_.loadEncounter(fromId, from)) return {{"ok", false}, {"error", "原病患不存在"}};
  bool wasNew = lastSplit_.value("newEncounter", true);
  if (wasNew) {
    enc_["status"] = "merged";  // 撤销自动新建的病患：不出现在列表
    persist();
  } else {
    // 并回到已有病患的情况：只把移过来的话语还回去
    json keepHere = json::array();
    std::string at = enc_["splitFrom"].value("atUtterance", "");
    bool past = false;
    json back = json::array();
    for (auto& u : utts_) {
      if (u["id"] == at) past = true;
      (past ? back : keepHere).push_back(u);
    }
    moved = back;
    utts_ = keepHere;
    enc_["status"] = "archived";
    persist();
  }
  enc_ = from;
  enc_["status"] = "active";
  if (!enc_["ranges"].empty()) enc_["ranges"].back()["to"] = 0;
  utts_ = store_.utterancesOf(fromId);
  pending_.clear();
  spans_.clear();
  for (auto& u : moved) {
    store_.setUtteranceEncounter(u["id"], fromId);
    u["encounter"] = fromId;
    utts_.push_back(u);
  }
  std::sort(utts_.begin(), utts_.end(), [](const json& a, const json& b) { return a.value("start", (int64_t)0) < b.value("start", (int64_t)0); });
  persist();
  store_.audit("split.undo", {{"to", enc_["seq"]}});
  lastSplit_ = nullptr;
  toAgent({{"type", "reset"}});
  toAgent({{"type", "regrade"}});
  return {{"ok", true}};
}

void Engine::resumeEncounter(const std::string& id, Deferred& later) {
  closeEncounter(true, later);
  json t;
  if (!store_.loadEncounter(id, t)) { startEncounter(now_ms()); return; }
  enc_ = t;
  enc_["status"] = "active";
  enc_["ranges"].push_back({{"from", now_ms()}, {"to", 0}});
  utts_ = store_.utterancesOf(id);
  pending_.clear();
  spans_.clear();
  persist();
  toAgent({{"type", "reset"}});
}

// ---------------------------------------------------------------- agent 启停
void Engine::startAgent(Deferred& later) {
  if (agent_.running() || bundleJs_.empty()) return;
  later.push_back([this] {
    std::string err;
    bool ok = agent_.start(
        bundleJs_, [this](const std::string& m, const json& p) { return agentCall(m, p); },
        [this](int64_t jsId, const json& spec) {
          return gw_.request(spec, [this, jsId](int st, const std::string& body) { agent_.resolve(jsId, st, body); });
        },
        [this](const std::string& lv, const std::string& msg) {
          std::lock_guard<std::recursive_mutex> g(mu_);
          traces_.push_back({{"at", now_ms()}, {"level", lv}, {"msg", msg.substr(0, 400)}});
          if (traces_.size() > 200) traces_.erase(traces_.begin());
        },
        &err);
    std::lock_guard<std::recursive_mutex> g(mu_);
    if (!ok) toast("AI 内核启动失败：" + err.substr(0, 120));
    else {
      agent_.dispatch({{"type", "config"}, {"settings", {{"modelVision", settings_["api"].value("modelVision", false)}}}});
      toAgent({{"type", "regrade"}});
      // UI-74 第 6 条：回到 AI 赋能模式后，已接受的绿 7–10 气泡这时才推出“疑似”
      for (auto& b : enc_["bubbles"]) {
        if (b.value("status", "") != "accepted" || b.value("green", 0) < 7 || !isKeywordKind(b.value("kind", ""))) continue;
        bool pushed = false;
        for (auto& s : enc_["bubbles"]) if (s.value("kind", "") == "suspect" && s.value("parent", "") == b["id"]) pushed = true;
        if (!pushed) toAgent({{"type", "infer"}, {"bubbleId", b["id"]}});
      }
    }
    emitSnapshot();
  });
}

// ---------------------------------------------------------------- 对外入口
json Engine::call(const std::string& method, const json& params) {
  // Restore persisted AI mode after the platform has installed its host callbacks.
  Deferred restore;
  {
    std::lock_guard<std::recursive_mutex> g(mu_);
    if (method != "mode.setAi" && cb_.http && settings_.value("aiEnabled", false) && !gw_.open()) {
      gw_.setOpen(true);
      startAgent(restore);
    }
  }
  for (auto& f : restore) f();
  Deferred later;
  json r;
  auto t0 = std::chrono::steady_clock::now();
  {
    std::lock_guard<std::recursive_mutex> g(mu_);
    try {
      r = dispatch(method, params, later);
    } catch (const std::exception& e) {
      r = {{"ok", false}, {"error", e.what()}};
    }
    if (!r.contains("ok")) r["ok"] = true;
    if (method != "snapshot" && method != "debug.stats" && method != "debug.feedback" && method.rfind("calc.", 0) != 0 && method.rfind("ref.", 0) != 0 && method.rfind("icd.", 0) != 0 && method.rfind("search.", 0) != 0)
      emitSnapshot();
  }
  for (auto& f : later) f();  // 需要等待其他线程的动作放到锁外执行（避免死锁）
  int ms = (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  noteCmd(method, ms);  // AR-67：命令耗时，不记参数
  return r;
}

void Engine::httpDone(int64_t id, int status, const std::string& body) { gw_.complete(id, status, body); }

void Engine::ocrDone(int64_t id, const std::string& text) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  auto it = ocrPending_.find(id);
  if (it == ocrPending_.end()) return;
  std::string imageId = it->second;
  ocrPending_.erase(it);
  for (auto& im : enc_["images"])
    if (im["id"] == imageId) {
      im["ocr"] = text;
      im["ocrStatus"] = "done";
    }
  for (auto& u : utts_) if (u["id"] == imageId) u["text"] = text.empty() ? "[图片]" : "[图片文字] " + text;
  persist();
  emitSnapshot();
  if (!text.empty()) toAgent({{"type", "ocrText"}, {"imageId", imageId}});  // PI-24 第 3 条
}

json Engine::dispatch(const std::string& m, const json& p, Deferred& later) {
  if (m == "snapshot") return {{"ok", true}, {"data", snapshot()}};

  // ---- 设置与模式
  if (m == "settings.get") {
    json s = settings_;
    s["api"] = withTrial(s.value("api", json::object()));
    auto mask = [](json& o) { if (o.contains("apiKey")) { o["hasKey"] = !o["apiKey"].get<std::string>().empty(); o["apiKey"] = ""; } };
    mask(s["api"]);
    mask(s["api"]["vision"]);
    if (s["api"].contains("stt")) mask(s["api"]["stt"]);
    if (s["api"].contains("sttReview")) mask(s["api"]["sttReview"]);
    if (s["api"]["vision"].contains("routes")) for (auto& r : s["api"]["vision"]["routes"]) mask(r);
    return {{"ok", true}, {"data", s}};
  }
  if (m == "settings.set") {
    json patch = p.value("patch", json::object());
    // 空密钥表示“不修改”
    if (patch.contains("api") && patch["api"].contains("apiKey") && patch["api"]["apiKey"] == "") patch["api"].erase("apiKey");
    if (patch.contains("api") && patch["api"].contains("stt") && patch["api"]["stt"].contains("apiKey") && patch["api"]["stt"]["apiKey"] == "")
      patch["api"]["stt"].erase("apiKey");
    if (patch.contains("api") && patch["api"].contains("sttReview") && patch["api"]["sttReview"].contains("apiKey") && patch["api"]["sttReview"]["apiKey"] == "")
      patch["api"]["sttReview"].erase("apiKey");
    if (patch.contains("api") && patch["api"].contains("vision") && patch["api"]["vision"].contains("apiKey") && patch["api"]["vision"]["apiKey"] == "")
      patch["api"]["vision"].erase("apiKey");
    // 识图通道整表替换；留空的密钥沿用同一位置原来的密钥（AG-46）
    if (patch.contains("api") && patch["api"].contains("vision") && patch["api"]["vision"].contains("routes")) {
      json oldRoutes = settings_["api"]["vision"].value("routes", json::array());
      auto& nr = patch["api"]["vision"]["routes"];
      for (size_t i = 0; i < nr.size(); i++)
        if (nr[i].value("apiKey", "").empty() && i < oldRoutes.size()) nr[i]["apiKey"] = oldRoutes[i].value("apiKey", "");
      settings_["api"]["vision"]["routes"] = nr;
      patch["api"]["vision"].erase("routes");
    }
    patch.erase("aiEnabled");
    settings_.merge_patch(patch);
    saveSettings();
    gw_.configure(withTrial(settings_["api"]));
    store_.audit("settings.change", {{"keys", [&] { json k = json::array(); for (auto& [a, b] : patch.items()) k.push_back(a); return k; }()}});
    if (agent_.running()) agent_.dispatch({{"type", "config"}, {"settings", {{"modelVision", settings_["api"].value("modelVision", false)}}}});
    return {{"ok", true}};
  }
  if (m == "mode.setAi") {
    bool on = p.value("on", false);
    if (on) {
      // UI-48：每次切到 AI 赋能模式都要医生勾选“我已知悉”
      if (!p.value("acknowledged", false)) return {{"ok", false}, {"error", "需要先确认 AI 赋能模式警告"}};
      settings_["aiEnabled"] = true;
      saveSettings();
      gw_.setOpen(true);
      gw_.resetDegrade();
      store_.audit("ai.enable", {{"seq", enc_["seq"]}});
      if (p.contains("noticeTarget")) enc_["notice"]["ai"] = {{"target", p["noticeTarget"]}, {"at", now_ms()}};
      persist();
      if (bundleJs_.empty()) toast("此安装包没有 AI 内核文件，AI 功能不可用");
      startAgent(later);
    } else {
      // AR-52：基础模式 = AI 接口无效；已有 AI 内容保留灰显（UI-74）
      settings_["aiEnabled"] = false;
      saveSettings();
      gw_.setOpen(false);
      store_.audit("ai.disable", {{"seq", enc_["seq"]}});
      later.push_back([this] { agent_.stop(); std::lock_guard<std::recursive_mutex> g(mu_); emitSnapshot(); });
    }
    return {{"ok", true}};
  }
  if (m == "mode.retry") {
    gw_.resetDegrade();
    store_.audit("ai.retry", json::object());
    if (settings_.value("aiEnabled", false)) {
      if (!agent_.running()) startAgent(later);
      else toAgent({{"type", "regrade"}});
    }
    return {{"ok", true}};
  }

  // ---- 录音与识别
  if (m == "recording.set") {
    bool on = p.value("on", false);
    if (on != settings_.value("recordingOn", false)) { settings_["recordingOn"] = on; saveSettings(); }
    if (on && !recording_) { recording_ = true; recordingSince_ = now_ms(); audioClock_ = 0; lastAudioWall_ = now_ms(); store_.audit("recording.on", {{"seq", enc_["seq"]}}); }
    if (!on && recording_) {
      recording_ = false;
      stalled_ = false;
      ev_.seal();  // RE-15
      later.push_back([this] { asr_.flush(); });
      store_.audit("recording.off", {{"seq", enc_["seq"]}});
    }
    return {{"ok", true}};
  }
  if (m == "notice.record") {
    // RE-6、UI-70：记录告知对象（本人 / 监护人 / 近亲属 / 陪同人）
    std::string kind = p.value("kind", "recording");
    enc_["notice"][kind] = {{"target", p.value("target", "本人")}, {"at", now_ms()}};
    if (kind == "recording" && !settings_.value("recordingNoticeShown", false)) {  // RE-22：只在第一次弹
      settings_["recordingNoticeShown"] = true;
      settings_["lastRecordingNoticeTarget"] = p.value("target", "本人");
      saveSettings();
    }
    persist();
    store_.audit("notice." + kind, {{"seq", enc_["seq"]}, {"target", p.value("target", "本人")}});
    return {{"ok", true}};
  }
  if (m == "asr.load") {
    json cfg = p;
    later.push_back([this, cfg] {
      std::string err, derr;
      json acfg = cfg;
      acfg.erase("speakerModel");  // 识别本身只转录；分角色由 DA-30 的分离模块做
      bool ok = asr_.load(acfg, &err);
      bool dok = !cfg.value("segmentationModel", "").empty() && diar_.load(cfg, &derr);
      std::lock_guard<std::recursive_mutex> g(mu_);
      if (!ok) toast("语音识别未就绪：" + err);
      if (ok && !dok && !cfg.value("segmentationModel", "").empty()) toast("说话人分离未就绪：" + derr);
      emitSnapshot();
    });
    return {{"ok", true}};
  }
  if (m == "asr.status") return {{"ok", true}, {"data", asr_.status()}};
  if (m == "diarize.run") {  // 立刻跑一次分离（评估工具用；平时由后台按 DA-30 的节奏自动跑）
    later.push_back([this] { runDiarization(true); });
    return {{"ok", true}};
  }
  if (m == "transcript.rows") return {{"ok", true}, {"rows", buildRows(p.value("withSpeakers", true))}};
  if (m == "debug.pass") {
    // DA-44、AR-69：1 只入库第一遍草稿；2 按第二遍定稿入库，才允许关键词气泡
    std::string text = p.value("text", "");
    if (utf8_length(text) == 0) return {{"ok", false}, {"error", "没有文字"}};
    int64_t t = now_ms();
    bool second = p.value("pass", 2) >= 2;
    std::string uid = addUtterance(text, t - 2000, t, p.value("speaker", 1), p.value("conf", 0.9), "speech", false, false);
    SpanState sp;
    sp.uid = uid;
    sp.enc = enc_["id"];
    sp.pcmStart = t - 2000;
    sp.pcmEnd = t;
    sp.stage = second ? "review" : "draft";
    sp.told = false;
    if (!enc_.contains("spans") || !enc_["spans"].is_object()) enc_["spans"] = json::object();
    enc_["spans"][uid] = {{"stage", sp.stage}, {"version", sp.version}, {"pcmStart", sp.pcmStart}, {"pcmEnd", sp.pcmEnd}};
    spans_.push_back(sp);
    if (second) {
      seedLiteral(uid, text);
      spans_.back().told = true;
      toAgent({{"type", "utterance"}, {"id", uid}, {"count", utts_.size()}});
    }
    persist();
    emitSnapshot();
    return {{"ok", true}, {"id", uid}, {"stage", sp.stage}};
  }
  if (m == "debug.feedback") {
    json lines = json::array();
    for (auto& u : utts_) {
      if (u.value("kind", "") != "speech") continue;
      std::string id = u["id"];
      std::string text = u.contains("revised") ? u["revised"].get<std::string>()
                         : (enc_.contains("cloudText") && enc_["cloudText"].contains(id)) ? enc_["cloudText"][id].get<std::string>() : u.value("text", "");
      std::string stage = enc_.contains("spans") && enc_["spans"].contains(id) ? enc_["spans"][id].value("stage", "") : "";
      lines.push_back({{"id", id}, {"text", text}, {"stage", stage}});
      auto span = std::find_if(spans_.begin(), spans_.end(), [&](const SpanState& s) { return s.uid == id && s.groupReview; });
      if (span != spans_.end()) {
        lines.back()["draftText"] = span->draftText;
        lines.back()["draftSource"] = span->externalDraft ? "stt" : "local";
      }
    }
    json bubbles = json::array();
    for (auto& b : enc_["bubbles"])
      bubbles.push_back({{"id", b.value("id", "")}, {"text", b.value("text", "")}, {"kind", b.value("kind", "")},
                         {"status", b.value("status", "")}, {"green", b.value("green", 0)}, {"source", b.value("source", "")}});
    json conflicts = json::array();
    for (auto& c : enc_["conflicts"])
      conflicts.push_back({{"id", c.value("id", "")}, {"a", c.value("a", "")}, {"b", c.value("b", "")}, {"status", c.value("status", "")}, {"level", c.value("level", 0)}});
    json suspects = json::array();
    for (auto& b : enc_["bubbles"]) if (b.value("kind", "") == "suspect" && b.value("status", "") != "rejected")
      suspects.push_back({{"id", b.value("id", "")}, {"disease", b.value("disease", "")}, {"status", b.value("status", "")}, {"level", b.value("level", 0)}});
    return {{"ok", true}, {"seq", enc_.value("seq", 0)}, {"ai", settings_.value("aiEnabled", false)},
            {"lines", lines}, {"bubbles", bubbles}, {"conflicts", conflicts}, {"suspects", suspects}};
  }
  if (m == "debug.inject") {
    // 开发者选项：没有麦克风或模型时注入一句转录，便于演示和测试
    int64_t t = now_ms();
    addUtterance(p.value("text", ""), t - 2000, t, p.value("speaker", 1), p.value("conf", 0.9), "speech");
    return {{"ok", true}, {"id", utts_.back()["id"]}};
  }
  if (m == "debug.stress") {
    // AR-67：造一段约 60 分钟的转录，用来看快照变大后卡不卡。不写病人信息。
    int n = std::max(1, std::min(400, p.value("n", 200)));
    int64_t t = now_ms() - (int64_t)n * 18000;
    for (int i = 0; i < n; i++) {
      addUtterance("压力句" + std::to_string(i), t, t + 1500, (i % 2) + 1, 0.9, "speech");
      t += 18000;
    }
    return {{"ok", true}, {"n", n}};
  }
  if (m == "debug.stats") {
    auto pct = [](std::vector<int> v, double p) {
      if (v.empty()) return 0;
      std::sort(v.begin(), v.end());
      size_t i = std::min(v.size() - 1, (size_t)std::llround(p * (double)(v.size() - 1)));
      return v[i];
    };
    json rows = json::array();
    std::lock_guard<std::mutex> pg(perfMu_);
    for (auto& [name, v] : cmdMs_) {
      rows.push_back({{"method", name}, {"n", (int)v.size()}, {"p50", pct(v, 0.50)}, {"p95", pct(v, 0.95)}, {"max", pct(v, 1)}});
    }
    json asr = asr_.status();
    return {{"ok", true}, {"commands", rows}, {"backlogMs", asr.value("backlogMs", 0)}};
  }
  if (m == "audio.clip") {
    std::string id = p.value("utteranceId", "");
    for (auto& u : utts_) {
      if (u["id"] != id) continue;
      std::vector<int16_t> pcm;
      int rate;
      int64_t from = p.value("from", u.value("start", (int64_t)0)), to = p.value("to", u.value("end", (int64_t)0)) + 200;
      if (!ev_.clip(from, to, pcm, rate)) return {{"ok", false}, {"error", "这一句没有录音"}};
      auto wav = make_wav(pcm.data(), pcm.size(), rate);
      std::string path = join_path(cfg_.value("cacheDir", join_path(cfg_.value("dataDir", "."), "cache")), "clip-" + id + ".wav");
      write_file(path, wav.data(), wav.size());
      return {{"ok", true}, {"path", path}, {"ms", pcm.size() * 1000 / rate}};
    }
    return {{"ok", false}, {"error", "找不到这一句"}};
  }
  if (m == "mark.add") {
    // UI-63：标记此刻
    int64_t t = recording_ && audioClock_ ? audioClock_ : now_ms();
    json mk = {{"id", new_id("m")}, {"at", t}, {"note", p.value("note", "")}};
    enc_["marks"].push_back(mk);
    json u = {{"id", mk["id"]}, {"encounter", enc_["id"]}, {"start", t}, {"end", t}, {"speaker", 0}, {"text", "标记此刻"}, {"conf", 1.0}, {"kind", "mark"}};
    store_.insertUtterance(u);
    utts_.push_back(u);
    persist();
    store_.audit("mark.add", {{"seq", enc_["seq"]}});
    return {{"ok", true}, {"id", mk["id"]}};
  }
  if (m == "mark.note") {
    for (auto& mk : enc_["marks"]) if (mk["id"] == p.value("id", "")) mk["note"] = p.value("note", "");
    persist();
    return {{"ok", true}};
  }

  // ---- 病患
  if (m == "encounter.new") {
    bool save = p.value("save", true);
    closeEncounter(save, later);
    startEncounter(now_ms());
    lastSplit_ = nullptr;
    toAgent({{"type", "reset"}});
    return {{"ok", true}, {"seq", enc_["seq"]}};
  }
  if (m == "encounter.list") {
    json all = store_.listEncounters("archived", p.value("limit", 200));
    std::string q = p.value("q", "");
    if (q.empty()) return {{"ok", true}, {"items", all}};
    json f = json::array();
    for (auto& e : all) if (dumps(e["brief"]).find(q) != std::string::npos) f.push_back(e);
    return {{"ok", true}, {"items", f}};
  }
  if (m == "encounter.view") {
    json e;
    if (!store_.loadEncounter(p.value("id", ""), e)) return {{"ok", false}, {"error", "不存在"}};
    json us = store_.utterancesOf(e["id"]);
    const json& tpl = tpls_.get(e["emr"].value("template", "emergency-default"));
    return {{"ok", true}, {"encounter", {{"id", e["id"]}, {"seq", e["seq"]}, {"startedAt", e["startedAt"]}, {"endedAt", e["endedAt"]},
                                         {"brief", e["brief"]}, {"manifest", e.value("manifest", json::object())}}},
            {"utterances", us}, {"emr", emr::sectionsView(e["emr"], tpl)}};
  }
  if (m == "encounter.resume") { resumeEncounter(p.value("id", ""), later); return {{"ok", true}}; }
  if (m == "link.add") {
    std::string id = p.value("id", "");
    if (id == enc_["id"]) return {{"ok", false}, {"error", "不能关联自己"}};
    for (auto& l : enc_["links"]) if (l == id) return {{"ok", true}};
    enc_["links"].push_back(id);
    persist();
    store_.audit("link.add", {{"seq", enc_["seq"]}});
    toAgent({{"type", "regrade"}});
    return {{"ok", true}};
  }
  if (m == "link.remove") {
    json l = json::array();
    for (auto& x : enc_["links"]) if (x != p.value("id", "")) l.push_back(x);
    enc_["links"] = l;
    persist();
    return {{"ok", true}};
  }

  // ---- 转录
  if (m == "utterance.revise") {
    std::string id = p.value("id", ""), text = p.value("text", "");
    for (auto& u : utts_) if (u["id"] == id) { u["revised"] = text; store_.insertRevision(id, text, "doctor"); }
    persist();
    return {{"ok", true}};
  }
  if (m == "role.rename") {
    // UI-19：改名对该角色全部条目生效；医生改的优先于 AI（DA-17 第 3 点）
    enc_["roles"][std::to_string(p.value("speaker", 0))] = {{"label", p.value("label", "")}, {"source", "doctor"}};
    persist();
    return {{"ok", true}};
  }
  if (m == "utterance.setSpeaker") {
    int local = p.value("speaker", 1);
    int cluster = -1;
    for (auto& [k, v] : enc_["speakers"].items()) if (v.get<int>() == local) cluster = std::stoi(k);
    if (cluster < 0) { cluster = 1000 + local; enc_["speakers"][std::to_string(cluster)] = local; }
    for (auto& u : utts_) if (u["id"] == p.value("id", "")) {
      u["speaker"] = cluster;
      u["speakerLocked"] = true;
      store_.setUtteranceSpeaker(u["id"], cluster);
      if (enc_.contains("parts")) enc_["parts"].erase(u["id"].get<std::string>());
    }
    persist();
    return {{"ok", true}};
  }
  if (m == "utterance.toEmr") {
    // EM-25：长按选句插入病历（本地操作）
    std::string sec = p.value("section", "presentIllness");
    std::string text = p.value("text", "");
    if (text.empty()) for (auto& u : utts_) if (u["id"] == p.value("id", "")) text = u.contains("revised") ? u["revised"] : u["text"];
    emr::append(enc_["emr"], sec, text, "doctor");
    persist();
    return {{"ok", true}};
  }

  // ---- 气泡
  if (m == "bubble.accept") {
    std::string err;
    if (!acceptBubble(p.value("id", ""), &err)) return {{"ok", false}, {"error", err}};
    persist();
    return {{"ok", true}};
  }
  if (m == "bubble.reject") {
    json& b = bubble(p.value("id", ""));
    b["status"] = "rejected";
    // EM-24：拒绝作为学习信号，只记关键词本身
    if (b.value("source", "") == "ai" && b.value("kind", "") == "keyword") {
      json rj = json::parse(store_.kvGet("rejectedKeywords", "[]"), nullptr, false);
      if (!rj.is_array()) rj = json::array();
      rj.push_back(b["text"]);
      if (rj.size() > 500) rj.erase(rj.begin());
      store_.kvSet("rejectedKeywords", dumps(rj));
    }
    persist();
    toAgent({{"type", "bubble"}, {"action", "reject"}, {"id", b["id"]}});
    return {{"ok", true}};
  }
  if (m == "bubble.restore") {
    json& b = bubble(p.value("id", ""));
    b["status"] = "pending";
    persist();
    toAgent({{"type", "bubble"}, {"action", "restore"}, {"id", b["id"]}});
    return {{"ok", true}};
  }
  if (m == "bubble.move") {
    json& b = bubble(p.value("id", ""));
    std::string sec = p.value("section", "presentIllness");
    if (kSections.count(sec)) b["section"] = sec;
    persist();
    return {{"ok", true}};
  }
  if (m == "bubble.followups") {
    // UI-41：点橘色气泡只弹追问方向、不加入病历（OQ-31）
    std::string id = p.value("id", "");
    bubble(id);
    if (!aiActive()) return {{"ok", false}, {"error", "AI 不可用时不生成追问方向"}};
    if (!enc_["followups"].contains(id) || p.value("refresh", false)) toAgent({{"type", "followup"}, {"bubbleId", id}});
    return {{"ok", true}, {"cached", enc_["followups"].contains(id)}};
  }
  if (m == "conflict.asked") {
    // CG-39：标“已问”后相关气泡回到无色，等 AI 按回答重新评级
    std::string cid = p.value("id", "");
    for (auto& c : enc_["conflicts"]) if (c["id"] == cid) {
      c["status"] = "asked";
      for (const char* side : {"a", "b"}) if (json* b = findBubble(c[side])) (*b)["reappeared"] = true;
    }
    persist();
    toAgent({{"type", "bubble"}, {"action", "asked"}, {"id", cid}});
    return {{"ok", true}};
  }

  // ---- 底栏输入（UI-82）
  if (m == "input.submit") {
    std::string text = p.value("text", "");
    if (text.empty()) return {{"ok", false}, {"error", "空内容"}};
    std::string focus = p.value("focusSection", "");
    bool keyed = !withTrial(settings_.value("api", json::object())).value("apiKey", "").empty();
    if (!aiActive() || !keyed) {
      // 基础模式或没配密钥：不写气泡、不改病历、不弹提示
      std::string as = (settings_.value("aiEnabled", false) && !gw_.degraded() && !keyed) ? "no_api" : "ai_off";
      return {{"ok", false}, {"as", as}};
    }
    bool isCmd = !text.empty() && text[0] == '/';
    std::string body = isCmd ? text.substr(1) : text;
    if (body.empty()) return {{"ok", false}, {"error", "空内容"}};
    json event = beginWriting("instruction");
    enc_["instructionLog"].push_back({{"text", text}, {"at", now_ms()}, {"status", "pending"}, {"writeId", event["writeId"]}});
    persist();
    event.update(json{{"type", "instruction"},
             {"text", body},
             {"forced", isCmd},
             {"singleWord", isSingleWord(body)},
             {"focusSection", focus}});
    toAgent(event);
    return {{"ok", true}, {"as", "pending"}, {"singleWord", isSingleWord(body)}};
  }

  // ---- 长按语音输入（UI-83）：和打字一样，只在 AI 赋能且已配密钥时可用
  if (m == "voice.begin") {
    bool keyed = !withTrial(settings_.value("api", json::object())).value("apiKey", "").empty();
    if (!aiActive() || !keyed) return {{"ok", false}, {"as", (settings_.value("aiEnabled", false) && !keyed) ? "no_api" : "ai_off"}};
    if (!asr_.ready()) return {{"ok", false}, {"error", "语音识别未就绪（⋯ → 本地缓存 下载识别模型）"}};
    voiceOn_ = true;
    voiceFrom_ = recording_ ? audioClock_ : 0;
    voiceBuf_.clear();
    return {{"ok", true}, {"needCapture", !recording_}};
  }
  if (m == "voice.end") {
    if (!voiceOn_) return {{"ok", true}, {"as", "idle"}};
    voiceOn_ = false;
    if (recording_) {
      voiceSpans_.push_back({voiceFrom_, audioClock_ + 300});
      enc_["voiceSpans"].push_back({{"from", voiceFrom_}, {"to", audioClock_ + 300}});  // 时间线上标“医生指令”
      persist();
    }
    std::vector<int16_t> pcm;
    pcm.swap(voiceBuf_);
    if (p.value("cancel", false)) return {{"ok", true}, {"as", "cancelled"}};
    if (pcm.size() < 16000 * 3 / 10) return {{"ok", false}, {"error", "说话时间太短"}};
    if (voiceTh_.joinable()) voiceTh_.join();
    voiceTh_ = std::thread([this, pcm = std::move(pcm)] {
      std::string t = asr_.recognize(pcm, 8000);
      while (!t.empty() && (t.back() == ' ' || t.back() == '\n')) t.pop_back();
      while (!t.empty() && t.front() == ' ') t.erase(t.begin());
      if (t.empty()) {
        std::lock_guard<std::recursive_mutex> g(mu_);
        toast("没听清，请按住再说一次");
        return;
      }
      call("input.submit", {{"text", t}, {"voice", true}});
    });
    return {{"ok", true}, {"as", "recognizing"}};
  }

  // ---- 检验指标参考区间（CG-51），两种模式都能查
  if (m == "ref.lookup")
    return calc::refLookup(p.value("item", ""), p.value("value", 0.0), p.value("sex", ""), p.value("age", 0));

  // ---- 病历工作台
  if (m == "emr.open") {
    if (aiActive()) {
      json event = beginWriting("emr");
      event["type"] = "emr";
      toAgent(event);
    }
    return {{"ok", true}};
  }
  if (m == "emr.setSection") {
    std::string key = p.value("key", "");
    json& s = enc_["emr"]["sections"][key];
    if (s.value("locked", false)) return {{"ok", false}, {"error", "该段已锁定，先解锁再改"}};
    emr::setText(enc_["emr"], key, p.value("text", ""), "doctor");
    persist();
    return {{"ok", true}};
  }
  if (m == "emr.confirm") {
    // EM-9：确认即锁定并留版本
    std::vector<std::string> keys;
    if (p.value("all", false)) for (auto& [k, v] : enc_["emr"]["sections"].items()) keys.push_back(k);
    else keys.push_back(p.value("key", ""));
    for (auto& k : keys) {
      json& s = enc_["emr"]["sections"][k];
      if (s.value("text", "").empty()) continue;
      s["confirmed"] = true;
      s["locked"] = true;
    }
    emr::snapshotVersion(enc_["emr"], "doctor");
    persist();
    return {{"ok", true}};
  }
  if (m == "emr.unlock") {
    json& s = enc_["emr"]["sections"][p.value("key", "")];
    s["locked"] = false;
    s["confirmed"] = false;
    persist();
    return {{"ok", true}};
  }
  if (m == "emr.acceptAi" || m == "emr.dismissAi") {
    json& s = enc_["emr"]["sections"][p.value("key", "")];
    if (m == "emr.acceptAi" && s.contains("aiPending")) {
      s["text"] = s["aiPending"];
      s["source"] = "mixed";
      s["confirmed"] = false;
    }
    s.erase("aiPending");
    persist();
    return {{"ok", true}};
  }
  if (m == "emr.setTemplate") {
    std::string id = p.value("id", "emergency-default");
    enc_["emr"]["template"] = tpls_.get(id).value("id", id);
    emr::ensureSections(enc_["emr"], tpls_.get(id));
    settings_["template"] = enc_["emr"]["template"];
    saveSettings();
    persist();
    return {{"ok", true}};
  }
  if (m == "emr.check") return {{"ok", true}, {"issues", emr::check(enc_["emr"], tpls_.get(enc_["emr"].value("template", "")))}};
  if (m == "emr.versions") return {{"ok", true}, {"versions", enc_["emr"].value("versions", json::array())}};
  if (m == "templates.list") return {{"ok", true}, {"items", tpls_.list()}};

  // ---- 输出到电脑：复制页（CB-20）
  if (m == "output.copyPage") {
    const json& tpl = tpls_.get(enc_["emr"].value("template", ""));
    std::vector<std::string> keys;
    json unconfirmed = json::array();
    for (auto& k : p.value("keys", json::array())) {
      std::string key = k;
      json& s = enc_["emr"]["sections"][key];
      if (!s.value("confirmed", false)) { unconfirmed.push_back(key); continue; }  // EM-9、RQ-14
      keys.push_back(key);
    }
    if (!unconfirmed.empty()) return {{"ok", false}, {"error", "有未审核的段落，审核（确认）后才能输出"}, {"unconfirmed", unconfirmed}};
    if (keys.empty()) return {{"ok", false}, {"error", "没有可输出的段落"}};
    int64_t t = now_ms();
    std::string base = "病历-" + std::to_string(enc_["seq"].get<int>()) + "-" + format_time(t, "%Y%m%d-%H%M%S");
    store_.audit("output.copyPage", {{"seq", enc_["seq"]}, {"sections", keys.size()}});
    enc_["outputAt"] = t;
    persist();
    return {{"ok", true}, {"fileBase", base}, {"html", emr::copyPage(enc_["emr"], tpl, keys, enc_["seq"], t)},
            {"text", emr::plainText(enc_["emr"], tpl, keys)}};
  }

  // ---- 工具栏：计算器、诊断编码、常用短语
  if (m == "calc.list") return {{"ok", true}, {"items", calc::list()}};
  if (m == "calc.compute") return calc::compute(p.value("id", ""), p.value("inputs", json::object()));
  if (m == "icd.search") {
    std::string q = p.value("q", "");
    json out = json::array();
    if (icd_.is_object())
      for (auto& it : icd_["items"])
        if (q.empty() || it.value("name", "").find(q) != std::string::npos || it.value("code", "").find(q) != std::string::npos) {
          out.push_back(it);
          if (out.size() >= 50) break;
        }
    return {{"ok", true}, {"items", out}};
  }
  if (m == "phrases.list" || m == "phrases.add" || m == "phrases.remove") {
    json ph = json::parse(store_.kvGet("phrases", ""), nullptr, false);
    if (!ph.is_array()) ph = (phrasesDefault_.is_object() ? phrasesDefault_.value("items", json::array()) : json::array());
    std::string t = p.value("text", "");
    if (m == "phrases.add" && !t.empty()) ph.push_back(t);
    if (m == "phrases.remove") { json n = json::array(); for (auto& x : ph) if (x != t) n.push_back(x); ph = n; }
    if (m != "phrases.list") store_.kvSet("phrases", dumps(ph));
    return {{"ok", true}, {"items", ph}};
  }

  // ---- 图片（UI-64、PI-24、PI-25）
  if (m == "image.add") {
    int64_t t = now_ms();
    json im = {{"id", new_id("i")}, {"path", p.value("path", "")}, {"at", t}, {"source", p.value("source", "camera")},
               {"ocr", ""}, {"ai", ""}};
    enc_["images"].push_back(im);
    json u = {{"id", im["id"]}, {"encounter", enc_["id"]}, {"start", t}, {"end", t}, {"speaker", 0}, {"text", "[图片]"}, {"conf", 1.0}, {"kind", "image"}};
    store_.insertUtterance(u);
    utts_.push_back(u);
    persist();
    store_.audit("image.add", {{"seq", enc_["seq"]}, {"source", im["source"]}});
    return {{"ok", true}, {"id", im["id"]}};
  }
  if (m == "image.ocr") {
    std::string id = p.value("id", "");
    for (auto& im : enc_["images"]) if (im["id"] == id) {
      if (!cb_.ocr) return {{"ok", false}, {"error", "本机没有离线文字识别能力"}};
      int64_t rid = nextOcr_++;
      ocrPending_[rid] = id;
      im["ocrStatus"] = "running";
      std::string path = im["path"];
      later.push_back([this, rid, path] { if (cb_.ocr) cb_.ocr(cb_.user, rid, path.c_str()); });
      return {{"ok", true}};
    }
    return {{"ok", false}, {"error", "图片不存在"}};
  }
  if (m == "image.vision") {
    if (!aiActive()) return {{"ok", false}, {"error", "AI 识图只在 AI 赋能模式可用"}};
    if (!settings_.value("visionWarned", false)) return {{"ok", false}, {"error", "need_warning"}};  // UI-72
    if (gw_.visionSource()["source"] == "none") return {{"ok", false}, {"error", "model_no_vision"}};  // UI-73
    std::string id = p.value("id", "");
    for (auto& im : enc_["images"]) if (im["id"] == id) im["aiStatus"] = "running";
    toAgent({{"type", "vision"}, {"imageId", id}, {"source", gw_.visionSource()["source"]}});
    store_.audit("image.vision", {{"seq", enc_["seq"]}});
    return {{"ok", true}};
  }
  if (m == "image.visionAck") {
    settings_["visionWarned"] = true;
    saveSettings();
    store_.audit("vision.warningAck", json::object());
    return {{"ok", true}};
  }

  // ---- 分病患（PS）
  if (m == "split.accept") {
    if (splitSuggestion_.is_null()) return {{"ok", false}, {"error", "没有切分建议"}};
    std::string at = splitSuggestion_.value("atUtteranceId", "");
    std::string target = splitSuggestion_.value("decision", "") == "back" ? splitSuggestion_.value("targetEncounterId", "") : "";
    for (size_t i = 0; i < utts_.size(); i++) if (utts_[i]["id"] == at) return applySplit(i, target, false);
    splitSuggestion_ = nullptr;
    return {{"ok", false}, {"error", "分割点已不存在"}};
  }
  if (m == "split.dismiss") { splitSuggestion_ = nullptr; return {{"ok", true}}; }
  if (m == "split.undo") return undoSplit();
  if (m == "split.at" || m == "split.assignTo") {
    std::string at = p.value("utteranceId", "");
    for (size_t i = 0; i < utts_.size(); i++)
      if (utts_[i]["id"] == at) return applySplit(i, m == "split.assignTo" ? p.value("encounterId", "") : "", false);
    return {{"ok", false}, {"error", "找不到这一句"}};
  }

  // ---- 危险信号、文书
  if (m == "redflag.ack") {
    size_t i = p.value("index", 0);
    if (i < enc_["redFlags"].size()) enc_["redFlags"][i]["ack"] = true;
    persist();
    return {{"ok", true}};
  }
  if (m == "doc.draft") {
    std::string kind = p.value("kind", "summary");
    if (!aiActive()) {
      // UI-69：基础模式给空白模板
      static const std::map<std::string, std::pair<std::string, std::string>> blank = {
          {"notice", {"告知记录", "告知时间：\n告知对象：\n告知内容：\n对方表示：\n"}},
          {"handover", {"交接摘要", "病情要点：\n已做处理：\n待办：\n"}},
          {"shift", {"交班汇总", "病患 / 主诉 / 初步诊断 / 待办 / 是否已输出\n"}},
          {"summary", {"接诊要点", "主诉：\n关键阳性：\n关键阴性：\n已做处理：\n待办：\n"}}};
      auto it = blank.count(kind) ? blank.at(kind) : blank.at("summary");
      enc_["documents"][kind] = {{"title", it.first}, {"text", it.second}, {"source", "template"}, {"at", now_ms()}};
      persist();
      return {{"ok", true}};
    }
    enc_["documents"][kind] = {{"title", "起草中……"}, {"text", ""}, {"source", "ai"}, {"status", "running"}, {"at", now_ms()}};
    persist();
    json extra = json::object();
    if (kind == "shift") extra = store_.listEncounters("archived", 40);
    json event = beginWriting("doc:" + kind);
    event.update(json{{"type", "document"}, {"kind", kind}, {"encounters", extra}});
    toAgent(event);
    return {{"ok", true}};
  }

  // ---- 快捷搜索（QS-19、QS-22）
  if (m == "search.build") {
    std::string q = p.value("q", "");
    auto enc = [](const std::string& s) {
      std::string o;
      static const char* hx = "0123456789ABCDEF";
      for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else { o += '%'; o += hx[c >> 4]; o += hx[c & 15]; }
      }
      return o;
    };
    auto fill = [&](std::string u) { size_t k = u.find("{q}"); if (k != std::string::npos) u.replace(k, 3, enc(q)); return u; };
    std::string engine = settings_.value("searchEngine", "bing");
    std::string engineUrl;
    for (auto& e : searchSources_.value("engines", json::array())) if (e.value("id", "") == engine) engineUrl = fill(e.value("url", ""));
    if (engineUrl.empty()) engineUrl = "https://cn.bing.com/search?q=" + enc(q);
    json pinned = json::array();
    for (auto& s : searchSources_.value("pinned", json::array()))
      pinned.push_back({{"tier", s.value("tier", 2)}, {"name", s.value("name", "")}, {"url", fill(s.value("url", ""))}});
    // QS-12：搜索记录只存本机
    json h = json::parse(store_.kvGet("searchHistory", "[]"), nullptr, false);
    if (!h.is_array()) h = json::array();
    h.push_back({{"q", q}, {"at", now_ms()}});
    if (h.size() > 100) h.erase(h.begin());
    store_.kvSet("searchHistory", dumps(h));
    return {{"ok", true}, {"engineUrl", engineUrl}, {"pinned", pinned}, {"engines", searchSources_.value("engines", json::array())}};
  }
  if (m == "search.history") return {{"ok", true}, {"items", json::parse(store_.kvGet("searchHistory", "[]"), nullptr, false)}};
  if (m == "search.clearHistory") { store_.kvSet("searchHistory", "[]"); return {{"ok", true}}; }

  // ---- 本地缓存、证据、记忆、审计
  if (m == "cache.stats") {
    std::string data = cfg_.value("dataDir", ".");
    return {{"ok", true}, {"recordingsBytes", store_.audioBytes()}, {"imagesBytes", dir_size(join_path(data, "images"))},
            {"modelsBytes", dir_size(join_path(data, "models"))}, {"cacheBytes", dir_size(cfg_.value("cacheDir", join_path(data, "cache")))},
            {"note", "录音原件默认永久保留，不在一键清理范围内（RE-16）"}};
  }
  if (m == "cache.clear") {
    std::string kind = p.value("kind", "cache");
    if (kind == "cache") {
      std::string dir = cfg_.value("cacheDir", join_path(cfg_.value("dataDir", "."), "cache"));
      std::error_code ec;
      for (auto& e : std::filesystem::directory_iterator(std::filesystem::u8path(dir), ec)) std::filesystem::remove_all(e.path(), ec);
    } else if (kind == "searchHistory") {
      store_.kvSet("searchHistory", "[]");
    } else if (kind == "models") {
      later.push_back([this] { asr_.unload(); });
      std::error_code ec;
      std::filesystem::remove_all(std::filesystem::u8path(join_path(cfg_.value("dataDir", "."), "models")), ec);
    } else {
      return {{"ok", false}, {"error", "不支持清理该类别"}};
    }
    store_.audit("cache.clear", {{"kind", kind}});
    return {{"ok", true}};
  }
  if (m == "evidence.import") return importArchive(p.value("dir", ""));
  if (m == "evidence.archive") return {{"ok", true}, {"data", store_.archiveSummary()}};
  if (m == "evidence.verify") {
    ev_.seal();
    json r = ev_.verify();
    store_.audit("evidence.verify", {{"ok", r["ok"]}, {"segments", r["segments"]}});
    return {{"ok", true}, {"data", r}};
  }
  if (m == "evidence.manifest") {
    json e;
    std::string id = p.value("encounterId", enc_["id"].get<std::string>());
    if (id == enc_["id"]) e = enc_;
    else if (!store_.loadEncounter(id, e)) return {{"ok", false}, {"error", "不存在"}};
    return {{"ok", true}, {"data", ev_.manifest(e["ranges"])}};
  }
  if (m == "memory.get") {
    return {{"ok", true}, {"text", store_.kvGet("memoryFile", "")}, {"versions", json::parse(store_.kvGet("memoryVersions", "[]"), nullptr, false)}};
  }
  if (m == "memory.set" || m == "memory.rollback") {
    // MB-23：医生可查看、修改、回滚
    std::string text = p.value("text", "");
    if (m == "memory.rollback") {
      json v = json::parse(store_.kvGet("memoryVersions", "[]"), nullptr, false);
      size_t i = p.value("index", 0);
      if (!v.is_array() || i >= v.size()) return {{"ok", false}, {"error", "版本不存在"}};
      text = v[i].value("text", "");
    }
    if (contains_pii(text)) return {{"ok", false}, {"error", "内容里像是有姓名、证件号或电话，记忆文件不能保存患者信息"}};
    json v = json::parse(store_.kvGet("memoryVersions", "[]"), nullptr, false);
    if (!v.is_array()) v = json::array();
    v.push_back({{"at", now_ms()}, {"by", "doctor"}, {"text", store_.kvGet("memoryFile", "")}});
    if (v.size() > 30) v.erase(v.begin());
    store_.kvSet("memoryVersions", dumps(v));
    store_.kvSet("memoryFile", text);
    store_.audit("memory.edit", json::object());
    return {{"ok", true}};
  }
  if (m == "audit.tail") return {{"ok", true}, {"items", store_.auditTail(p.value("n", 100))}};
  if (m == "agent.stats") return {{"ok", true}, {"agent", agent_.stats()}, {"gateway", gw_.stats()}, {"traces", traces_}};
  return {{"ok", false}, {"error", "未知命令：" + m}};
}

// ---------------------------------------------------------------- agent → 主干（AG-5：只读 + 提议）
json Engine::contextForAgent(const json& p) {
  json lines = json::array();
  for (auto& u : utts_) {
    std::string kind = u.value("kind", "speech");
    if (kind == "mark") continue;
    std::string cuid = u["id"];
    if (kind == "speech" && enc_.contains("spans") && enc_["spans"].contains(cuid) && !u.contains("revised")) {
      std::string stage = enc_["spans"][cuid].value("stage", "");
      if (stage != "review") continue;  // DA-44：分析只看第二遍定稿
    }
    json l = {{"id", u["id"]}, {"text", u.contains("revised") ? u["revised"]
                                       : (enc_.contains("cloudText") && enc_["cloudText"].contains(cuid)) ? enc_["cloudText"][cuid] : u["text"]}};
    if (kind == "speech") {
      l["speaker"] = enc_["speakers"].value(std::to_string(u.value("speaker", 0)), 0);
      l["role"] = roleLabel(u);
      // DiarizationLM 式表示：<说话人编号>文字，一句里有两个人时分段标出
      std::string tagged;
      std::string uidk = u["id"];
      if (enc_.contains("parts") && enc_["parts"].contains(uidk)) {
        for (auto& pt : enc_["parts"][uidk])
          tagged += "<" + std::to_string(enc_["speakers"].value(std::to_string(pt.value("speaker", 0)), 0)) + ">" + pt.value("text", "");
      } else {
        tagged = "<" + std::to_string(l["speaker"].get<int>()) + ">" + l["text"].get<std::string>();
      }
      l["tagged"] = tagged;
      if (u.value("conf", 1.0) < 0.35) l["lowConfidence"] = true;
      if (u.contains("revised")) l["revisedByDoctor"] = true;
    } else {
      l["role"] = "图片";
    }
    lines.push_back(l);
  }
  json bubbles = json::array();
  for (auto& b : enc_["bubbles"])
    bubbles.push_back({{"id", b["id"]}, {"text", b["text"]}, {"kind", b["kind"]}, {"status", b["status"]}, {"section", b.value("section", "")},
                       {"green", b.value("green", 0)}, {"source", b.value("source", "")}});
  json conflicts = json::array();
  for (auto& c : enc_["conflicts"]) conflicts.push_back(c);
  json sections = json::object();
  for (auto& [k, v] : enc_["emr"]["sections"].items())
    sections[k] = {{"text", v.value("text", "")}, {"source", v.value("source", "none")}, {"locked", v.value("locked", false)}};
  json linked = json::array();
  for (auto& l : enc_["links"]) {
    json e;
    if (!store_.loadEncounter(l, e)) continue;
    json s = json::object();
    for (auto& [k, v] : e["emr"]["sections"].items()) if (!v.value("text", "").empty()) s[k] = v["text"];
    linked.push_back({{"seq", e["seq"]}, {"date", format_time(e.value("startedAt", (int64_t)0), "%Y-%m-%d")}, {"emr", s}});
  }
  json recent = json::array();
  if (p.value("withRecent", false))
    for (auto& e : store_.listEncounters("archived", 8)) recent.push_back({{"id", e["id"]}, {"seq", e["seq"]}, {"brief", e["brief"]}});
  json instr = json::array();
  for (auto& i : enc_["instructionLog"]) instr.push_back(i.value("text", ""));
  return {{"ok", true}, {"encounterId", enc_["id"]}, {"seq", enc_["seq"]}, {"lines", lines}, {"bubbles", bubbles},
          {"conflicts", conflicts}, {"emr", sections}, {"linked", linked}, {"recentEncounters", recent},
          {"doctorInputs", instr}, {"memory", store_.kvGet("memoryFile", "")}, {"redFlags", enc_["redFlags"]},
          {"followups", enc_["followups"]}, {"coloringActive", keywordCount() > 3}};
}

json Engine::agentCall(const std::string& m, const json& p) {
  Deferred later;
  json r;
  {
    std::lock_guard<std::recursive_mutex> g(mu_);
    if (m == "context") return contextForAgent(p);
    if (m == "trace") {
      traces_.push_back({{"at", now_ms()}, {"skill", p.value("skill", "")}, {"ms", p.value("ms", 0)}, {"ok", p.value("ok", false)},
                         {"error", p.value("error", "")}});
      if (traces_.size() > 200) traces_.erase(traces_.begin());
      return {{"ok", true}};
    }
    if (m == "status") {
      busy_ = p.value("busy", json::object());
      emitSnapshot();
      return {{"ok", true}};
    }
    if (m == "vision.routes") return {{"ok", true}, {"routes", gw_.visionRoutes()}};
    // AG-50：AI 调用计算工具。算数只在这里做，模型只填各项取值
    if (m == "calc.list") return {{"ok", true}, {"items", calc::list()}};
    if (m == "calc.compute") return calc::compute(p.value("id", ""), p.value("inputs", json::object()));
    if (m == "ref.lookup") return calc::refLookup(p.value("item", ""), p.value("value", 0.0), p.value("sex", ""), p.value("age", 0));
    if (m == "image.data") {
      for (auto& im : enc_["images"]) if (im["id"] == p.value("id", "")) {
        std::vector<uint8_t> d;
        if (!read_file(im["path"], d)) return {{"ok", false}, {"error", "读不到图片"}};
        std::string path = im["path"];
        std::string mime = (path.size() > 4 && path.substr(path.size() - 4) == ".png") ? "image/png" : "image/jpeg";
        return {{"ok", true}, {"dataUrl", "data:" + mime + ";base64," + base64_encode(d)}};
      }
      return {{"ok", false}, {"error", "图片不存在"}};
    }
    // 以下都是“提议”：先核对病患，防止切分后串病人（PS-7）
    if (m.rfind("propose.", 0) == 0 && p.value("encounterId", "") != enc_["id"] && m != "propose.memory" && m != "propose.document")
      return {{"ok", false}, {"error", "stale encounter"}};
    json res = p.value("result", json::object());
    if (!res.is_object()) return {{"ok", false}, {"error", "结构不对"}};
    try {
      if (m == "propose.writingStart") {
        r = {{"ok", updateWriting(p.value("writeId", ""), res.value("text", ""), "started")}};
      } else if (m == "propose.analyze") {
        r = applyAnalyze(res);
      } else if (m == "propose.suspects") {
        std::string trig = p.value("triggerBubbleId", "");
        int n = 0;
        for (auto& s : res.value("suspects", json::array())) {
          std::string d = s.value("disease", "");
          int lv = clampLevel(s.value("level", json()));
          if (d.empty() || lv < 0) continue;
          bool dup = false;
          for (auto& b : enc_["bubbles"]) if (b.value("kind", "") == "suspect" && b.value("disease", "") == d) dup = true;
          if (dup) continue;
          json sup = json::array();
          for (auto& id : s.value("supporting", json::array())) if (id.is_string() && findBubble(id)) sup.push_back(id);
          if (findBubble(trig) && std::find(sup.begin(), sup.end(), json(trig)) == sup.end()) sup.push_back(trig);
          enc_["bubbles"].push_back({{"id", new_id("b")}, {"text", "疑似 " + d}, {"disease", d}, {"kind", "suspect"}, {"level", lv},
                                     {"status", "pending"}, {"source", "ai"}, {"parent", trig}, {"supporting", sup},
                                     {"reason", s.value("reason", "")}, {"evidence", json::array()}, {"createdAt", now_ms()}});
          n++;
        }
        r = {{"ok", true}, {"added", n}};
      } else if (m == "propose.exams") {
        std::string sid = p.value("suspectBubbleId", "");
        if (!findBubble(sid)) return {{"ok", false}, {"error", "疑似气泡不存在"}};
        int n = 0;
        for (auto& it : res.value("items", json::array())) {
          std::string t = it.value("text", "");
          if (t.empty()) continue;
          bool dup = false;
          for (auto& b : enc_["bubbles"]) if (b.value("kind", "") == "exam" && b.value("text", "") == t) dup = true;
          if (dup) continue;
          enc_["bubbles"].push_back({{"id", new_id("b")}, {"text", t}, {"kind", "exam"}, {"section", "plan"}, {"status", "pending"},
                                     {"source", "ai"}, {"parent", sid}, {"basis", it.value("basis", "")},
                                     {"mustExclude", it.value("mustExcludeBeforeTreatment", false)}, {"evidence", json::array()},
                                     {"createdAt", now_ms()}});
          n++;
        }
        r = {{"ok", true}, {"added", n}};
      } else if (m == "propose.followups") {
        std::string bid = p.value("bubbleId", "");
        json groups = json::array();
        for (auto& g : res.value("groups", json::array())) {
          bool valid = false;
          for (auto& c : enc_["conflicts"]) if (c["id"] == g.value("conflictId", "")) valid = true;
          json dirs = json::array();
          for (auto& d : g.value("directions", json::array())) if (d.is_string() && !d.get<std::string>().empty()) dirs.push_back(d);
          if (valid && !dirs.empty()) groups.push_back({{"conflictId", g["conflictId"]}, {"directions", dirs}});
        }
        enc_["followups"][bid] = groups;
        r = {{"ok", true}};
      } else if (m == "propose.instruction") {
        std::string type = res.value("type", "instruction");
        std::string writeId = p.value("writeId", "");
        auto edits = res.value("emrEdits", json::object());
        std::string first = res.value("reply", "");
        if (first.empty()) for (auto& [k, v] : edits.items()) if (kSections.count(k) && v.is_string()) { first = v.get<std::string>(); break; }
        std::string writingState = type == "keyword" ? "keyword" : first.empty() ? "failed" : "done";
        if (!updateWriting(writeId, first, writingState)) return {{"ok", false}, {"error", "writing deadline"}};
        json& log = enc_["instructionLog"];
        json* entry = nullptr;
        for (auto it = log.rbegin(); it != log.rend(); ++it)
          if ((*it).value("status", "") == "pending" && (writeId.empty() || it->value("writeId", "") == writeId)) { entry = &*it; break; }
        if (type == "keyword") {
          std::string t = res.value("text", p.value("text", ""));
          std::string sec = res.value("section", "presentIllness");
          if (!kSections.count(sec)) sec = "presentIllness";
          json b = {{"id", new_id("b")}, {"text", t}, {"kind", "manual"}, {"section", sec}, {"status", "pending"},
                    {"source", "manual"}, {"evidence", json::array()}, {"green", 0}, {"createdAt", now_ms()}};
          enc_["bubbles"].push_back(b);
          acceptBubble(b["id"], nullptr);  // 手动关键词直接算已接受（OQ-27）
          if (entry) { (*entry)["status"] = "keyword"; (*entry)["reply"] = "已作为关键词加入病历"; }
        } else {
          for (auto& [k, v] : edits.items())
            if (kSections.count(k) && v.is_string() && !v.get<std::string>().empty()) emr::proposeAi(enc_["emr"], k, v);
          // AG-50：工具算出的结果作为 AI 建议补进辅助检查
          json tl = res.value("toolLines", json::array());
          if (tl.is_array() && !tl.empty()) {
            std::string add;
            for (auto& l : tl) if (l.is_string()) add += (add.empty() ? "" : "\n") + l.get<std::string>();
            std::string cur = enc_["emr"]["sections"]["auxExam"].value("text", "");
            if (!add.empty()) emr::proposeAi(enc_["emr"], "auxExam", cur.empty() ? add : cur + "\n" + add);
          }
          if (entry) { (*entry)["status"] = "done"; (*entry)["reply"] = res.value("reply", ""); }
        }
        r = {{"ok", true}};
      } else if (m == "propose.emr") {
        json secs = res.value("sections", json::object());
        std::string first;
        for (auto& [k, v] : secs.items()) if (kSections.count(k) && v.is_string() && !v.get<std::string>().empty()) { first = v.get<std::string>(); break; }
        if (!updateWriting(p.value("writeId", ""), first, first.empty() ? "failed" : "done")) return {{"ok", false}, {"error", "writing deadline"}};
        for (auto& [k, v] : secs.items())
          if (kSections.count(k) && v.is_string() && !v.get<std::string>().empty()) emr::proposeAi(enc_["emr"], k, v);
        emr::snapshotVersion(enc_["emr"], "ai");
        json ss = json::array();
        for (auto& s : res.value("suspectSummary", json::array())) {
          json sup = json::array();
          for (auto& id : s.value("supporting", json::array())) if (id.is_string() && findBubble(id)) sup.push_back(id);
          if (!s.value("disease", "").empty()) ss.push_back({{"disease", s["disease"]}, {"supporting", sup}});
        }
        enc_["suspectSummary"] = ss;
        r = {{"ok", true}};
      } else if (m == "propose.segment") {
        commitSpan(p.value("draftId", ""), res);
        r = {{"ok", true}};
      } else if (m == "propose.identity") {
        for (auto& a : res.value("assignments", json::array())) {
          if (!a.contains("label") || !a["label"].is_string()) continue;
          std::string lk = std::to_string(a.value("speaker", 0));
          if (enc_["roles"].contains(lk) && enc_["roles"][lk].value("source", "") == "doctor") continue;  // 医生改的优先
          enc_["roles"][lk] = {{"label", a["label"]}, {"source", "ai"}, {"at", now_ms()}};
        }
        int fixed = 0, rejected = 0;
        for (auto& rt : res.value("retag", json::array())) {
          std::string uid = rt.value("id", ""), tagged = rt.value("tagged", "");
          for (auto& u : utts_) {
            // DA-32（调整）：医生手动 > 声纹 > 内容。声纹判过的句子不按内容改，只补声纹没覆盖到的句子
            if (u["id"] != uid || u.value("speakerLocked", false) || u.contains("voice") ||
                (enc_.contains("voiceAssignments") && enc_["voiceAssignments"].contains(uid))) continue;
            std::string text = u.contains("revised") ? u["revised"].get<std::string>() : u.value("text", "");
            std::vector<int> spk = tpst(text, tagged);
            if (spk.empty()) { rejected++; break; }
            std::u32string t32 = utf8_to_u32(text);
            json parts = json::array();
            int64_t st = u.value("start", (int64_t)0), en = u.value("end", (int64_t)0);
            size_t k = 0;
            while (k < t32.size()) {
              size_t j = k;
              while (j < t32.size() && spk[j] == spk[k]) j++;
              int cl = clusterOfLocal(spk[k]);
              parts.push_back({{"text", u32_to_utf8(t32.substr(k, j - k))}, {"start", st + (en - st) * (int64_t)k / (int64_t)t32.size()},
                               {"end", st + (en - st) * (int64_t)j / (int64_t)t32.size()}, {"speaker", cl}, {"source", "content"}});
              k = j;
            }
            if (parts.size() == 1) { u["speaker"] = parts[0]["speaker"]; store_.setUtteranceSpeaker(uid, u["speaker"]); enc_["parts"].erase(uid); }
            else enc_["parts"][uid] = parts;
            fixed++;
            break;
          }
        }
        r = {{"ok", true}, {"retagged", fixed}, {"retagRejected", rejected}};
      } else if (m == "propose.split") {
        std::string d = res.value("decision", "none");
        double conf = res.value("confidence", 0.0);
        std::string at = res.value("atUtteranceId", "");
        size_t idx = 0;
        for (size_t i = 0; i < utts_.size(); i++) if (utts_[i]["id"] == at) idx = i;
        if (d == "none" || idx == 0) { r = {{"ok", true}, {"applied", false}}; }
        else if (d == "new" && conf >= 0.85 && settings_.value("autoSplit", true)) {
          r = applySplit(idx, "", true);  // PS-3 把握高：自动切分并提示可撤销
          toast("已自动切换到新病患（病患 #" + std::to_string(enc_["seq"].get<int>()) + "）", {{"undo", "split.undo"}});
        } else if (conf >= 0.5) {
          std::string target;
          if (d == "back") {
            int seq = res.value("targetEncounterSeq", 0);
            for (auto& e : store_.listEncounters("archived", 20)) if (e["seq"] == seq) target = e["id"];
            if (target.empty()) return {{"ok", true}, {"applied", false}};
          }
          splitSuggestion_ = {{"decision", d}, {"atUtteranceId", at}, {"targetEncounterId", target},
                              {"targetSeq", res.value("targetEncounterSeq", 0)}, {"confidence", conf}, {"reasons", res.value("reasons", json::array())}};
          r = {{"ok", true}, {"suggested", true}};
        }
      } else if (m == "propose.vision") {
        std::string iid = p.value("imageId", "");
        for (auto& im : enc_["images"]) if (im["id"] == iid) {
          im["ai"] = res.value("text", "");
          im["aiStatus"] = "done";
          // AG-46 第 5 条：结构化证据随图片保存，后续分析直接引用
          if (res.contains("evidence") && res["evidence"].is_object()) im["evidence"] = res["evidence"];
          if (res.contains("meta")) im["visionMeta"] = res["meta"];
        }
        for (auto& u : utts_) if (u["id"] == iid) {
          std::string t = "[图片]";
          for (auto& im : enc_["images"]) if (im["id"] == iid) {
            if (!im.value("ai", "").empty()) t += " " + im.value("ai", "");
            if (!im.value("ocr", "").empty()) t += " [图片文字] " + im.value("ocr", "");
          }
          u["text"] = t;
        }
        int i = 0;
        json nb = json::array();
        for (auto& b : res.value("bubbles", json::array())) {
          nb.push_back({{"text", b.value("text", "")}, {"section", b.value("section", "pastHistory")}, {"evidence", {iid}}, {"source", "图片"}});
          i++;
        }
        r = applyAnalyze({{"newBubbles", nb}});
      } else if (m == "propose.memory") {
        // MB-22、MB-23：写入前拦截患者信息
        std::string add;
        int blocked = 0;
        for (auto& e : res.value("entries", json::array())) {
          std::string c = e.value("content", "");
          if (c.empty()) continue;
          if (contains_pii(c)) { blocked++; continue; }
          add += "- [" + e.value("type", "其他") + "] " + c + "（" + format_time(now_ms(), "%Y-%m-%d") + "）\n";
        }
        if (!add.empty()) {
          json v = json::parse(store_.kvGet("memoryVersions", "[]"), nullptr, false);
          if (!v.is_array()) v = json::array();
          v.push_back({{"at", now_ms()}, {"by", "ai"}, {"text", store_.kvGet("memoryFile", "")}});
          if (v.size() > 30) v.erase(v.begin());
          store_.kvSet("memoryVersions", dumps(v));
          store_.kvSet("memoryFile", store_.kvGet("memoryFile", "") + add);
        }
        r = {{"ok", true}, {"blocked", blocked}};
      } else if (m == "propose.document") {
        std::string kind = p.value("kind", "summary");
        if (!updateWriting(p.value("writeId", ""), res.value("text", ""), res.value("text", "").empty() ? "failed" : "done")) return {{"ok", false}, {"error", "writing deadline"}};
        enc_["documents"][kind] = {{"title", res.value("title", "")}, {"text", res.value("text", "")}, {"source", "ai"}, {"at", now_ms()}};
        r = {{"ok", true}};
      } else if (m == "propose.failed") {
        // 子 agent 失败：界面保留上一次结果（AG-11）
        std::string kind = p.value("kind", "");
        std::string writeId = p.value("writeId", "");
        if (!updateWriting(writeId, "", "failed")) return {{"ok", false}, {"error", "writing deadline"}};
        if (kind == "vision") for (auto& im : enc_["images"]) if (im["id"] == p.value("imageId", "")) im["aiStatus"] = "failed";
        if (kind == "instruction")
          for (auto& i : enc_["instructionLog"]) if (i.value("status", "") == "pending" && (writeId.empty() || i.value("writeId", "") == writeId)) { i["status"] = "failed"; i["reply"] = p.value("error", ""); }
        if (kind == "document") enc_["documents"].erase(p.value("docKind", ""));
        r = {{"ok", true}};
      } else {
        return {{"ok", false}, {"error", "未知方法：" + m}};
      }
    } catch (const std::exception& e) {
      r = {{"ok", false}, {"error", e.what()}};
    }
    persist();
    emitSnapshot();
  }
  for (auto& f : later) f();
  return r;
}

// ---------------------------------------------------------------- 录音看门狗（RE-24）
// 录音开着却超过 3 秒没收到音频：立刻报警（振动 + 红色横幅 + 通知），不静默；腿负责自动重启采集
void Engine::watchdog() {
  while (!wdStop_) {
    std::this_thread::sleep_for(std::chrono::milliseconds(kWatchdogIntervalMs));
    std::lock_guard<std::recursive_mutex> g(mu_);
    int64_t now = now_ms();
    while (!pending_.empty() && pending_.front().settleAt <= now) {
      std::string id = pending_.front().id;
      commitSpan(id, json::object());
    }
    requestGroupedReviews(now);
    markSpanTimeouts(now);
    bool writingTimedOut = false;
    for (auto& job : writing_) {
      if (job["encounter"] != enc_["id"] || job["state"] != "pending" || now - job["startedAt"].get<int64_t>() < 6000) continue;
      job["state"] = "timeout";
      store_.audit("writing.timeout", {{"kind", job["kind"]}});
      for (auto& i : enc_["instructionLog"]) if (i.value("status", "") == "pending" && i.value("writeId", "") == job["id"])
        i["status"] = "timeout";
      writingTimedOut = true;
    }
    if (writingTimedOut) { persist(); emitSnapshot(); }
    if (!recording_ || lastAudioWall_ == 0) continue;
    if (stalled_ && !alarmed_ && now - lastAudioWall_ > 3000) {  // 进程重启后仍没有音频
      alarmed_ = true;
      emit({{"type", "recordingAlarm"}, {"since", stallFrom_}});
      emit({{"type", "vibrate"}});
      emitSnapshot();
      continue;
    }
    if (stalled_) continue;
    if (now - lastAudioWall_ > 3000) {
      alarmed_ = true;
      stalled_ = true;
      stallFrom_ = lastAudioWall_;
      store_.audit("recording.stall", {{"seq", enc_["seq"]}});
      emit({{"type", "recordingAlarm"}, {"since", stallFrom_}});
      emit({{"type", "vibrate"}});
      emitSnapshot();
    }
  }
}

// ---------------------------------------------------------------- 录音存档（RE-25）
// 每个 30 秒分段另写一份“卸载后仍保留”的存档文件：WAV 容器 + beiS 元数据块（序号、时间、哈希链）+ ChaCha20 加密的音频
static void archiveNonce(const AudioSegmentRow& r, uint8_t nonce[12]) {
  for (int i = 0; i < 8; i++) nonce[i] = (uint8_t)((uint64_t)r.startMs >> (8 * i));
  for (int i = 0; i < 4; i++) nonce[8 + i] = (uint8_t)((uint64_t)r.seq >> (8 * i));
}

void Engine::writeArchive(const AudioSegmentRow& r, const int16_t* pcm, size_t n) {
  if (archiveKey_.empty()) return;
  std::vector<uint8_t> data((const uint8_t*)pcm, (const uint8_t*)pcm + n * 2);
  uint8_t nonce[12];
  archiveNonce(r, nonce);
  chacha20_xor(archiveKey_.data(), nonce, 1, data.data(), data.size());
  std::string meta = dumps({{"v", 1}, {"seq", r.seq}, {"startMs", r.startMs}, {"samples", r.samples}, {"rate", r.rate},
                            {"sha", r.sha}, {"prev", r.prev}, {"cipher", "chacha20"}});
  if (meta.size() % 2) meta += " ";
  std::vector<uint8_t> w;
  auto put = [&](const void* p, size_t k) { w.insert(w.end(), (const uint8_t*)p, (const uint8_t*)p + k); };
  auto u32 = [&](uint32_t v) { uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; put(b, 4); };
  auto u16 = [&](uint16_t v) { uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)}; put(b, 2); };
  put("RIFF", 4); u32((uint32_t)(4 + 24 + 8 + meta.size() + 8 + data.size())); put("WAVE", 4);
  put("fmt ", 4); u32(16); u16(1); u16(1); u32((uint32_t)r.rate); u32((uint32_t)r.rate * 2); u16(2); u16(16);
  put("beiS", 4); u32((uint32_t)meta.size()); put(meta.data(), meta.size());
  put("data", 4); u32((uint32_t)data.size()); put(data.data(), data.size());
  std::string dir = join_path(cfg_.value("cacheDir", join_path(cfg_.value("dataDir", "."), "cache")), "archive-out");
  make_dirs(dir);
  std::string name = std::to_string(r.startMs) + "-" + std::to_string(r.seq) + ".wav";
  std::string path = join_path(dir, name);
  if (!write_file(path, w.data(), w.size())) return;
  // 交给腿放进系统公共目录（卸载后仍在）；腿放好后删掉这份临时文件
  emit({{"type", "archiveSegment"}, {"path", path}, {"name", name}, {"day", format_time(r.startMs, "%Y%m%d")}});
}

json Engine::importArchive(const std::string& dir) {
  if (archiveKey_.empty()) return {{"ok", false}, {"error", "没有存档密钥"}};
  int ok = 0, bad = 0, dup = 0;
  std::error_code ec;
  namespace fs = std::filesystem;
  for (auto& e : fs::directory_iterator(fs::u8path(dir), ec)) {
    std::vector<uint8_t> w;
    if (!read_file(e.path().u8string(), w) || w.size() < 44 || std::memcmp(w.data(), "RIFF", 4) != 0) { bad++; continue; }
    json meta;
    const uint8_t* audio = nullptr;
    size_t alen = 0;
    for (size_t off = 12; off + 8 <= w.size();) {
      uint32_t len = w[off + 4] | w[off + 5] << 8 | w[off + 6] << 16 | (uint32_t)w[off + 7] << 24;
      if (off + 8 + len > w.size()) break;
      if (std::memcmp(&w[off], "beiS", 4) == 0) meta = json::parse(std::string((const char*)&w[off + 8], len), nullptr, false);
      if (std::memcmp(&w[off], "data", 4) == 0) { audio = &w[off + 8]; alen = len; }
      off += 8 + len + (len & 1);
    }
    if (!meta.is_object() || !audio) { bad++; continue; }
    AudioSegmentRow r;
    r.seq = meta.value("seq", 0); r.startMs = meta.value("startMs", (int64_t)0); r.samples = meta.value("samples", 0);
    r.rate = meta.value("rate", 16000); r.sha = meta.value("sha", ""); r.prev = meta.value("prev", "");
    std::vector<uint8_t> pcm(audio, audio + alen);
    uint8_t nonce[12];
    archiveNonce(r, nonce);
    chacha20_xor(archiveKey_.data(), nonce, 1, pcm.data(), pcm.size());
    // 解密后按原哈希链公式重算，对不上（被改过或密钥不对）就不导入
    if (Evidence::chainHash(r.prev, r.seq, r.startMs, r.rate, (const int16_t*)pcm.data(), pcm.size() / 2) != r.sha) { bad++; continue; }
    if (store_.insertArchiveSegment(r, (const int16_t*)pcm.data(), pcm.size() / 2)) ok++; else dup++;
  }
  store_.audit("evidence.import", {{"imported", ok}, {"rejected", bad}, {"skipped", dup}});
  return {{"ok", true}, {"imported", ok}, {"rejected", bad}, {"skipped", dup}, {"archive", store_.archiveSummary()}};
}

// ---------------------------------------------------------------- 分角色（DA-29 ~ DA-32）
// 转录行：基础模式只给文字，不分角色（DA-29）；AI 赋能模式带说话人，一句话里有两个人时拆成几行（DA-30、DA-31）
json Engine::buildRows(bool withSpeakers) {
  bool ai = aiActive();
  bool coloring = keywordCount() > 3;
  json rows = json::array();
  auto highlightsFor = [&](const json& u, const std::string& text) {
    json hl = json::array();
    for (auto& b : enc_["bubbles"]) {
      if (b.value("status", "") == "rejected" || b.value("quote", "").empty()) continue;
      if (text.find(b["quote"].get<std::string>()) == std::string::npos) continue;
      for (auto& e : b.value("evidence", json::array()))
        if (e == u["id"]) {
          hl.push_back({{"quote", b["quote"]}, {"bubbleId", b["id"]}, {"green", coloring ? b.value("green", 0) : 0},
                        {"orange", coloring ? displayedOrange(b["id"]) : 0}, {"grey", !ai}});
          break;
        }
    }
    return hl;
  };
  auto speakerFields = [&](json& v, int cluster) {
    if (!withSpeakers || cluster == 0) { v["speaker"] = 0; v["label"] = ""; return; }
    json tmp = {{"speaker", cluster}, {"kind", "speech"}};
    std::string lbl = displayLabel(tmp);
    int local = enc_["speakers"].value(std::to_string(cluster), 0);
    v["speaker"] = local;
    v["label"] = lbl;
    json r = enc_["roles"].value(std::to_string(local), json::object());
    v["labelSource"] = r.value("source", "voice");
    v["labelGrey"] = false;
  };
  for (auto& u : utts_) {
    std::string kind = u.value("kind", "speech");
    std::string uid = u["id"];
    std::string text = u.contains("revised") ? u["revised"].get<std::string>()
                       : (enc_.contains("cloudText") && enc_["cloudText"].contains(uid)) ? enc_["cloudText"][uid].get<std::string>()
                                                                                       : u.value("text", "");
    bool cloud = !u.contains("revised") && enc_.contains("cloudText") && enc_["cloudText"].contains(uid);
    bool split = withSpeakers && kind == "speech" && enc_.contains("parts") && enc_["parts"].contains(uid) && !u.contains("revised");
    if (split) {
      int k = 0;
      for (auto& pt : enc_["parts"][uid]) {
        json v = {{"id", uid + "#" + std::to_string(k++)}, {"uid", uid}, {"start", pt.value("start", (int64_t)0)}, {"end", pt.value("end", (int64_t)0)},
                  {"kind", "speech"}, {"text", pt.value("text", "")}, {"revised", false}, {"low", u.value("conf", 1.0) < 0.35}, {"part", true}};
        speakerFields(v, pt.value("speaker", 0));
        json hl = highlightsFor(u, pt.value("text", ""));
        if (!hl.empty()) v["highlights"] = hl;
        rows.push_back(v);
      }
      continue;
    }
    json v = {{"id", uid}, {"uid", uid}, {"start", u.value("start", (int64_t)0)}, {"end", u.value("end", (int64_t)0)},
              {"kind", kind}, {"text", text}, {"revised", u.contains("revised")}, {"low", !cloud && u.value("conf", 1.0) < 0.35},
              {"src", cloud ? "cloud" : "local"}};
    if (kind == "speech" && enc_.contains("spans") && enc_["spans"].contains(uid)) v["review"] = enc_["spans"][uid].value("stage", "");
    if (kind == "speech") speakerFields(v, u.value("speaker", 0));
    json hl = highlightsFor(u, text);
    if (!hl.empty()) v["highlights"] = hl;
    rows.push_back(v);
  }
  for (auto& p : pending_) {
    rows.push_back({{"id", p.id}, {"uid", p.id}, {"start", p.start}, {"end", p.end}, {"kind", "speech"}, {"text", p.text},
                    {"revised", false}, {"low", false}, {"speaker", 0}, {"label", ""}});
  }
  return rows;
}

int Engine::clusterOfLocal(int local) {
  for (auto& [k, v] : enc_["speakers"].items()) if (v.get<int>() == local) return std::stoi(k);
  int cl = 3000 + 500 + local;  // 内容修正里出现了新编号：给一个新的说话人
  enc_["speakers"][std::to_string(cl)] = local;
  return cl;
}

// 后台节奏：AI 赋能模式下有新句子时跑；录音短（2 分钟内）每 8 秒，长了每 20 秒（DA-30）
void Engine::diarLoop() {
  while (!wdStop_) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    bool run = false;
    {
      std::lock_guard<std::recursive_mutex> g(mu_);
      int64_t now = now_ms();
      std::vector<std::string> ids;
      for (auto& p : pending_) ids.push_back(p.id);
      for (auto& id : ids) trySendSegment(id);
      if (!diar_.ready() || diarBusy_) continue;
      bool force = diarForce_.exchange(false);
      if (!force && !aiActive() && pending_.empty()) continue;
      size_t n = 0;
      int64_t first = 0, last = 0;
      bool waiting = false;
      for (auto& u : utts_) if (u.value("kind", "speech") == "speech") { n++; if (!first) first = u.value("start", (int64_t)0); last = std::max(last, u.value("end", (int64_t)0)); }
      for (auto& p : pending_) {
        if (p.needDiar && !p.sent) waiting = true;
        if (!first) first = p.start;
        last = std::max(last, p.end);
      }
      if (n == 0 && pending_.empty()) continue;
      int64_t interval = (last - first) < 120000 ? 8000 : 20000;
      run = force || waiting || (n != lastDiarCount_ && now - lastDiarRun_ > interval);
    }
    if (run) runDiarization(false);
  }
}

json Engine::runDiarization(bool force) {
  (void)force;
  if (!diar_.ready() || diarBusy_.exchange(true)) return {{"ok", false}};
  int64_t from = 0, to = 0;
  std::string encId;
  size_t count = 0;
  bool have = false;
  {
    std::lock_guard<std::recursive_mutex> g(mu_);
    encId = enc_["id"];
    for (auto& u : utts_) {
      if (u.value("kind", "speech") != "speech") continue;
      count++;
      int64_t a = u.value("start", (int64_t)0), b = u.value("end", (int64_t)0);
      if (!have || a < from) from = a;
      to = std::max(to, b);
      have = true;
    }
    for (auto& p : pending_) {
      if (!have || p.start < from) from = p.start;
      to = std::max(to, p.end);
      have = true;
    }
    if (!have) { diarBusy_ = false; return {{"ok", false}}; }
    // 每次只重跑最近 2 分钟（电脑上约 0.14 倍实时，手机更慢），前后两轮靠重叠部分对齐编号（DA-30）
    from = std::max(from - 300, to - 120000);
    to += 300;
  }
  std::vector<int16_t> pcm;
  int rate = 16000;
  std::vector<DiarSeg> segs;
  int64_t t0 = now_ms();
  if (ev_.clip(from, to, pcm, rate, true)) {
    prepareAsrAudio(pcm, rate);  // 声纹也走识别路径，不改存证（DA-35）
    segs = diar_.run(pcm, from);  // 在锁外跑，不卡界面
  }
  int64_t ms = now_ms() - t0;
  {
    std::lock_guard<std::recursive_mutex> g(mu_);
    lastDiarMs_ = ms;
    diarRuns_++;
    if (enc_["id"] == encId) {
      lastDiarRun_ = now_ms();
      lastDiarCount_ = count;
      if (!segs.empty()) applyDiar(segs, from, to);
      else {
        int released = 0;
        for (auto& p : pending_) if (p.needDiar) { p.needDiar = false; released++; }
        std::vector<std::string> ids;
        for (auto& p : pending_) ids.push_back(p.id);
        for (auto& id : ids) trySendSegment(id);
        // #region agent log
        debug_log("engine.cpp:runDiarization", "no speakers, segment anyway",
                  json{{"segs", 0}, {"assignedSpeakers", 0}, {"pendingReleased", released}}, "H4");
        // #endregion
      }
      persist();
      emitSnapshot();
    }
  }
  diarBusy_ = false;
  return {{"ok", true}, {"segments", segs.size()}, {"ms", ms}};
}

void Engine::applyDiar(const std::vector<DiarSeg>& segs, int64_t from, int64_t to) {
  auto overlap = [](int64_t a0, int64_t a1, int64_t b0, int64_t b1) { return std::max<int64_t>(0, std::min(a1, b1) - std::max(a0, b0)); };
  // 1. 新一轮的聚类编号与上一轮的全局编号按时间重叠对齐，界面编号保持稳定
  std::map<int, std::map<int, int64_t>> ov;
  for (auto& u : utts_) {
    if (!u.contains("voice")) continue;
    int g = u["voice"];
    for (auto& sg : segs) ov[sg.speaker][g] += overlap(u.value("start", (int64_t)0), u.value("end", (int64_t)0), sg.startMs, sg.endMs);
  }
  if (enc_.contains("voiceTimeline") && enc_["voiceTimeline"].is_array()) {
    for (auto& s : enc_["voiceTimeline"]) {
      int g = s.value("speaker", 0);
      if (g <= 0) continue;
      for (auto& sg : segs) ov[sg.speaker][g] += overlap(s.value("start", (int64_t)0), s.value("end", (int64_t)0), sg.startMs, sg.endMs);
    }
  }
  std::vector<std::tuple<int64_t, int, int>> cand;
  for (auto& [c, m] : ov) for (auto& [g, o] : m) if (o > 0) cand.push_back({o, c, g});
  std::sort(cand.rbegin(), cand.rend());
  std::map<int, int> map;
  std::set<int> usedG;
  for (auto& [o, c, g] : cand) if (!map.count(c) && !usedG.count(g)) { map[c] = g; usedG.insert(g); }
  int next = enc_.value("voiceNext", 1);
  for (auto& sg : segs) if (!map.count(sg.speaker)) { while (usedG.count(next)) next++; map[sg.speaker] = next; usedG.insert(next); next++; }
  enc_["voiceNext"] = next;
  (void)from;
  (void)to;
  if (!enc_.contains("parts")) enc_["parts"] = json::object();
  // DA-39：保留声纹时间线，存在明确主导者时标记整窗，不改写或拆开文字。
  json tl = json::array();
  std::vector<DiarSeg> stable;
  for (auto& sg : segs) {
    if (sg.endMs - sg.startMs < 200) continue;
    int g = map.count(sg.speaker) ? map[sg.speaker] : 0;
    if (g <= 0) continue;
    tl.push_back({{"start", sg.startMs}, {"end", sg.endMs}, {"speaker", g}});
    stable.push_back({sg.startMs, sg.endMs, g});
  }
  enc_["voiceTimeline"] = tl;
  if (enc_.contains("parts")) {
    std::vector<std::string> drop;
    for (auto& [uid, parts] : enc_["parts"].items()) {
      bool voice = false;
      if (parts.is_array()) for (auto& pt : parts) if (pt.value("source", "") == "voice") voice = true;
      if (voice) drop.push_back(uid);
    }
    for (auto& id : drop) enc_["parts"].erase(id);
  }
  int assigned = 0;
  for (auto& u : utts_) {
    if (u.value("kind", "speech") != "speech" || u.value("speaker", 0) != 0 || u.value("speakerLocked", false)) continue;
    std::string uid = u["id"];
    if (enc_["parts"].contains(uid)) continue;
    int64_t start = u.value("start", (int64_t)0), end = u.value("end", (int64_t)0);
    if (end <= from || start >= to) continue;
    int speaker = dominantSpeaker(stable, start, end);
    if (!speaker) continue;
    u["speaker"] = speaker;
    enc_["voiceAssignments"][uid] = speaker;
    store_.setUtteranceSpeaker(uid, speaker);
    roleLabel(u);
    ++assigned;
  }
  if (assigned > 0) toAgent({{"type", "diarized"}, {"assigned", assigned}});
  int released = 0;
  for (auto& p : pending_) if (p.needDiar) { p.needDiar = false; released++; }
  std::vector<std::string> ids;
  for (auto& p : pending_) ids.push_back(p.id);
  for (auto& id : ids) trySendSegment(id);
  // #region agent log
  debug_log("engine.cpp:applyDiar", "voice timeline applied",
            json{{"segs", (int)segs.size()}, {"timeline", (int)tl.size()}, {"assignedSpeakers", assigned}, {"pendingReleased", released}}, "H4");
  // #endregion
}

// ---------------------------------------------------------------- 云端语音转文字（DA-34）
// AI 赋能模式且配了语音转文字时，把这一句的录音送去云端；成功就显示云端文字，失败照用本地，不影响任何别的功能
void Engine::cloudTranscribe(const json& u) {
  if (!gw_.sttReady()) return;
  int64_t now = now_ms();
  int64_t deadline = std::min(u.value("start", now), now) + kAsrLatencyMs;
  if (deadline <= now) return;
  std::vector<int16_t> pcm;
  int rate = 16000;
  if (!ev_.clip(u.value("start", (int64_t)0) - 200, u.value("end", (int64_t)0) + 300, pcm, rate) || pcm.size() < 3200) return;
  prepareAsrAudio(pcm, rate);  // 云端转写听处理过的声音，存证仍是原件（DA-35）
  auto wav = make_wav(pcm.data(), pcm.size(), rate);
  std::string uid = u["id"];
  std::string path = join_path(cfg_.value("cacheDir", join_path(cfg_.value("dataDir", "."), "cache")), "stt-" + uid + ".wav");
  if (!write_file(path, wav.data(), wav.size())) return;
  std::string encId = enc_["id"];
  int64_t ms = (int64_t)pcm.size() * 1000 / rate;
  int64_t timeout = deadline - now_ms();
  if (timeout <= 0) { remove_file(path); return; }
  std::string err = gw_.request({{"target", "stt"}, {"file", path}, {"ms", ms}, {"timeoutMs", timeout}}, [this, uid, encId, path, deadline](int st, const std::string& body) {
    remove_file(path);
    if (st < 200 || st >= 300) return;  // 回退本地：什么都不改
    json r = json::parse(body, nullptr, false);
    std::string text = r.contains("text") && r["text"].is_string() ? r["text"].get<std::string>() : "";
    if (text.empty()) return;
    std::lock_guard<std::recursive_mutex> g(mu_);
    if (enc_["id"] != encId || now_ms() >= deadline) return;
    enc_["cloudText"][uid] = text;
    if (enc_.contains("parts") && enc_["parts"].contains(uid) && enc_["parts"][uid][0].value("source", "") != "content") {
      enc_["parts"].erase(uid);  // 拆段按新文字重算
      lastDiarCount_ = 0;
    }
    persist();
    emitSnapshot();
  });
  if (!err.empty()) remove_file(path);
}

void Engine::prepareAsrAudio(std::vector<int16_t>& pcm, int rate) {
  if (pcm.empty()) return;
  std::string denoise = "weak";
  bool voice = true;
  {
    std::lock_guard<std::recursive_mutex> g(mu_);
    json af = settings_.value("audioFront", json::object());
    if (af.is_object()) {
      denoise = af.value("denoise", "weak");
      voice = af.value("voiceEnhance", true);
    }
  }
  AudioFront once;
  once.configure(denoise, voice);
  once.process(pcm.data(), pcm.size(), rate);
}

void Engine::noteCmd(const std::string& method, int ms) {
  std::lock_guard<std::mutex> g(perfMu_);
  auto& v = cmdMs_[method];
  v.push_back(ms);
  if (v.size() > 80) v.erase(v.begin());
}

}  // namespace bei

