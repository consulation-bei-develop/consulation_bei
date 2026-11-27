#include "evidence.hpp"

#include <algorithm>
#include <cstring>

namespace bei {

std::string Evidence::chainHash(const std::string& prev, int64_t seq, int64_t startMs, int rate, const int16_t* pcm, size_t n) {
  Sha256 h;
  h.update(prev.data(), prev.size());
  std::string meta = std::to_string(seq) + "|" + std::to_string(startMs) + "|" + std::to_string(rate) + "|" + std::to_string(n);
  h.update(meta.data(), meta.size());
  h.update(pcm, n * sizeof(int16_t));
  return h.hex();
}

Evidence::~Evidence() {
  if (journal_) std::fclose(journal_);
}

void Evidence::setJournal(const std::string& path) {
  std::lock_guard<std::mutex> g(mu_);
  journalPath_ = path;
}

void Evidence::journalReset() {
  if (journalPath_.empty()) return;
  if (journal_) std::fclose(journal_);
  journal_ = std::fopen(journalPath_.c_str(), "wb");  // 清空
  if (journal_) { std::fclose(journal_); journal_ = nullptr; }
}

int64_t Evidence::recover() {
  std::lock_guard<std::mutex> g(mu_);
  if (journalPath_.empty()) return 0;
  std::vector<uint8_t> b;
  if (!read_file(journalPath_, b) || b.size() <= 8) return 0;
  int64_t start = 0;
  std::memcpy(&start, b.data(), 8);
  size_t n = (b.size() - 8) / 2;
  buf_.assign((const int16_t*)(b.data() + 8), (const int16_t*)(b.data() + 8) + n);
  bufStartMs_ = start;
  insertBuffered();
  buf_.clear();
  journalReset();
  return start + (int64_t)n * 1000 / kRate;
}

void Evidence::insertBuffered() {
  AudioSegmentRow last, row;
  bool has = store_.lastSegment(last);
  row.seq = has ? last.seq + 1 : 1;
  row.prev = has ? last.sha : std::string(64, '0');
  row.startMs = bufStartMs_;
  row.samples = (int64_t)buf_.size();
  row.rate = kRate;
  row.sha = chainHash(row.prev, row.seq, row.startMs, row.rate, buf_.data(), buf_.size());
  store_.insertSegment(row, buf_.data(), buf_.size());
  if (onSegment) onSegment(row, buf_.data(), buf_.size());
}

void Evidence::append(const int16_t* pcm, size_t n, int rate, int64_t chunkStartMs) {
  std::lock_guard<std::mutex> g(mu_);
  (void)rate;  // 腿按 16 kHz 采集（AR-58）
  if (buf_.empty()) bufStartMs_ = chunkStartMs;
  size_t off = 0;
  while (off < n) {
    size_t take = std::min(n - off, kSegmentSamples - buf_.size());
    if (!journalPath_.empty()) {
      if (!journal_) {
        journal_ = std::fopen(journalPath_.c_str(), "ab");
        if (journal_ && std::ftell(journal_) == 0 && buf_.empty()) std::fwrite(&bufStartMs_, 8, 1, journal_);
      }
      if (journal_) { std::fwrite(pcm + off, 2, take, journal_); std::fflush(journal_); }
    }
    buf_.insert(buf_.end(), pcm + off, pcm + off + take);
    off += take;
    if (buf_.size() >= kSegmentSamples) {
      AudioSegmentRow last, row;
      bool has = store_.lastSegment(last);
      row.seq = has ? last.seq + 1 : 1;
      row.prev = has ? last.sha : std::string(64, '0');
      row.startMs = bufStartMs_;
      row.samples = (int64_t)buf_.size();
      row.rate = kRate;
      row.sha = chainHash(row.prev, row.seq, row.startMs, row.rate, buf_.data(), buf_.size());
      store_.insertSegment(row, buf_.data(), buf_.size());
      if (onSegment) onSegment(row, buf_.data(), buf_.size());
      bufStartMs_ += row.samples * 1000 / kRate;
      buf_.clear();
      journalReset();
    }
  }
  lastSampleMs_ = chunkStartMs + (int64_t)n * 1000 / kRate;
}

void Evidence::seal() {
  std::lock_guard<std::mutex> g(mu_);
  if (buf_.empty()) return;
  AudioSegmentRow last, row;
  bool has = store_.lastSegment(last);
  row.seq = has ? last.seq + 1 : 1;
  row.prev = has ? last.sha : std::string(64, '0');
  row.startMs = bufStartMs_;
  row.samples = (int64_t)buf_.size();
  row.rate = kRate;
  row.sha = chainHash(row.prev, row.seq, row.startMs, row.rate, buf_.data(), buf_.size());
  store_.insertSegment(row, buf_.data(), buf_.size());
  if (onSegment) onSegment(row, buf_.data(), buf_.size());
  buf_.clear();
  journalReset();
}

int64_t Evidence::clockMs() const {
  std::lock_guard<std::mutex> g(mu_);
  return lastSampleMs_;
}

json Evidence::verify() {
  auto segs = store_.allSegments(true);
  std::string prev(64, '0');
  json bad = json::array();
  int64_t seconds = 0;
  for (auto& s : segs) {
    std::string h = chainHash(s.prev, s.seq, s.startMs, s.rate, s.pcm.data(), s.pcm.size());
    if (s.prev != prev || h != s.sha) bad.push_back(s.seq);
    prev = s.sha;
    seconds += s.samples / std::max(1, s.rate);
  }
  return {{"segments", segs.size()}, {"seconds", seconds}, {"ok", bad.empty()}, {"badSegments", bad},
          {"head", prev}};
}

json Evidence::manifest(const json& ranges) {
  json segs = json::array();
  Sha256 all;
  for (auto& r : ranges) {
    for (auto& s : store_.segmentsBetween(r.value("from", (int64_t)0), r.value("to", (int64_t)0), false)) {
      segs.push_back({{"seq", s.seq}, {"startMs", s.startMs}, {"samples", s.samples}, {"sha256", s.sha}, {"prev", s.prev}});
      all.update(s.sha.data(), s.sha.size());
    }
  }
  return {{"ranges", ranges}, {"segments", segs}, {"manifestSha256", all.hex()}, {"createdAt", now_ms()}};
}

bool Evidence::clip(int64_t fromMs, int64_t toMs, std::vector<int16_t>& out, int& rate, bool preserveTimeline) {
  out.clear();
  rate = kRate;
  if (toMs <= fromMs) return false;
  // 先看还没封存的缓冲区，再查数据库
  std::vector<AudioSegmentRow> segs = store_.segmentsBetween(fromMs, toMs, true);
  {
    std::lock_guard<std::mutex> g(mu_);
    if (!buf_.empty()) {
      AudioSegmentRow r;
      r.startMs = bufStartMs_;
      r.samples = (int64_t)buf_.size();
      r.rate = kRate;
      r.pcm = buf_;
      segs.push_back(std::move(r));
    }
  }
  bool hasSamples = false;
  for (auto& s : segs) {
    int64_t segEnd = s.startMs + s.samples * 1000 / kRate;
    int64_t a = std::max(fromMs, s.startMs), b = std::min(toMs, segEnd);
    if (b <= a) continue;
    size_t i0 = (size_t)((a - s.startMs) * kRate / 1000), i1 = (size_t)((b - s.startMs) * kRate / 1000);
    i1 = std::min(i1, s.pcm.size());
    if (i0 >= i1) continue;
    if (preserveTimeline) {
      if (!hasSamples) out.resize((size_t)((toMs - fromMs) * kRate / 1000));
      size_t offset = (size_t)((a - fromMs) * kRate / 1000);
      std::copy_n(s.pcm.begin() + i0, i1 - i0, out.begin() + offset);
    } else {
      out.insert(out.end(), s.pcm.begin() + i0, s.pcm.begin() + i1);
    }
    hasSamples = true;
  }
  return hasSamples;
}

}  // namespace bei
