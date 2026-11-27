#include "store.hpp"

#include <cstring>

#include "sqlite3mc_amalgamation.h"

namespace bei {

namespace {
struct Stmt {
  sqlite3_stmt* s = nullptr;
  Stmt(sqlite3* db, const char* sql) { sqlite3_prepare_v2(db, sql, -1, &s, nullptr); }
  ~Stmt() { if (s) sqlite3_finalize(s); }
  Stmt& text(int i, const std::string& v) { sqlite3_bind_text(s, i, v.data(), (int)v.size(), SQLITE_TRANSIENT); return *this; }
  Stmt& i64(int i, int64_t v) { sqlite3_bind_int64(s, i, v); return *this; }
  Stmt& dbl(int i, double v) { sqlite3_bind_double(s, i, v); return *this; }
  Stmt& blob(int i, const void* p, size_t n) { sqlite3_bind_blob(s, i, p, (int)n, SQLITE_TRANSIENT); return *this; }
  bool step() { return s && sqlite3_step(s) == SQLITE_ROW; }
  void run() { if (s) sqlite3_step(s); }
  std::string col(int i) {
    const unsigned char* t = sqlite3_column_text(s, i);
    return t ? std::string((const char*)t, (size_t)sqlite3_column_bytes(s, i)) : std::string();
  }
  int64_t ci(int i) { return sqlite3_column_int64(s, i); }
  double cd(int i) { return sqlite3_column_double(s, i); }
};
}  // namespace

Store::~Store() { close(); }

bool Store::exec(const char* sql) {
  char* err = nullptr;
  int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err);
  if (err) sqlite3_free(err);
  return rc == SQLITE_OK;
}

bool Store::open(const std::string& path, const std::string& keyHex, std::string* err) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  close();
  if (sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
    if (err) *err = db_ ? sqlite3_errmsg(db_) : "open failed";
    close();
    return false;
  }
  if (!keyHex.empty()) {
    // SQLCipher v4 兼容（AR-57）；密钥由腿的系统密钥库保管后传入
    sqlite3mc_config(db_, "cipher", CODEC_TYPE_SQLCIPHER);
    sqlite3mc_config_cipher(db_, "sqlcipher", "legacy", 4);
    if (sqlite3_key(db_, keyHex.data(), (int)keyHex.size()) != SQLITE_OK) {
      if (err) *err = "key failed";
      close();
      return false;
    }
  }
  if (!exec("SELECT count(*) FROM sqlite_master;")) {
    if (err) *err = "数据库无法解密或已损坏";
    close();
    return false;
  }
  exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON;");
  const char* schema = R"SQL(
    CREATE TABLE IF NOT EXISTS kv(k TEXT PRIMARY KEY, v TEXT);
    CREATE TABLE IF NOT EXISTS encounters(id TEXT PRIMARY KEY, seq INTEGER, status TEXT, started INTEGER,
      ended INTEGER, brief TEXT, doc TEXT, updated INTEGER);
    CREATE TABLE IF NOT EXISTS utterances(id TEXT PRIMARY KEY, encounter TEXT, start_ms INTEGER, end_ms INTEGER,
      speaker INTEGER, text TEXT, conf REAL, kind TEXT, created INTEGER);
    CREATE INDEX IF NOT EXISTS utt_enc ON utterances(encounter, start_ms);
    CREATE TABLE IF NOT EXISTS revisions(id INTEGER PRIMARY KEY AUTOINCREMENT, utterance TEXT, text TEXT, by TEXT, at INTEGER);
    CREATE TABLE IF NOT EXISTS audio(seq INTEGER PRIMARY KEY, start_ms INTEGER, samples INTEGER, rate INTEGER,
      sha TEXT, prev TEXT, pcm BLOB);
    CREATE INDEX IF NOT EXISTS audio_start ON audio(start_ms);
    CREATE TABLE IF NOT EXISTS audio_archive(start_ms INTEGER PRIMARY KEY, seq INTEGER, samples INTEGER, rate INTEGER,
      sha TEXT, prev TEXT, pcm BLOB, imported INTEGER);
    CREATE TABLE IF NOT EXISTS audit(id INTEGER PRIMARY KEY AUTOINCREMENT, at INTEGER, action TEXT, meta TEXT);
  )SQL";
  if (!exec(schema)) {
    if (err) *err = "schema failed";
    close();
    return false;
  }
  return true;
}

void Store::close() {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (db_) sqlite3_close_v2(db_);
  db_ = nullptr;
}

std::string Store::kvGet(const std::string& k, const std::string& def) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return def;
  Stmt s(db_, "SELECT v FROM kv WHERE k=?");
  s.text(1, k);
  return s.step() ? s.col(0) : def;
}
void Store::kvSet(const std::string& k, const std::string& v) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return;
  Stmt(db_, "INSERT INTO kv(k,v) VALUES(?,?) ON CONFLICT(k) DO UPDATE SET v=excluded.v").text(1, k).text(2, v).run();
}

