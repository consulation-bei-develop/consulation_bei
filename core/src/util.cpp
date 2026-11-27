#include "util.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>

namespace fs = std::filesystem;

namespace bei {

int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string new_id(const char* prefix) {
  static std::atomic<uint32_t> counter{0};
  static thread_local std::mt19937_64 rng{std::random_device{}() ^ (uint64_t)now_ms()};
  char buf[64];
  std::snprintf(buf, sizeof buf, "%s%llx%04x%04x", prefix, (unsigned long long)(now_ms() & 0xffffffffffULL),
                (unsigned)(counter++ & 0xffff), (unsigned)(rng() & 0xffff));
  return buf;
}

std::string format_time(int64_t ms, const char* fmt) {
  std::time_t t = (std::time_t)(ms / 1000);
  std::tm tmv{};
#ifdef _WIN32
  localtime_s(&tmv, &t);
#else
  localtime_r(&t, &tmv);
#endif
  char buf[64];
  std::strftime(buf, sizeof buf, fmt, &tmv);
  return buf;
}

// ---------------- SHA-256 ----------------
static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
static inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

Sha256::Sha256() {
  const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                            0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::memcpy(h_, init, sizeof h_);
}
void Sha256::block(const uint8_t* p) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
  for (int i = 0; i < 64; i++) {
    uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    uint32_t ch = (e & f) ^ (~e & g);
    uint32_t t1 = h + S1 + ch + K[i] + w[i];
    uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
    uint32_t t2 = S0 + mj;
    h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
  }
  h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d; h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += h;
}
void Sha256::update(const void* data, size_t n) {
  const uint8_t* p = (const uint8_t*)data;
  len_ += n;
  while (n > 0) {
    size_t take = std::min(n, (size_t)64 - fill_);
    std::memcpy(buf_ + fill_, p, take);
    fill_ += take; p += take; n -= take;
    if (fill_ == 64) { block(buf_); fill_ = 0; }
  }
}
std::string Sha256::hex() {
  uint64_t bits = len_ * 8;
  uint8_t pad = 0x80;
  update(&pad, 1);
  uint8_t zero = 0;
  while (fill_ != 56) update(&zero, 1);
  uint8_t lenb[8];
  for (int i = 0; i < 8; i++) lenb[i] = (uint8_t)(bits >> (56 - 8 * i));
  update(lenb, 8);
  char out[65];
  for (int i = 0; i < 8; i++) std::snprintf(out + i * 8, 9, "%08x", h_[i]);
  return std::string(out, 64);
}
std::string sha256_hex(const void* data, size_t n) {
  Sha256 s;
  s.update(data, n);
  return s.hex();
}

// ---------------- UTF-8 ----------------
std::u32string utf8_to_u32(const std::string& s) {
  std::u32string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    unsigned char c = (unsigned char)s[i];
    char32_t cp;
    int len;
    if (c < 0x80) { cp = c; len = 1; }
    else if ((c >> 5) == 6) { cp = c & 0x1f; len = 2; }
    else if ((c >> 4) == 14) { cp = c & 0x0f; len = 3; }
    else if ((c >> 3) == 30) { cp = c & 0x07; len = 4; }
    else { out.push_back(0xfffd); i++; continue; }
    if (i + len > s.size()) { out.push_back(0xfffd); break; }
    for (int k = 1; k < len; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3f);
    out.push_back(cp);
    i += len;
  }
  return out;
}
std::string u32_to_utf8(const std::u32string& s) {
  std::string out;
  for (char32_t c : s) {
    if (c < 0x80) out.push_back((char)c);
    else if (c < 0x800) { out.push_back((char)(0xc0 | (c >> 6))); out.push_back((char)(0x80 | (c & 0x3f))); }
    else if (c < 0x10000) {
      out.push_back((char)(0xe0 | (c >> 12))); out.push_back((char)(0x80 | ((c >> 6) & 0x3f)));
      out.push_back((char)(0x80 | (c & 0x3f)));
    } else {
      out.push_back((char)(0xf0 | (c >> 18))); out.push_back((char)(0x80 | ((c >> 12) & 0x3f)));
      out.push_back((char)(0x80 | ((c >> 6) & 0x3f))); out.push_back((char)(0x80 | (c & 0x3f)));
    }
  }
  return out;
}
size_t utf8_length(const std::string& s) {
  size_t n = 0;
  for (unsigned char c : s) if ((c & 0xc0) != 0x80) n++;
  return n;
}
bool is_cjk(char32_t c) { return (c >= 0x4e00 && c <= 0x9fff) || (c >= 0x3400 && c <= 0x4dbf); }

