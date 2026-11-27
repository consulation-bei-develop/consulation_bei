// 主干单元测试（电脑端）：不依赖手机、麦克风、识别模型和真实 AI 服务
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "bei_core.h"
#include "audio_front.hpp"
#include "calc.hpp"
#include "emr.hpp"
#include "diarize.hpp"
#include "evidence.hpp"
#include "util.hpp"

using bei::json;
static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    if (c) g_pass++;                                                     \
    else { g_fail++; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } \
  } while (0)

// ---------- 宿主：模拟腿 ----------
struct FakeLeg {
  std::mutex mu;
  json last;
  int snapshots = 0;
  std::vector<std::string> toasts;
  bei_core* core = nullptr;
  std::map<std::string, json> canned;  // 按 skill 名返回的模型输出
  int httpCalls = 0;
  std::string lastBody;
  std::vector<std::string> auths;
  std::vector<std::string> archive;
  int sttCalls = 0;
  bool sttFail = false;
  bool holdStt = false;
  std::vector<int64_t> heldStt;
  json lastStt;
  int alarms = 0;
  bool fail = false;
  bool sawSingleWord = false;
};

static void on_event(void* u, const char* ev) {
  auto* L = (FakeLeg*)u;
  json e = json::parse(ev);
  std::lock_guard<std::mutex> g(L->mu);
  if (e["type"] == "snapshot") { L->last = e["data"]; L->snapshots++; }
  if (e["type"] == "toast") L->toasts.push_back(e["text"]);
  if (e["type"] == "archiveSegment") L->archive.push_back(e["path"]);
  if (e["type"] == "recordingAlarm") L->alarms++;
}
static void on_http(void* u, int64_t id, const char* req) {
  auto* L = (FakeLeg*)u;
  json r = json::parse(req);
  if (r.contains("multipart")) {  // DA-34：语音转文字，表单上传
    std::string file;
    for (auto& f : r["multipart"]) if (f.value("name", "") == "file") file = f.value("filePath", "");
    std::vector<uint8_t> w;
    bool ok = bei::read_file(file, w) && w.size() > 44 && !L->sttFail;
    {
      std::lock_guard<std::mutex> g(L->mu);
      L->sttCalls++;
      L->lastStt = r;
      if (L->holdStt) { L->heldStt.push_back(id); return; }
    }
    bei_core* c = L->core;
    std::thread([c, id, ok] {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      bei_core_http_done(c, id, ok ? 200 : 503, ok ? "{\"text\":\"请评估 troponin 水平并复查 ECG\"}" : "busy");
    }).detach();
    return;
  }
  json body = json::parse(r["body"].get<std::string>());
  std::string sys = body["messages"][0]["content"].is_string() ? body["messages"][0]["content"].get<std::string>() : "";
  std::string skill;
  for (auto& [k, v] : L->canned) if (sys.find("name: " + k + "\n") != std::string::npos) skill = k;
  json out = skill.empty() ? json::object() : L->canned[skill];
  std::string url = r.value("url", ""), auth = r["headers"].value("Authorization", "");
  int forced = 0;
  if (url.find("vision-a") != std::string::npos) forced = auth == "Bearer ka1" ? 429 : 500;  // 第一条通道：先限流，再服务错误
  {
    std::lock_guard<std::mutex> g(L->mu);
    L->httpCalls++;
    L->lastBody = r["body"];
    if (L->lastBody.find("singleWord") != std::string::npos) L->sawSingleWord = true;
  }
  json resp = {{"choices", {{{"message", {{"role", "assistant"}, {"content", out.dump()}}}}}}};
  bei_core* c = L->core;
  bool fail = L->fail;
  {
    std::lock_guard<std::mutex> g(L->mu);
    L->auths.push_back(url + " " + auth);
  }
  std::thread([c, id, resp, fail, forced] {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    int st = forced ? forced : fail ? 500 : 200;
    bei_core_http_done(c, id, st, st == 200 ? resp.dump().c_str() : "err");
  }).detach();
}
static void on_ocr(void* u, int64_t id, const char*) {
  auto* L = (FakeLeg*)u;
  bei_core_ocr_done(L->core, id, "阿司匹林肠溶片 100mg 每日一次");
}