void Store::saveEncounter(const json& e) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return;
  json brief = e.value("brief", json::object());
  Stmt(db_, "INSERT INTO encounters(id,seq,status,started,ended,brief,doc,updated) VALUES(?,?,?,?,?,?,?,?) "
            "ON CONFLICT(id) DO UPDATE SET seq=excluded.seq,status=excluded.status,started=excluded.started,"
            "ended=excluded.ended,brief=excluded.brief,doc=excluded.doc,updated=excluded.updated")
      .text(1, e.value("id", "")).i64(2, e.value("seq", 0)).text(3, e.value("status", "active"))
      .i64(4, e.value("startedAt", (int64_t)0)).i64(5, e.value("endedAt", (int64_t)0)).text(6, dumps(brief))
      .text(7, dumps(e)).i64(8, now_ms()).run();
}
bool Store::loadEncounter(const std::string& id, json& out) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return false;
  Stmt s(db_, "SELECT doc FROM encounters WHERE id=?");
  s.text(1, id);
  if (!s.step()) return false;
  out = json::parse(s.col(0), nullptr, false);
  return !out.is_discarded();
}
json Store::listEncounters(const std::string& status, int limit) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  json arr = json::array();
  if (!db_) return arr;
  Stmt s(db_, status.empty()
                  ? "SELECT id,seq,status,started,ended,brief FROM encounters ORDER BY started DESC LIMIT ?"
                  : "SELECT id,seq,status,started,ended,brief FROM encounters WHERE status=? ORDER BY started DESC LIMIT ?");
  if (status.empty()) s.i64(1, limit);
  else s.text(1, status).i64(2, limit);
  while (s.step()) {
    json b = json::parse(s.col(5), nullptr, false);
    arr.push_back({{"id", s.col(0)}, {"seq", s.ci(1)}, {"status", s.col(2)}, {"startedAt", s.ci(3)},
                   {"endedAt", s.ci(4)}, {"brief", b.is_discarded() ? json::object() : b}});
  }
  return arr;
}
int64_t Store::maxEncounterSeq() {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return 0;
  Stmt s(db_, "SELECT COALESCE(MAX(seq),0) FROM encounters WHERE status<>'merged'");
  return s.step() ? s.ci(0) : 0;
}

void Store::insertUtterance(const json& u) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return;
  Stmt(db_, "INSERT OR IGNORE INTO utterances(id,encounter,start_ms,end_ms,speaker,text,conf,kind,created) VALUES(?,?,?,?,?,?,?,?,?)")
      .text(1, u.value("id", "")).text(2, u.value("encounter", "")).i64(3, u.value("start", (int64_t)0))
      .i64(4, u.value("end", (int64_t)0)).i64(5, u.value("speaker", 0)).text(6, u.value("text", ""))
      .dbl(7, u.value("conf", 1.0)).text(8, u.value("kind", "speech")).i64(9, now_ms()).run();
}
void Store::setUtteranceEncounter(const std::string& uid, const std::string& encId) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return;
  Stmt(db_, "UPDATE utterances SET encounter=? WHERE id=?").text(1, encId).text(2, uid).run();
}
void Store::setUtteranceSpeaker(const std::string& uid, int speaker) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return;
  Stmt(db_, "UPDATE utterances SET speaker=? WHERE id=?").i64(1, speaker).text(2, uid).run();
}
json Store::utterancesOf(const std::string& encId) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  json arr = json::array();
  if (!db_) return arr;
  Stmt s(db_,
         "SELECT u.id,u.start_ms,u.end_ms,u.speaker,u.text,u.conf,u.kind,"
         "(SELECT r.text FROM revisions r WHERE r.utterance=u.id ORDER BY r.id DESC LIMIT 1) "
         "FROM utterances u WHERE u.encounter=? ORDER BY u.start_ms");
  s.text(1, encId);
  while (s.step()) {
    json u = {{"id", s.col(0)}, {"encounter", encId}, {"start", s.ci(1)}, {"end", s.ci(2)}, {"speaker", s.ci(3)},
              {"text", s.col(4)}, {"conf", s.cd(5)}, {"kind", s.col(6)}};
    std::string rev = s.col(7);
    if (!rev.empty()) u["revised"] = rev;
    arr.push_back(u);
  }
  return arr;
}
void Store::insertRevision(const std::string& uid, const std::string& text, const std::string& by) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return;
  Stmt(db_, "INSERT INTO revisions(utterance,text,by,at) VALUES(?,?,?,?)").text(1, uid).text(2, text).text(3, by).i64(4, now_ms()).run();
}