bool asrWindowShouldClose(int lengthMs, float recentRms, float peakRms) {
  if (lengthMs >= 2250) return true;
  return lengthMs >= 2250 - 224 && peakRms > 0.02f && recentRms < peakRms * 0.35f && recentRms < 0.03f;
}

std::pair<std::string, std::string> splitReviewText(const std::string& first, const std::string& second, const std::string& review) {
  auto left = utf8_to_u32(first), right = utf8_to_u32(second), text = utf8_to_u32(review);
  if (left.empty() || right.empty() || text.size() < 2 || text.size() > 256 || left.size() + right.size() > 256) return {};
  auto lower = [](char32_t c) { return c >= U'A' && c <= U'Z' ? c + (U'a' - U'A') : c; };
  auto word = [&](char32_t c) { c = lower(c); return (c >= U'a' && c <= U'z') || (c >= U'0' && c <= U'9'); };
  auto prefixEdits = [&](const std::u32string& draft, const std::u32string& target) {
    std::vector<int> cost(target.size() + 1);
    for (size_t i = 0; i < cost.size(); ++i) cost[i] = (int)i;
    for (char32_t c : draft) {
      int diagonal = cost[0]++;
      for (size_t i = 1; i < cost.size(); ++i) {
        int above = cost[i];
        cost[i] = std::min({above + 1, cost[i - 1] + 1, diagonal + (lower(c) != lower(target[i - 1]))});
        diagonal = above;
      }
    }
    return cost;
  };
  auto front = prefixEdits(left, text);
  auto back = prefixEdits({right.rbegin(), right.rend()}, {text.rbegin(), text.rend()});
  int expected = (int)(text.size() * left.size() / (left.size() + right.size()));
  std::pair<int, int> best = {1000, 1000};
  size_t cut = 0;
  for (size_t i = 1; i < text.size(); ++i) {
    if (word(text[i - 1]) && word(text[i])) continue;
    std::pair<int, int> score = {front[i] + back[text.size() - i], std::abs((int)i - expected)};
    if (score < best) { best = score; cut = i; }
  }
  if (!cut || best.first * 4 > (int)std::max(left.size() + right.size(), text.size()) * 3) return {};
  return {u32_to_utf8(text.substr(0, cut)), u32_to_utf8(text.substr(cut))};
}

std::vector<std::string> literalKeywords(const std::string& text) {
  std::vector<std::string> out;
  if (text.find("听不清") != std::string::npos || text.find("？") != std::string::npos || text.find('?') != std::string::npos) return out;
  static const char* terms[] = {"呼吸困难", "意识不清", "胸口痛", "胸痛", "胸闷", "头痛", "头昏", "头晕", "腹痛", "腹泻", "发热",
                                "发烧", "咳嗽", "咳痰", "气促", "气短", "心悸", "心慌", "恶心", "呕吐", "乏力", "晕厥", "出血",
                                "水肿", "皮疹", "抽搐", "高血压", "糖尿病", "冠心病", "过敏", "出汗"};
  auto add = [&](const std::string& s) {
    if (s.empty()) return;
    for (auto& e : out) if (e == s || e.find(s) != std::string::npos) return;
    for (auto it = out.begin(); it != out.end();) {
      if (s.find(*it) != std::string::npos) it = out.erase(it);
      else ++it;
    }
    out.push_back(s);
  };
  for (const char* t : terms) if (text.find(t) != std::string::npos) add(t);
  std::u32string u = utf8_to_u32(text);
  const std::u32string units[] = {U"小时", U"分钟", U"天", U"周"};
  auto isNum = [](char32_t c) {
    return (c >= U'0' && c <= U'9') || std::u32string(U"零一二两三四五六七八九十半个").find(c) != std::u32string::npos;
  };
  for (auto& unit : units) {
    size_t pos = 0;
    while ((pos = u.find(unit, pos)) != std::u32string::npos) {
      size_t i = pos;
      while (i > 0 && isNum(u[i - 1]) && pos - i < 6) i--;
      if (i < pos) add(u32_to_utf8(u.substr(i, pos - i + unit.size())));
      pos += unit.size();
    }
  }
  for (size_t i = 0; i < u.size();) {
    if (!((u[i] >= U'A' && u[i] <= U'Z') || (u[i] >= U'a' && u[i] <= U'z'))) { i++; continue; }
    size_t j = i;
    bool digit = false, upper = false;
    while (j < u.size() && ((u[j] >= U'A' && u[j] <= U'Z') || (u[j] >= U'a' && u[j] <= U'z') || (u[j] >= U'0' && u[j] <= U'9'))) {
      if (u[j] >= U'0' && u[j] <= U'9') digit = true;
      if (u[j] >= U'A' && u[j] <= U'Z') upper = true;
      j++;
    }
    size_t n = j - i;
    if (digit || (upper && n >= 2 && n <= 8)) add(u32_to_utf8(u.substr(i, n)));
    i = j;
  }
  return out;
}