static json call(bei_core* c, const std::string& m, const json& p = json::object()) {
  json req = {{"method", m}, {"params", p}};
  char* s = bei_core_call(c, req.dump().c_str());
  json r = json::parse(s);
  bei_core_free(s);
  return r;
}
static json snap(bei_core* c) { return call(c, "snapshot")["data"]; }
static bool waitFor(std::function<bool()> f, int ms = 5000) {
  for (int i = 0; i < ms / 20; i++) {
    if (f()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return f();
}

static std::string readAll(const std::string& p) {
  std::string s;
  bei::read_text(p, s);
  return s;
}

int main(int argc, char** argv) {
  std::string root = argc > 1 ? argv[1] : "..";
  // ---- 工具
  CHECK(bei::sha256_hex("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(bei::deidentify("我叫张三，电话13812345678，身份证110101199003071234") ==
        "我叫[姓名]，电话[电话]，身份证[证件号]");
  CHECK(bei::deidentify("家住幸福路12号3栋") == "家住[住址]");
  CHECK(bei::deidentify("胸痛2小时，血压150/90") == "胸痛2小时，血压150/90");
  CHECK(bei::contains_pii("座机 0731-88886666"));
  CHECK(!bei::contains_pii("常用写法：否认高血压、糖尿病史"));
  CHECK(bei::utf8_length("胸痛2小时") == 5);
  {  // DA-35：高通去掉直流，样本数不变，限幅后不会超过满幅
    bei::AudioFront f;
    f.configure("off", false);
    std::vector<int16_t> dc(1600, 8000);
    f.process(dc.data(), dc.size(), 16000);
    CHECK(dc.size() == 1600);
    int mx = 0;
    for (size_t i = 800; i < dc.size(); i++) mx = std::max(mx, std::abs((int)dc[i]));
    CHECK(mx < 800);
    bei::AudioFront g;
    g.configure("weak", true);
    std::vector<int16_t> sine(3200);
    for (size_t i = 0; i < sine.size(); i++) sine[i] = (int16_t)(std::sin(2 * 3.14159265 * 1000.0 * (double)i / 16000.0) * 30000);
    g.process(sine.data(), sine.size(), 16000);
    CHECK(sine.size() == 3200);
    int peak = 0;
    for (auto s : sine) peak = std::max(peak, std::abs((int)s));
    CHECK(peak > 1000);
    CHECK(peak <= 32767);
    bei::AudioFront whole, chunks;
    std::vector<int16_t> pulse(3200, 0);
    pulse[1100] = 10000;
    auto pieces = pulse;
    whole.process(pulse.data(), pulse.size(), 16000);
    chunks.process(pieces.data(), 137, 16000);
    chunks.process(pieces.data() + 137, pieces.size() - 137, 16000);
    CHECK(pulse == pieces);  // 采集块边界不改变传给识别的音频
    bei::AudioFront q;
    q.configure("off", true);
    std::vector<int16_t> quiet(16000);
    for (size_t i = 0; i < quiet.size(); i++) quiet[i] = (int16_t)(std::sin(2 * 3.14159265 * 1000.0 * (double)i / 16000.0) * 250);
    q.process(quiet.data(), quiet.size(), 16000);
    int late = 0;
    for (size_t i = 8000; i < quiet.size(); i++) late = std::max(late, std::abs((int)quiet[i]));
    CHECK(late > 2000);
  }
  CHECK(!bei::asrWindowShouldClose(1000, 0.2f, 0.2f));
  CHECK(bei::asrWindowShouldClose(2250, 0.2f, 0.2f));
  CHECK(bei::asrWindowShouldClose(2100, 0.01f, 0.2f));
  {
    auto [first, second] = bei::splitReviewText("左手手指马", "右手没有麻 ECG", "左手手指麻右手没有麻 ECG");
    CHECK(first == "左手手指麻" && second == "右手没有麻 ECG");
    auto [english, next] = bei::splitReviewText("用了 aspi", "rin 以前没用过", "用了 aspirin 以前没用过");
    CHECK((english.find("aspirin") != std::string::npos || next.find("aspirin") != std::string::npos) && english + next == "用了 aspirin 以前没用过");
    CHECK(bei::splitReviewText("左手", "右手", "").first.empty());
  }
  {
    auto keys = bei::literalKeywords("我胸口痛了两个小时，建议做CT");
    bool chest = false, dur = false, ct = false;
    for (auto& k : keys) {
      if (k == "胸口痛") chest = true;
      if (k == "两个小时") dur = true;
      if (k == "CT") ct = true;
    }
    CHECK(chest && dur && ct);
    CHECK(bei::literalKeywords("你哪里不舒服？").empty());
    CHECK(bei::literalKeywords("有点听不清").empty());
  }
  {  // RFC 4231 测试 2、RFC 8439 2.4.2
    std::string jefe = "Jefe";
    auto h = bei::hmac_sha256(std::vector<uint8_t>(jefe.begin(), jefe.end()), "what do ya want for nothing?");
    CHECK(bei::to_hex(h.data(), h.size()) == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    uint8_t key[32], nonce[12] = {0, 0, 0, 0, 0, 0, 0, 0x4a, 0, 0, 0, 0};
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)i;
    std::string pt = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    std::vector<uint8_t> buf(pt.begin(), pt.end());
    bei::chacha20_xor(key, nonce, 1, buf.data(), buf.size());
    CHECK(bei::to_hex(buf.data(), 16) == "6e2e359a2568f98041ba0728dd0d6981");
    bei::chacha20_xor(key, nonce, 1, buf.data(), buf.size());
    CHECK(std::string(buf.begin(), buf.end()) == pt);
  }

  {  // DA-31：保留原文的说话人转移（TPST）
    auto v = bei::tpst("哪里不舒服肚子痛", "<1>哪里不舒服<2>肚子痛");
    CHECK(v == std::vector<int>({1, 1, 1, 1, 1, 2, 2, 2}));
    auto w = bei::tpst("哪里不舒服肚子痛", "<1>哪里不舒服<2>肚子疼");  // 模型改了一个字：照样按位置转移
    CHECK(w.size() == 8 && w[0] == 1 && w[7] == 2);
    CHECK(bei::tpst("哪里不舒服肚子痛", "<1>今天天气很好<2>出去玩").empty());  // 改动太多：丢弃
    const std::vector<bei::DiarSeg> voices{{1000, 1800, 1}, {1800, 2300, 2}, {2350, 2950, 2}};
    CHECK(bei::dominantSpeaker(voices, 950, 1850) == 1);
    CHECK(bei::dominantSpeaker(voices, 1750, 3000) == 2);
    CHECK(bei::dominantSpeaker(voices, 1550, 2050) == 0);
    CHECK(bei::dominantSpeaker(voices, 3000, 3500) == 0);
  }
  // ---- 计算器
  CHECK(bei::calc::compute("gcs", {{"e", 4}, {"v", 5}, {"m", 6}})["score"] == 15);
  CHECK(bei::calc::compute("curb65", {{"c", 1}, {"u", 1}, {"r", 0}, {"b", 1}, {"age", 1}})["level"] == "高危");
  CHECK(bei::calc::compute("news2", {{"rr", 26}, {"spo2", 90}, {"o2", 1}, {"sbp", 88}, {"hr", 135}, {"avpu", 0}, {"temp", 39.5}})["score"] == 16);
  CHECK(bei::calc::compute("wellspe", {{"dvt", 30}, {"hr", 15}})["score"] == 4.5);
  CHECK(bei::calc::compute("dose", {{"weight", 60}, {"perKg", 10}, {"max", 500}})["score"] == 500.0);

  {  // RE-26：进程被杀（没机会封存）时，未满 30 秒的录音靠录音日志在重启后补回
    namespace fs2 = std::filesystem;
    std::string jd = (fs2::temp_directory_path() / ("bei-journal-" + std::to_string(bei::now_ms()))).string();
    fs2::create_directories(jd);
    {
      auto* st = new bei::Store();
      st->open(jd + "/j.db", "", nullptr);
      auto* ev = new bei::Evidence(*st);
      ev->setJournal(jd + "/rec-journal.bin");
      std::vector<int16_t> p(16000, 123);
      for (int k = 0; k < 5; k++) ev->append(p.data(), p.size(), 16000, 1000000 + k * 1000);
      // 故意不 seal、不析构 Evidence：模拟进程被杀
      st->close();
    }
    bei::Store st2;
    st2.open(jd + "/j.db", "", nullptr);
    bei::Evidence ev2(st2);
    ev2.setJournal(jd + "/rec-journal.bin");
    CHECK(ev2.recover() == 1005000);
    CHECK(ev2.verify()["seconds"] == 5);
    std::vector<int16_t> aligned;
    int rate = 0;
    CHECK(ev2.clip(999700, 1005100, aligned, rate, true));
    CHECK(rate == 16000 && aligned.size() == 86400);
    CHECK(aligned.size() > 84800 && aligned[4799] == 0 && aligned[4800] == 123 && aligned[84799] == 123 && aligned[84800] == 0);
    st2.close();
    std::error_code e3;
    fs2::remove_all(jd, e3);
  }

  // ---- 主干实例
  namespace fs = std::filesystem;
  std::string dir = (fs::temp_directory_path() / ("bei-test-" + std::to_string(bei::now_ms()))).string();
  FakeLeg leg;
  std::string bundle = readAll(root + "/core/agent-bundle/agent.js");
  json cfg = {{"dataDir", dir}, {"assetsDir", root + "/data"}, {"dbKeyHex", "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"},
              {"agentBundleJs", bundle}, {"archiveSeed", "test-android-id-0123"}};
  char* err = nullptr;
  bei_core* c = bei_core_create(cfg.dump().c_str(), &err);
  CHECK(c != nullptr);
  if (!c) { std::printf("create failed: %s\n", err ? err : "?"); return 1; }
  leg.core = c;
  bei_core_set_callbacks(c, &leg, on_event, on_http, on_ocr);

  json s = snap(c);
  CHECK(s["mode"]["state"] == "basic");
  {  // AG-48：默认按 DeepSeek 填好，只差密钥；视觉桥默认用 deepseek-flash
    json a = call(c, "settings.get")["data"]["api"];
    CHECK(a["baseUrl"] == "https://roots-mainly-laden-trusted.trycloudflare.com/v1" && a["hasKey"] == true);
    CHECK(a["model"] == "deepseek-v4-pro" && a["fastModel"] == "deepseek-flash");
    CHECK(a["vision"]["routes"].size() == 1 && a["vision"]["routes"][0]["model"] == "deepseek-flash");
    CHECK(a["vision"]["routes"][0]["baseUrl"] == "https://roots-mainly-laden-trusted.trycloudflare.com/v1");
    CHECK(a["stt"]["baseUrl"] == "https://roots-mainly-laden-trusted.trycloudflare.com/v1" && a["stt"]["model"] == "local-whisper");  // 内测中转
    for (auto& sec : s["emr"]["sections"]) if (sec["key"] == "presentIllness") CHECK(sec["lines"] == 8);  // UI-76
  }
  CHECK(s["encounter"]["seq"] == 1);
  {  // CG-51、AG-50：参考区间带标准编号，评分带出处；UI-83：基础模式长按语音不可用
    json k = call(c, "ref.lookup", {{"item", "血钾"}, {"value", 3.2}});
    CHECK(k["ok"] == true && k["flag"] == "偏低" && k["source"] == "WS/T 404.3" && k["verified"] == false);
    CHECK(call(c, "ref.lookup", {{"item", "Hb"}, {"value", 120}, {"sex", "女"}})["flag"] == "在参考区间内");
    CHECK(call(c, "ref.lookup", {{"item", "不存在的指标"}, {"value", 1}})["ok"] == false);
    json h = call(c, "calc.compute", {{"id", "heart"}, {"inputs", {{"h", 2}, {"e", 2}, {"a", 2}, {"r", 1}, {"t", 1}}}});
    CHECK(h["score"] == 8 && h["level"] == "高危" && h["source"] == "Six 2008");
    json v = call(c, "voice.begin");
    CHECK(v["ok"] == false && v["as"] == "ai_off");
    CHECK(call(c, "voice.end")["as"] == "idle");
  }

  // 录音 + 哈希链（RE-4、RE-10）
  CHECK(call(c, "recording.set", {{"on", true}})["ok"]);
  CHECK(snap(c)["recording"]["needsNotice"] == true);
  call(c, "notice.record", {{"kind", "recording"}, {"target", "本人"}});
  CHECK(snap(c)["recording"]["needsNotice"] == false);  // RE-22：只在第一次弹
  std::vector<int16_t> pcm(16000);
  for (size_t i = 0; i < pcm.size(); i++) pcm[i] = (int16_t)((i * 37) % 2000 - 1000);
  for (int k = 0; k < 35; k++) bei_core_feed_audio(c, pcm.data(), (int32_t)pcm.size(), 16000);  // 35 秒
  CHECK(call(c, "recording.set", {{"on", false}})["ok"]);
  json v = call(c, "evidence.verify")["data"];
  CHECK(v["ok"] == true);
  CHECK(v["segments"] == 2);
  CHECK(v["seconds"] == 35);
  CHECK(leg.archive.size() == 2);  // RE-25：每个封存的分段都写一份存档
  {  // RE-24：录音开着却断流 → 3 秒内报警；恢复后记下中断时段
    call(c, "recording.set", {{"on", true}});
    bei_core_feed_audio(c, pcm.data(), 1600, 16000);
    std::this_thread::sleep_for(std::chrono::milliseconds(4200));
    json r = snap(c)["recording"];
    CHECK(r["healthy"] == false);
    CHECK(leg.alarms >= 1);
    bei_core_feed_audio(c, pcm.data(), 1600, 16000);
    r = snap(c)["recording"];
    CHECK(r["healthy"] == true);
    CHECK(r["gaps"].size() == 1);
    call(c, "recording.set", {{"on", false}});
  }

  // 基础模式：转录照常；底栏不能输入，不产生气泡、不改病历、不弹提示（UI-82）
  std::string u1 = call(c, "debug.inject", {{"text", "我胸口痛了两个钟头"}, {"speaker", 2}})["id"];
  call(c, "debug.inject", {{"text", "有没有出汗"}, {"speaker", 1}});
  size_t toasts = 0;
  { std::lock_guard<std::mutex> g(leg.mu); toasts = leg.toasts.size(); }
  json blocked = call(c, "input.submit", {{"text", "胸痛2小时"}});
  CHECK(blocked["ok"] == false);
  CHECK(blocked["as"] == "ai_off");
  s = snap(c);
  CHECK(s["utterances"].size() == 2);
  CHECK(s["utterances"][0]["label"] == "");  // DA-29：基础模式只转录不分角色
  CHECK(s["bubbles"].size() == 0);
  bool inEmr = false;
  for (auto& sec : s["emr"]["sections"])
    if (sec["key"] == "presentIllness" && sec["text"].get<std::string>().find("胸痛") != std::string::npos) inEmr = true;
  CHECK(!inEmr);
  { std::lock_guard<std::mutex> g(leg.mu); CHECK(leg.toasts.size() == toasts); }
  CHECK(call(c, "input.submit", {{"text", "/写简洁些"}})["as"] == "ai_off");  // 基础模式不执行 AI 指令

  // AI 赋能模式：必须确认警告（UI-48）
  CHECK(call(c, "mode.setAi", {{"on", true}})["ok"] == false);
  leg.canned["analyze"] = {
      {"newBubbles", {{{"text", "胸痛"}, {"section", "presentIllness"}, {"evidence", {u1}}, {"quote", "胸口痛"}},
                      {{"text", "大汗"}, {"section", "presentIllness"}, {"evidence", {u1}}, {"quote", "出汗"}},
                      {{"text", "放射至左肩"}, {"section", "presentIllness"}, {"evidence", {u1}}},
                      {{"text", "无胸痛"}, {"section", "presentIllness"}, {"evidence", {u1}}},
                      {{"text", "编造的"}, {"section", "presentIllness"}, {"evidence", {"u-not-exist"}}}}},
      {"grades", {{{"bubbleId", "new:0"}, {"green", 8}, {"detail", {{{"disease", "急性冠脉综合征"}, {"level", 8}, {"evidence", {u1}}}}}},
                  {{"bubbleId", "new:1"}, {"green", 5}},
                  {{"bubbleId", "new:3"}, {"green", 11}}}},
      {"conflicts", {{{"a", "new:0"}, {"b", "new:3"}, {"level", 9}, {"band", "clear"}, {"reason", "同一人前后说法相反"}, {"evidence", {u1}}}}},
      {"redFlags", json::array()}, {"timePoints", {{{"label", "发病时间"}, {"value", "约2小时前"}, {"evidence", {u1}}}}}};
  leg.canned["infer"] = {{"suspects", {{{"disease", "急性冠脉综合征"}, {"level", 8}, {"supporting", json::array()}}}}};
  leg.canned["exams"] = {{"items", {{{"text", "心电图"}, {"basis", "胸痛指南"}}, {{"text", "肌钙蛋白"}, {"basis", "胸痛指南"}}}}};
  leg.canned["followup"] = {{"groups", json::array()}};
  leg.canned["identity"] = {{"assignments", {{{"speaker", 1}, {"label", "患1"}}, {{"speaker", 2}, {"label", "医1"}}}},
                           {"retag", {{{"id", u1}, {"tagged", "<1>我胸口痛了<2>两个钟头"}}}}};
  leg.canned["split"] = {{"decision", "none"}, {"confidence", 0}};
  leg.canned["emr"] = {{"sections", {{"chiefComplaint", "胸痛2小时"}, {"presentIllness", "AI 想覆盖医生写的段落"}}},
                       {"suspectSummary", json::array()}};
  leg.canned["instruction"] = {{"type", "instruction"}, {"reply", "好的"}, {"emrEdits", {{"plan", "监测生命体征"}}}};
  leg.canned["vision"] = {{"text", "阿司匹林 100mg"}, {"bubbles", {{{"text", "长期服用阿司匹林"}, {"section", "pastHistory"}}}}};
  leg.canned["lens"] = {{"summary", "一盒阿司匹林肠溶片"}, {"ocr", {{"full_text", "阿司匹林肠溶片 100mg"}, {"lines", json::array()}}},
                        {"layout", {{"regions", json::array()}}}, {"semantics", {{"scene", "药盒"}, {"entities", json::array()}, {"intent", nullptr}}},
                        {"visual", {{"style", "照片"}}}, {"uncertainty", json::array()}};
  leg.canned["memory"] = {{"entries", {{{"type", "表述偏好"}, {"content", "现病史先写起病时间"}}, {{"type", "其他"}, {"content", "患者张三电话13812345678"}}}}};

  if (bundle.empty()) {
    std::printf("SKIP agent tests: core/agent-bundle/agent.js 不存在（先运行 node tools/build_agent.js）\n");
  } else {
    // 未配置服务地址时出网关口拒绝
    call(c, "settings.set", {{"patch", {{"api", {{"baseUrl", "https://llm.example.test/v1"}, {"apiKey", "sk-test"}, {"model", "m-main"}, {"fastModel", "m-fast"}}}}}});
    CHECK(call(c, "settings.get")["data"]["api"]["baseUrl"] == "https://llm.example.test/v1");  // 地址和密钥都填了，覆盖随包内测
    CHECK(call(c, "mode.setAi", {{"on", true}, {"acknowledged", true}, {"noticeTarget", "本人"}})["ok"]);
    CHECK(waitFor([&] { return snap(c)["mode"]["agent"] == true; }));
    s = snap(c);
    CHECK(s["mode"]["state"] == "ai");
    // 新句子触发分析
    call(c, "debug.inject", {{"text", "出了好多汗，左肩也痛"}, {"speaker", 2}});
    CHECK(waitFor([&] { return snap(c)["bubbles"].size() >= 4; }));
    s = snap(c);
    int kw = 0;
    std::string chest, noPain;
    for (auto& b : s["bubbles"]) {
      if (b["text"] == "编造的") CHECK(false);  // 引用不存在的原文 → 丢弃（AG-7）
      if (b["text"] == "胸痛") chest = b["id"];
      if (b["text"] == "无胸痛") noPain = b["id"];
      kw++;
    }
    CHECK(!chest.empty() && !noPain.empty());
    CHECK(s["coloringActive"] == true);  // 关键词 > 3 个开始上色（CG-24）
    for (auto& b : s["bubbles"]) {
      if (b["id"] == chest) { CHECK(b["green"] == 8); CHECK(b["orange"] == 9); }
      if (b["id"] == noPain) { CHECK(b["green"] == 0); CHECK(b["orange"] == 9); }  // 绿 11 越界 → 丢弃
    }
    CHECK(s["conflictGroups"].size() == 2);
    CHECK(s["timePoints"].size() == 1);
    // 身份判断（DA-24）；按内容把一句拆成两个人（DA-31）
    CHECK(waitFor([&] { return snap(c)["utterances"][0]["label"] == "患1"; }, 3000));
    CHECK(waitFor([&] { json S_ = snap(c); for (auto& u : S_["utterances"]) if (u["text"] == "两个钟头" && u["label"] == "医1") return true; return false; }, 3000));
    // 接受绿 8 → 推“疑似”（OQ-34）→ 接受疑似 → 检查建议（CG-27）
    json accR = call(c, "bubble.accept", {{"id", chest}});
    if (getenv("BEI_DEBUG")) std::printf("accept: %s\n", accR.dump().c_str());
    std::string suspect;
    CHECK(waitFor([&] {
      json S_ = snap(c); for (auto& b : S_["bubbles"]) if (b["kind"] == "suspect") { suspect = b["id"]; return true; }
      return false;
    }));
    call(c, "bubble.accept", {{"id", suspect}});
    CHECK(waitFor([&] { int n = 0; json S_ = snap(c); for (auto& b : S_["bubbles"]) if (b["kind"] == "exam") n++; return n == 2; }));
    s = snap(c);
    CHECK(s["suspects"].size() == 1 && s["suspects"][0]["accepted"] == true);
    // 标“已问”→ 冲突消失、气泡回到无色（CG-39）
    std::string cid = s["conflictGroups"][0]["with"][0]["conflictId"];
    call(c, "conflict.asked", {{"id", cid}});
    s = snap(c);
    for (auto& b : s["bubbles"]) if (b["id"] == noPain) CHECK(b["orange"] == 0);
    // 病历工作台：医生改过的段落 AI 不覆盖，改放 aiPending（EM-26 第 3 条）
    call(c, "emr.setSection", {{"key", "presentIllness"}, {"text", "胸痛2小时"}});
    call(c, "emr.open");
    if (getenv("BEI_DEBUG")) { std::this_thread::sleep_for(std::chrono::milliseconds(800)); json t = call(c, "agent.stats"); std::printf("after emr.open: %s\n", t["traces"].dump().substr(0, 4000).c_str()); }
    CHECK(waitFor([&] {
      json S_ = snap(c); for (auto& sec : S_["emr"]["sections"]) if (sec["key"] == "chiefComplaint" && sec["text"] == "胸痛2小时") return true;
      return false;
    }));
    s = snap(c);
    for (auto& sec : s["emr"]["sections"])
      if (sec["key"] == "presentIllness") { CHECK(sec.contains("aiPending")); CHECK(sec["text"] != "AI 想覆盖医生写的段落"); }
    // 底栏指令；单个词带 singleWord，并落成已接受气泡（UI-82）
    call(c, "input.submit", {{"text", "/处理意见补上监测"}});
    CHECK(waitFor([&] { json S_ = snap(c); for (auto& sec : S_["emr"]["sections"]) if (sec["key"] == "plan" && (sec.contains("aiPending") || sec["text"] == "监测生命体征")) return true; return false; }));
    leg.canned["instruction"] = {{"type", "keyword"}, {"text", "胸痛"}, {"section", "presentIllness"}};
    { std::lock_guard<std::mutex> g(leg.mu); leg.sawSingleWord = false; }
    CHECK(call(c, "input.submit", {{"text", "胸痛"}})["singleWord"] == true);
    CHECK(waitFor([&] { std::lock_guard<std::mutex> g(leg.mu); return leg.sawSingleWord; }));
    CHECK(waitFor([&] { json S_ = snap(c); for (auto& b : S_["bubbles"]) if (b["text"] == "胸痛" && b["status"] == "accepted") return true; return false; }));
    CHECK(call(c, "input.submit", {{"text", "现病史写得再短一点"}})["singleWord"] == false);
    // 出网文字已去标识化（AG-10）；界面称呼改成“姓氏+某”（UI-77）
    call(c, "debug.inject", {{"text", "我叫李四，电话13900001111"}, {"speaker", 2}});
    s = snap(c);
    CHECK(s["encounter"]["title"] == "病患李某");
    bool named = false;
    for (auto& u : s["utterances"]) if (u["label"] == "患李某" || u["label"] == "李某") named = true;
    CHECK(named);
    CHECK(waitFor([&] { std::lock_guard<std::mutex> g(leg.mu); return leg.lastBody.find("[电话]") != std::string::npos; }));
    { std::lock_guard<std::mutex> g(leg.mu); CHECK(leg.lastBody.find("13900001111") == std::string::npos); CHECK(leg.lastBody.find("李四") == std::string::npos);
      CHECK(leg.lastBody.find("李某") == std::string::npos); }  // 称呼只在手机上显示
    // 图片：本地 OCR（PI-24）+ AI 识图首次警告（UI-72）
    { const char fake[] = "\xff\xd8\xff\xe0" "fakejpeg"; bei::write_file(dir + "/no.jpg", fake, sizeof fake); }
    std::string img = call(c, "image.add", {{"path", dir + "/no.jpg"}, {"source", "gallery"}})["id"];
    json ocrR = call(c, "image.ocr", {{"id", img}});
    if (getenv("BEI_DEBUG")) std::printf("ocr call: %s\nimages: %s\n", ocrR.dump().c_str(), snap(c)["images"].dump().c_str());
    CHECK(waitFor([&] { json S_ = snap(c); for (auto& im : S_["images"]) if (im["ocr"] != "") return true; return false; }));
    CHECK(call(c, "image.vision", {{"id", img}})["error"] == "need_warning");
    call(c, "image.visionAck");
    call(c, "settings.set", {{"patch", {{"api", {{"vision", {{"routes", json::array()}}}}}}}});
    CHECK(call(c, "image.vision", {{"id", img}})["error"] == "model_no_vision");  // UI-73
    // AG-46：视觉桥两条通道；第一条先限流（换密钥）再报错（换通道），第二条读出证据
    call(c, "settings.set", {{"patch", {{"api", {{"vision", {{"routes", {
        {{"name", "A"}, {"baseUrl", "https://vision-a.test/v1"}, {"apiKey", "ka1,ka2"}, {"model", "va"}},
        {{"name", "B"}, {"baseUrl", "https://vision-b.test/v1"}, {"apiKey", "kb"}, {"model", "vb"}}}}}}}}}}});
    CHECK(call(c, "image.vision", {{"id", img}})["ok"] == true);
    CHECK(waitFor([&] { json S_ = snap(c); for (auto& im : S_["images"]) if (im.value("aiStatus", "") == "done") return true; return false; }));
    s = snap(c);
    for (auto& im : s["images"]) if (im["id"] == img) { CHECK(im.contains("evidence")); CHECK(im["evidence"]["summary"] == "一盒阿司匹林肠溶片"); CHECK(im["visionMeta"]["route"] == "B"); }
    bool fromImage = false;
    for (auto& b : s["bubbles"]) if (b["text"] == "长期服用阿司匹林" && b["kind"] == "image") fromImage = true;
    CHECK(fromImage);
    {
      std::lock_guard<std::mutex> g(leg.mu);
      std::string all;
      for (auto& a : leg.auths) all += a + "\n";
      CHECK(all.find("vision-a.test/v1/chat/completions Bearer ka1") != std::string::npos);
      CHECK(all.find("vision-a.test/v1/chat/completions Bearer ka2") != std::string::npos);
      CHECK(all.find("vision-b.test/v1/chat/completions Bearer kb") != std::string::npos);
    }
    CHECK(snap(c)["mode"]["state"] == "ai");  // 识图通道失败不算主模型降级
    // 切到基础模式：AI 内容保留灰显，灰显气泡仍可手动接受（UI-74）
    CHECK(call(c, "mode.setAi", {{"on", false}})["ok"]);
    CHECK(waitFor([&] { return snap(c)["mode"]["agent"] == false; }));
    s = snap(c);
    std::string greyPending;
    for (auto& b : s["bubbles"]) { CHECK(b["source"] == "manual" || b["grey"] == true); if (b["status"] == "pending" && b["kind"] == "keyword") greyPending = b["id"]; }
    CHECK(!greyPending.empty() && call(c, "bubble.accept", {{"id", greyPending}})["ok"] == true);
    int before = leg.httpCalls;
    call(c, "debug.inject", {{"text", "基础模式下的新句子"}, {"speaker", 2}});
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(leg.httpCalls == before);  // AR-52：不再有 AI 调用
    {  // DA-34：AI 赋能模式下优先云端转写，失败回退本地
      call(c, "mode.setAi", {{"on", true}, {"acknowledged", true}});
      CHECK(waitFor([&] { return snap(c)["mode"]["agent"] == true; }));
      call(c, "settings.set", {{"patch", {{"api", {{"stt", {{"apiKey", "sf-test"}}}}}}}});
      call(c, "recording.set", {{"on", true}});
      std::vector<int16_t> tone(16000 * 3, 300);
      bei_core_feed_audio(c, tone.data(), (int32_t)tone.size(), 16000);
      std::string su = call(c, "debug.inject", {{"text", "本地转写的这一句"}, {"speaker", 2}})["id"];
      CHECK(waitFor([&] { json S_ = snap(c); for (auto& u : S_["utterances"]) if (u["uid"] == su && u["text"] == "请评估 troponin 水平并复查 ECG" && u["src"] == "cloud") return true; return false; }));
      { std::lock_guard<std::mutex> g(leg.mu); CHECK(leg.lastStt["url"] == "https://api.siliconflow.cn/v1/audio/transcriptions");
        CHECK(leg.lastStt["headers"]["Authorization"] == "Bearer sf-test"); }
      leg.sttFail = true;
      bei_core_feed_audio(c, tone.data(), (int32_t)tone.size(), 16000);
      std::string su2 = call(c, "debug.inject", {{"text", "云端失败时的本地句子"}, {"speaker", 2}})["id"];
      CHECK(waitFor([&] { std::lock_guard<std::mutex> g(leg.mu); return leg.sttCalls >= 2; }));
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      json S2 = snap(c);
      for (auto& u : S2["utterances"]) if (u["uid"] == su2) { CHECK(u["text"] == "云端失败时的本地句子"); CHECK(u["src"] == "local"); }
      CHECK(S2["mode"]["state"] == "ai");  // 语音转文字失败不计入降级
      leg.sttFail = false;
      call(c, "recording.set", {{"on", false}});
      call(c, "mode.setAi", {{"on", false}});
      CHECK(waitFor([&] { return snap(c)["mode"]["agent"] == false; }));
    }
    // 连续失败降级（AR-36）
    leg.fail = true;
    call(c, "mode.setAi", {{"on", true}, {"acknowledged", true}});
    for (int k = 0; k < 4; k++) call(c, "debug.inject", {{"text", "第" + std::to_string(k) + "句"}, {"speaker", 2}});
    CHECK(waitFor([&] { return snap(c)["mode"]["state"] == "degraded"; }, 8000));
    leg.fail = false;
    call(c, "mode.retry");
    CHECK(snap(c)["mode"]["state"] == "ai");
    CHECK(call(c, "debug.pass", {{"pass", 1}, {"text", "我胸口痛了两个小时"}})["stage"] == "draft");
    json earlySnap = snap(c);
    bool early = false;
    for (auto& b : earlySnap["bubbles"]) if (b.value("text", "") == "胸口痛") early = true;
    CHECK(!early);
    CHECK(call(c, "debug.pass", {{"pass", 2}, {"text", "我胸口痛了两个小时，有高血压"}})["stage"] == "review");
    json lateSnap = snap(c);
    bool late = false;
    for (auto& b : lateSnap["bubbles"]) if (b.value("text", "") == "胸口痛" && b.value("status", "") == "pending") late = true;
    CHECK(late);
    CHECK(call(c, "debug.feedback")["ok"] == true);
  }

  // 输出到电脑：只能输出已审核段落（EM-9），复制页（CB-20）
  json out = call(c, "output.copyPage", {{"keys", {"chiefComplaint", "presentIllness"}}});
  CHECK(out["ok"] == false);
  call(c, "emr.setSection", {{"key", "chiefComplaint"}, {"text", "胸痛2小时"}});
  call(c, "emr.confirm", {{"key", "chiefComplaint"}});
  call(c, "emr.confirm", {{"key", "presentIllness"}});
  out = call(c, "output.copyPage", {{"keys", {"chiefComplaint", "presentIllness"}}});
  CHECK(out["ok"] == true);
  CHECK(out["html"].get<std::string>().find("清空剪贴板") != std::string::npos);
  CHECK(out["text"].get<std::string>().find("主诉：胸痛2小时") != std::string::npos);
  CHECK(call(c, "emr.setSection", {{"key", "chiefComplaint"}, {"text", "改"}})["ok"] == false);  // 锁定后不能直接改

  // 记忆文件拦截患者信息（MB-23）
  CHECK(call(c, "memory.set", {{"text", "患者王五 13700001234"}})["ok"] == false);
  CHECK(call(c, "memory.set", {{"text", "- 现病史先写起病时间"}})["ok"] == true);

  // 分病患：手动从某句开始算新病患，再撤销（PS-5、UI-59）
  call(c, "mode.setAi", {{"on", false}});
  call(c, "debug.inject", {{"text", "下一位，几床的？"}, {"speaker", 1}});
  call(c, "debug.inject", {{"text", "我肚子痛"}, {"speaker", 3}});
  s = snap(c);
  size_t n0 = s["utterances"].size();
  std::string cut = s["utterances"][n0 - 2]["id"];
  json sp = call(c, "split.at", {{"utteranceId", cut}});
  CHECK(sp["ok"] == true);
  s = snap(c);
  CHECK(s["encounter"]["seq"] == 2);
  CHECK(s["utterances"].size() == 2);
  CHECK(call(c, "split.undo")["ok"] == true);
  s = snap(c);
  CHECK(s["encounter"]["seq"] == 1 && s["utterances"].size() == n0);

  // 新建病患：保存 → 列表可见；不保存 → 录音和转写仍在证据库（RE-14）
  call(c, "encounter.new", {{"save", true}});
  CHECK(snap(c)["encounter"]["seq"] == 2);
  CHECK(call(c, "encounter.list")["items"].size() == 1);
  call(c, "debug.inject", {{"text", "不保存的这一句"}, {"speaker", 1}});
  call(c, "encounter.new", {{"save", false}});
  CHECK(call(c, "encounter.list")["items"].size() == 1);
  json lst = call(c, "encounter.list")["items"];
  CHECK(call(c, "link.add", {{"id", lst[0]["id"]}})["ok"]);
  CHECK(snap(c)["encounter"]["links"].size() == 1);

  // 计算器与诊断编码
  CHECK(call(c, "calc.list")["items"].size() == 8);
  CHECK(call(c, "icd.search", {{"q", "心肌梗死"}})["items"].size() >= 1);
  json sb = call(c, "search.build", {{"q", "胸痛 鉴别"}});
  CHECK(sb["engineUrl"].get<std::string>().find("cn.bing.com") != std::string::npos);
  CHECK(sb["pinned"].size() >= 4);
  CHECK(call(c, "evidence.verify")["data"]["ok"] == true);

  // 真实识别（可选）：设置 BEI_ASR_DIR（含 encoder/decoder/tokens 与 test.wav）和 BEI_ASR_LIB（识别库路径）时运行
  if (const char* asrDir = getenv("BEI_ASR_DIR")) {
    std::string d = asrDir;
    json acfg = {{"encoder", d + "/encoder.int8.onnx"}, {"decoder", d + "/decoder.int8.onnx"}, {"tokens", d + "/tokens.txt"},
                 {"libPath", getenv("BEI_ASR_LIB") ? getenv("BEI_ASR_LIB") : ""}, {"threads", 2}};
    call(c, "encounter.new", {{"save", true}});
    call(c, "asr.load", acfg);
    bool ready = waitFor([&] { return snap(c)["asr"]["ready"] == true; }, 60000);
    CHECK(ready);
    if (!ready) std::printf("asr: %s\n", snap(c)["asr"].dump().c_str());
    std::vector<uint8_t> wav;
    if (ready && bei::read_file(d + "/test.wav", wav) && wav.size() > 44) {
      size_t n = (wav.size() - 44) / 2;
      const int16_t* pcm = (const int16_t*)(wav.data() + 44);
      call(c, "recording.set", {{"on", true}});
      int64_t t0 = bei::now_ms();
      for (size_t i = 0; i < n; i += 1600) bei_core_feed_audio(c, pcm + i, (int32_t)std::min<size_t>(1600, n - i), 16000);
      std::vector<int16_t> silence(16000 * 2, 0);  // 句尾静音，触发断句
      bei_core_feed_audio(c, silence.data(), (int32_t)silence.size(), 16000);
      call(c, "recording.set", {{"on", false}});
      bool got = waitFor([&] { return snap(c)["utterances"].size() > 0; }, 60000);
      CHECK(got);
      json us = snap(c)["utterances"];
      std::printf("asr %.1f s audio -> %lld ms, %zu utterances\n", n / 16000.0, (long long)(bei::now_ms() - t0), us.size());
      for (auto& u : us) std::printf("  [%s] %s\n", u["label"].get<std::string>().c_str(), u["text"].get<std::string>().c_str());

      call(c, "encounter.new", {{"save", true}});
      call(c, "mode.setAi", {{"on", true}, {"acknowledged", true}});
      call(c, "settings.set", {{"patch", {{"api", {{"stt", {{"apiKey", "sf-test"}}}}}}}});
      auto feedSample = [&] {
        call(c, "recording.set", {{"on", true}});
        for (size_t i = 0; i < n; i += 1600) bei_core_feed_audio(c, pcm + i, (int32_t)std::min<size_t>(1600, n - i), 16000);
        call(c, "recording.set", {{"on", false}});
      };
      auto committed = [&](const std::string& expected) {
        auto rows = snap(c)["utterances"];
        for (const auto& row : rows) {
          if (row.value("uid", "").rfind("u", 0) != 0) continue;
          if (expected.empty() || row.value("text", "") == expected) return true;
        }
        return false;
      };
      const std::string mixedText = "请评估 troponin 水平并复查 ECG";
      feedSample();
      CHECK(waitFor([&] { return committed(mixedText); }, 6000));

      call(c, "encounter.new", {{"save", true}});
      { std::lock_guard<std::mutex> g(leg.mu); leg.holdStt = true; }
      feedSample();
      CHECK(waitFor([&] { std::lock_guard<std::mutex> g(leg.mu); return !leg.heldStt.empty(); }));
      CHECK(waitFor([&] { return committed(""); }, 5100));
      std::vector<int64_t> late;
      { std::lock_guard<std::mutex> g(leg.mu); late = std::move(leg.heldStt); leg.holdStt = false; }
      for (auto id : late) bei_core_http_done(c, id, 200, "{\"text\":\"after deadline\"}");
      CHECK(!committed("after deadline"));
      call(c, "mode.setAi", {{"on", false}});
    }
  }

  json st = call(c, "agent.stats");
  std::printf("agent: %s\n", st["agent"].dump().c_str());
  CHECK(call(c, "mode.setAi", {{"on", true}, {"acknowledged", true}})["ok"]);
  call(c, "recording.set", {{"on", true}});
  bei_core_destroy(c);

  // 重新打开：密钥错误时打不开（AR-57）
  json bad = cfg;
  bad["dbKeyHex"] = "ff112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
  char* e2 = nullptr;
  bei_core* c2 = bei_core_create(bad.dump().c_str(), &e2);
  CHECK(c2 == nullptr);
  if (e2) bei_core_free(e2);
  c2 = bei_core_create(cfg.dump().c_str(), nullptr);
  CHECK(c2 != nullptr);
  if (c2) {
    leg.core = c2;
    bei_core_set_callbacks(c2, &leg, on_event, on_http, on_ocr);
    CHECK(snap(c2)["mode"]["aiEnabled"] == true);
    CHECK(call(c2, "agent.stats")["gateway"]["open"] == true);
    CHECK(call(c2, "encounter.list")["items"].size() >= 1);
    CHECK(snap(c2)["recording"]["on"] == true);  // RE-21：录音不自动关
    CHECK(snap(c2)["recording"]["needsNotice"] == false);
    call(c2, "mode.setAi", {{"on", false}});
    bei_core_destroy(c2);
  }

  {  // RE-25：删除重装（私有数据全没了，密钥也没了）后，从公共目录的存档恢复录音
    std::string imp = dir + "-import";
    fs::create_directories(imp);
    int k = 0;
    for (auto& a : leg.archive) fs::copy_file(fs::u8path(a), fs::u8path(imp + "/" + std::to_string(k++) + ".wav"), fs::copy_options::overwrite_existing);
    std::vector<uint8_t> t;
    bei::read_file(imp + "/1.wav", t);
    t[t.size() - 10] ^= 0x5a;  // 篡改其中一份
    bei::write_file(imp + "/1.wav", t.data(), t.size());
    json fresh = {{"dataDir", dir + "-reinstall"}, {"assetsDir", root + "/data"}, {"dbKeyHex", "aa112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"},
                  {"archiveSeed", "test-android-id-0123"}};
    bei_core* c3 = bei_core_create(fresh.dump().c_str(), nullptr);
    CHECK(c3 != nullptr);
    if (c3) {
      json freshApi = call(c3, "settings.get")["data"]["api"];
      CHECK(freshApi["hasKey"] == true && freshApi["apiKey"] == "");  // 重装后用户密钥不在新库里，随包内测密钥仍在，界面不回显
      CHECK(freshApi["baseUrl"] == "https://roots-mainly-laden-trusted.trycloudflare.com/v1");
      json r = call(c3, "evidence.import", {{"dir", imp}});
      CHECK(r["imported"] >= 1);
      CHECK(r["rejected"] == 1);
      CHECK(call(c3, "evidence.archive")["data"]["segments"] >= 1);
      bei_core_destroy(c3);
    }
    json wrongSeed = fresh;
    wrongSeed["dataDir"] = dir + "-other";
    wrongSeed["archiveSeed"] = "another-device";
    bei_core* c4 = bei_core_create(wrongSeed.dump().c_str(), nullptr);
    if (c4) { CHECK(call(c4, "evidence.import", {{"dir", imp}})["imported"] == 0); bei_core_destroy(c4); }  // 别的设备解不开
    std::error_code ec2;
    fs::remove_all(imp, ec2); fs::remove_all(dir + "-reinstall", ec2); fs::remove_all(dir + "-other", ec2);
  }
  std::error_code ec;
  fs::remove_all(dir, ec);
  std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