void Store::insertSegment(const AudioSegmentRow& r, const int16_t* pcm, size_t n) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return;
  Stmt(db_, "INSERT INTO audio(seq,start_ms,samples,rate,sha,prev,pcm) VALUES(?,?,?,?,?,?,?)")
      .i64(1, r.seq).i64(2, r.startMs).i64(3, r.samples).i64(4, r.rate).text(5, r.sha).text(6, r.prev)
      .blob(7, pcm, n * sizeof(int16_t)).run();
}
static AudioSegmentRow rowFrom(Stmt& s, bool withPcm) {
  AudioSegmentRow r;
  r.seq = s.ci(0); r.startMs = s.ci(1); r.samples = s.ci(2); r.rate = (int)s.ci(3); r.sha = s.col(4); r.prev = s.col(5);
  if (withPcm) {
    const void* b = sqlite3_column_blob(s.s, 6);
    int n = sqlite3_column_bytes(s.s, 6);
    r.pcm.resize((size_t)n / 2);
    if (n > 0) std::memcpy(r.pcm.data(), b, (size_t)(n / 2) * 2);
  }
  return r;
}
bool Store::lastSegment(AudioSegmentRow& out) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return false;
  Stmt s(db_, "SELECT seq,start_ms,samples,rate,sha,prev FROM audio ORDER BY seq DESC LIMIT 1");
  if (!s.step()) return false;
  out = rowFrom(s, false);
  return true;
}
std::vector<AudioSegmentRow> Store::segmentsBetween(int64_t fromMs, int64_t toMs, bool withPcm) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  std::vector<AudioSegmentRow> v;
  if (!db_) return v;
  Stmt s(db_, withPcm ? "SELECT seq,start_ms,samples,rate,sha,prev,pcm FROM audio WHERE start_ms<=? AND start_ms+samples*1000/rate>=? ORDER BY seq"
                      : "SELECT seq,start_ms,samples,rate,sha,prev FROM audio WHERE start_ms<=? AND start_ms+samples*1000/rate>=? ORDER BY seq");
  s.i64(1, toMs).i64(2, fromMs);
  while (s.step()) v.push_back(rowFrom(s, withPcm));
  return v;
}
std::vector<AudioSegmentRow> Store::allSegments(bool withPcm) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  std::vector<AudioSegmentRow> v;
  if (!db_) return v;
  Stmt s(db_, withPcm ? "SELECT seq,start_ms,samples,rate,sha,prev,pcm FROM audio ORDER BY seq"
                      : "SELECT seq,start_ms,samples,rate,sha,prev FROM audio ORDER BY seq");
  while (s.step()) v.push_back(rowFrom(s, withPcm));
  return v;
}
int64_t Store::audioBytes() {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return 0;
  Stmt s(db_, "SELECT COALESCE(SUM(samples),0)*2 FROM audio");
  return s.step() ? s.ci(0) : 0;
}

bool Store::insertArchiveSegment(const AudioSegmentRow& r, const int16_t* pcm, size_t n) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return false;
  {
    Stmt q(db_, "SELECT 1 FROM audio WHERE start_ms=?");
    q.i64(1, r.startMs);
    if (q.step()) return false;  // 本机现有录音里已经有这一段
  }
  Stmt s(db_, "INSERT OR IGNORE INTO audio_archive(start_ms,seq,samples,rate,sha,prev,pcm,imported) VALUES(?,?,?,?,?,?,?,?)");
  s.i64(1, r.startMs).i64(2, r.seq).i64(3, r.samples).i64(4, r.rate).text(5, r.sha).text(6, r.prev).blob(7, pcm, n * 2).i64(8, now_ms()).run();
  return sqlite3_changes(db_) > 0;
}
json Store::archiveSummary() {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return json::object();
  Stmt s(db_, "SELECT COUNT(*), COALESCE(SUM(samples),0), COALESCE(MIN(start_ms),0), COALESCE(MAX(start_ms),0) FROM audio_archive");
  if (!s.step()) return json::object();
  return {{"segments", s.ci(0)}, {"seconds", s.ci(1) / 16000}, {"from", s.ci(2)}, {"to", s.ci(3)}};
}

void Store::audit(const std::string& action, const json& meta) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  if (!db_) return;
  Stmt(db_, "INSERT INTO audit(at,action,meta) VALUES(?,?,?)").i64(1, now_ms()).text(2, action).text(3, dumps(meta)).run();
}
json Store::auditTail(int n) {
  std::lock_guard<std::recursive_mutex> g(mu_);
  json arr = json::array();
  if (!db_) return arr;
  Stmt s(db_, "SELECT at,action,meta FROM audit ORDER BY id DESC LIMIT ?");
  s.i64(1, n);
  while (s.step()) arr.push_back({{"at", s.ci(0)}, {"action", s.col(1)}, {"meta", json::parse(s.col(2), nullptr, false)}});
  return arr;
}

}  // namespace bei