void debug_log(const char* location, const char* message, const json& data, const char* hypothesisId) {
  // #region agent log
  json line = {{"sessionId", "d5aa6a"}, {"timestamp", now_ms()}, {"location", location}, {"message", message},
               {"data", data}, {"hypothesisId", hypothesisId}, {"runId", "post-fix"}};
  std::string s = line.dump() + "\n";
  const char* paths[] = {"h:\\.cursor\\debug-d5aa6a.log", "/data/data/com.consulationbei.app/files/debug-d5aa6a.log"};
  for (const char* p : paths) {
    FILE* f = std::fopen(p, "ab");
    if (!f) continue;
    std::fwrite(s.data(), 1, s.size(), f);
    std::fclose(f);
  }
  // #endregion
}

// ---------------- 去标识化 ----------------
static bool is_digit(char32_t c) { return c >= U'0' && c <= U'9'; }
static bool starts_with_at(const std::u32string& s, size_t i, const std::u32string& w) {
  return s.compare(i, w.size(), w) == 0;
}

static std::u32string deid_u32(const std::u32string& in, int& replaced) {
  static const std::u32string kId = U"[证件号]", kPhone = U"[电话]", kName = U"[姓名]", kAddr = U"[住址]";
  static const std::vector<std::u32string> nameMarks = {U"我叫", U"他叫", U"她叫", U"名字叫", U"名字是", U"姓名：", U"姓名:", U"姓名是", U"叫做",
                                                       U"病人叫", U"患者叫", U"本人叫"};
  static const std::vector<std::u32string> surnameMarks = {U"我姓", U"他姓", U"她姓", U"本人姓", U"病人姓", U"患者姓"};
  static const std::vector<std::u32string> addrMarks = {U"住在", U"家住", U"住址：", U"住址:", U"住址是", U"地址是", U"地址："};
  std::u32string out;
  size_t i = 0;
  while (i < in.size()) {
    // 连续数字串：18 位证件号（末位可为 X）、11 位 1 开头手机号、0 开头 10–12 位座机
    if (is_digit(in[i]) && (i == 0 || !is_digit(in[i - 1]))) {
      size_t j = i;
      while (j < in.size() && (is_digit(in[j]) || in[j] == U'-' || in[j] == U' ')) j++;
      std::u32string digits;
      for (size_t k = i; k < j; k++) if (is_digit(in[k])) digits.push_back(in[k]);
      bool idx = (digits.size() == 17 && j < in.size() && (in[j] == U'X' || in[j] == U'x'));
      if (digits.size() == 18 || idx) {
        out += kId; replaced++; i = idx ? j + 1 : j; continue;
      }
      if (digits.size() == 11 && digits[0] == U'1' && digits[1] >= U'3') { out += kPhone; replaced++; i = j; continue; }
      if (digits.size() >= 10 && digits.size() <= 12 && digits[0] == U'0') { out += kPhone; replaced++; i = j; continue; }
      out.append(in, i, j - i);
      i = j;
      continue;
    }
    bool hit = false;
    for (auto& m : nameMarks) {
      if (starts_with_at(in, i, m)) {
        size_t j = i + m.size(), k = j;
        while (k < in.size() && k - j < 3 && is_cjk(in[k])) k++;
        if (k - j >= 2) { out += m; out += kName; replaced++; i = k; hit = true; }
        break;
      }
    }
    if (hit) continue;
    for (auto& m : surnameMarks) {  // “我姓张”：只换掉姓
      if (starts_with_at(in, i, m) && i + m.size() < in.size() && is_cjk(in[i + m.size()])) {
        out += m; out += U"[姓]"; replaced++; i += m.size() + 1; hit = true;
        break;
      }
    }
    if (hit) continue;
    for (auto& m : addrMarks) {
      if (starts_with_at(in, i, m)) {
        size_t j = i + m.size(), k = j;
        while (k < in.size() && k - j < 20 && (is_cjk(in[k]) || is_digit(in[k]) || in[k] == U'-' || in[k] == U'号')) k++;
        if (k - j >= 3) { out += m; out += kAddr; replaced++; i = k; hit = true; }
        break;
      }
    }
    if (hit) continue;
    out.push_back(in[i]);
    i++;
  }
  return out;
}

