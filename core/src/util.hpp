// 主干通用工具：时间、编号、SHA-256、UTF-8、去标识化（AG-10）、文件
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace bei {
using json = nlohmann::json;

// 输出 JSON 时把非法 UTF-8 替换掉，避免识别结果里的半个字导致异常
inline std::string dumps(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

int64_t now_ms();
std::string new_id(const char* prefix);
std::string format_time(int64_t ms, const char* fmt = "%Y-%m-%d %H:%M");

// SHA-256（RE-4 哈希链）
std::string sha256_hex(const void* data, size_t n);
struct Sha256 {
  Sha256();
  void update(const void* data, size_t n);
  std::string hex();
 private:
  void block(const uint8_t* p);
  uint32_t h_[8];
  uint8_t buf_[64];
  uint64_t len_ = 0;
  size_t fill_ = 0;
};

// UTF-8
std::u32string utf8_to_u32(const std::string& s);
std::string u32_to_utf8(const std::u32string& s);
size_t utf8_length(const std::string& s);
bool is_cjk(char32_t c);
// DA-42：识别窗。2250 ms 必须收口；最后 224 ms 里出现能量谷可以提前收口
bool asrWindowShouldClose(int lengthMs, float recentRms, float peakRms);
std::pair<std::string, std::string> splitReviewText(const std::string& first, const std::string& second, const std::string& review);
// DA-43：从一句转写里按字面抽出可点选的临床候选。问句和听不清返回空
std::vector<std::string> literalKeywords(const std::string& text);
// 调试会话日志（只记数量，不记转录原文）
void debug_log(const char* location, const char* message, const json& data, const char* hypothesisId);

// 去标识化：证件号、手机号、座机、姓名提示语后的姓名、住址提示语后的地址（AG-10、AG-18）
std::string deidentify(const std::string& text, int* replaced = nullptr);
// 记忆文件写入前的拦截（MB-17、MB-23）：发现可识别个人的信息返回 true
bool contains_pii(const std::string& text);

// 录音存档加密（RE-25）：HMAC-SHA256 派生密钥，ChaCha20（RFC 8439）加解密；完整性靠存档里的哈希链
std::vector<uint8_t> hmac_sha256(const std::vector<uint8_t>& key, const std::string& msg);
void chacha20_xor(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, uint8_t* data, size_t n);
std::vector<uint8_t> from_hex(const std::string& h);
std::string to_hex(const uint8_t* p, size_t n);

std::string base64_encode(const std::vector<uint8_t>& data);
bool read_file(const std::string& path, std::vector<uint8_t>& out);
bool read_text(const std::string& path, std::string& out);
bool write_file(const std::string& path, const void* data, size_t n);
bool make_dirs(const std::string& path);
int64_t dir_size(const std::string& path);
bool remove_file(const std::string& path);
std::string join_path(const std::string& a, const std::string& b);
std::string html_escape(const std::string& s);
std::vector<uint8_t> make_wav(const int16_t* pcm, size_t samples, int rate);

}  // namespace bei