std::string deidentify(const std::string& text, int* replaced) {
  int n = 0;
  auto out = u32_to_utf8(deid_u32(utf8_to_u32(text), n));
  if (replaced) *replaced = n;
  return out;
}
bool contains_pii(const std::string& text) {
  int n = 0;
  deidentify(text, &n);
  return n > 0;
}

// ---------------- HMAC / ChaCha20 ----------------
static void sha256_raw(const void* d, size_t n, uint8_t out[32]) {
  std::string h = sha256_hex(d, n);
  for (int i = 0; i < 32; i++) out[i] = (uint8_t)std::stoi(h.substr(i * 2, 2), nullptr, 16);
}
std::vector<uint8_t> hmac_sha256(const std::vector<uint8_t>& key, const std::string& msg) {
  uint8_t k[64] = {0};
  if (key.size() > 64) sha256_raw(key.data(), key.size(), k);
  else std::memcpy(k, key.data(), key.size());
  std::vector<uint8_t> in(64 + msg.size()), out(64 + 32);
  for (int i = 0; i < 64; i++) { in[i] = k[i] ^ 0x36; out[i] = k[i] ^ 0x5c; }
  std::memcpy(in.data() + 64, msg.data(), msg.size());
  sha256_raw(in.data(), in.size(), out.data() + 64);
  std::vector<uint8_t> r(32);
  sha256_raw(out.data(), out.size(), r.data());
  return r;
}
static inline uint32_t rotl(uint32_t v, int c) { return (v << c) | (v >> (32 - c)); }
#define QR(a, b, c, d) a += b; d ^= a; d = rotl(d, 16); c += d; b ^= c; b = rotl(b, 12); a += b; d ^= a; d = rotl(d, 8); c += d; b ^= c; b = rotl(b, 7);
void chacha20_xor(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, uint8_t* data, size_t n) {
  auto le = [](const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; };
  uint32_t st[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
  for (int i = 0; i < 8; i++) st[4 + i] = le(key + i * 4);
  st[12] = counter;
  for (int i = 0; i < 3; i++) st[13 + i] = le(nonce + i * 4);
  uint8_t ks[64];
  for (size_t off = 0; off < n; off += 64) {
    uint32_t x[16];
    std::memcpy(x, st, sizeof x);
    for (int i = 0; i < 10; i++) {
      QR(x[0], x[4], x[8], x[12]) QR(x[1], x[5], x[9], x[13]) QR(x[2], x[6], x[10], x[14]) QR(x[3], x[7], x[11], x[15])
      QR(x[0], x[5], x[10], x[15]) QR(x[1], x[6], x[11], x[12]) QR(x[2], x[7], x[8], x[13]) QR(x[3], x[4], x[9], x[14])
    }
    for (int i = 0; i < 16; i++) {
      uint32_t v = x[i] + st[i];
      ks[i * 4] = (uint8_t)v; ks[i * 4 + 1] = (uint8_t)(v >> 8); ks[i * 4 + 2] = (uint8_t)(v >> 16); ks[i * 4 + 3] = (uint8_t)(v >> 24);
    }
    size_t m = std::min((size_t)64, n - off);
    for (size_t i = 0; i < m; i++) data[off + i] ^= ks[i];
    st[12]++;
  }
}
#undef QR
std::vector<uint8_t> from_hex(const std::string& h) {
  std::vector<uint8_t> out;
  for (size_t i = 0; i + 1 < h.size(); i += 2) out.push_back((uint8_t)std::stoi(h.substr(i, 2), nullptr, 16));
  return out;
}
std::string to_hex(const uint8_t* p, size_t n) {
  static const char* hx = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; i++) { s += hx[p[i] >> 4]; s += hx[p[i] & 15]; }
  return s;
}

// ---------------- base64 / 文件 ----------------
std::string base64_encode(const std::vector<uint8_t>& d) {
  static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((d.size() + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < d.size(); i += 3) {
    uint32_t v = d[i] << 16 | d[i + 1] << 8 | d[i + 2];
    out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += t[v & 63];
  }
  if (i + 1 == d.size()) {
    uint32_t v = d[i] << 16;
    out += t[v >> 18]; out += t[(v >> 12) & 63]; out += "==";
  } else if (i + 2 == d.size()) {
    uint32_t v = d[i] << 16 | d[i + 1] << 8;
    out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += '=';
  }
  return out;
}
static fs::path u8path(const std::string& p) {
#if defined(__cpp_char8_t)
  return fs::path(std::u8string(p.begin(), p.end()));
#else
  return fs::u8path(p);
#endif
}
bool read_file(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(u8path(path), std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}
bool read_text(const std::string& path, std::string& out) {
  std::vector<uint8_t> b;
  if (!read_file(path, b)) return false;
  out.assign(b.begin(), b.end());
  return true;
}
bool write_file(const std::string& path, const void* data, size_t n) {
  std::ofstream f(u8path(path), std::ios::binary | std::ios::trunc);
  if (!f) return false;
  f.write((const char*)data, (std::streamsize)n);
  return (bool)f;
}
bool make_dirs(const std::string& path) {
  std::error_code ec;
  fs::create_directories(u8path(path), ec);
  return !ec;
}
int64_t dir_size(const std::string& path) {
  std::error_code ec;
  int64_t total = 0;
  if (!fs::exists(u8path(path), ec)) return 0;
  for (auto& e : fs::recursive_directory_iterator(u8path(path), ec)) {
    if (e.is_regular_file(ec)) total += (int64_t)e.file_size(ec);
  }
  return total;
}
bool remove_file(const std::string& path) {
  std::error_code ec;
  return fs::remove(u8path(path), ec);
}
std::string join_path(const std::string& a, const std::string& b) {
  if (a.empty()) return b;
  char last = a.back();
  return (last == '/' || last == '\\') ? a + b : a + "/" + b;
}
std::string html_escape(const std::string& s) {
  std::string o;
  for (char c : s) {
    switch (c) {
      case '&': o += "&amp;"; break;
      case '<': o += "&lt;"; break;
      case '>': o += "&gt;"; break;
      case '"': o += "&quot;"; break;
      case '\'': o += "&#39;"; break;
      default: o += c;
    }
  }
  return o;
}
std::vector<uint8_t> make_wav(const int16_t* pcm, size_t samples, int rate) {
  std::vector<uint8_t> w(44 + samples * 2);
  auto put32 = [&](size_t o, uint32_t v) { for (int i = 0; i < 4; i++) w[o + i] = (uint8_t)(v >> (8 * i)); };
  auto put16 = [&](size_t o, uint16_t v) { w[o] = (uint8_t)v; w[o + 1] = (uint8_t)(v >> 8); };
  std::memcpy(&w[0], "RIFF", 4); put32(4, (uint32_t)(36 + samples * 2)); std::memcpy(&w[8], "WAVE", 4);
  std::memcpy(&w[12], "fmt ", 4); put32(16, 16); put16(20, 1); put16(22, 1); put32(24, (uint32_t)rate);
  put32(28, (uint32_t)rate * 2); put16(32, 2); put16(34, 16);
  std::memcpy(&w[36], "data", 4); put32(40, (uint32_t)(samples * 2));
  if (samples) std::memcpy(&w[44], pcm, samples * 2);
  return w;
}

}  // namespace bei
