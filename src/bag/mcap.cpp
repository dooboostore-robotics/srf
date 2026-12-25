#include "srf/bag/mcap.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <set>
#include <stdexcept>

#ifdef SRF_BAG_HAS_ZSTD
#include <zstd.h>
#endif

#include "srf_engine/util/i18n.hpp"

namespace srf::bag {

namespace {

constexpr std::uint8_t kMagic[8] = {0x89, 'M', 'C', 'A', 'P', 0x30, '\r', '\n'};

constexpr std::uint8_t kHeader = 0x01;
constexpr std::uint8_t kFooter = 0x02;
constexpr std::uint8_t kSchema = 0x03;
constexpr std::uint8_t kChannel = 0x04;
constexpr std::uint8_t kMessage = 0x05;
constexpr std::uint8_t kChunk = 0x06;
constexpr std::uint8_t kStatistics = 0x0B;
constexpr std::uint8_t kDataEnd = 0x0F;

// ---- little-endian 쓰기 ----
void put_u16(std::vector<std::uint8_t>& out, std::uint16_t value) {
  out.push_back(static_cast<std::uint8_t>(value));
  out.push_back(static_cast<std::uint8_t>(value >> 8));
}
void put_u32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) {
    out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
  }
}
void put_u64(std::vector<std::uint8_t>& out, std::uint64_t value) {
  for (int i = 0; i < 8; ++i) {
    out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
  }
}
void put_string(std::vector<std::uint8_t>& out, const std::string& value) {
  put_u32(out, static_cast<std::uint32_t>(value.size()));
  out.insert(out.end(), value.begin(), value.end());
}
void put_map(std::vector<std::uint8_t>& out, const Metadata& map) {
  std::vector<std::uint8_t> entries;
  for (const auto& [key, value] : map) {
    put_string(entries, key);
    put_string(entries, value);
  }
  put_u32(out, static_cast<std::uint32_t>(entries.size()));
  out.insert(out.end(), entries.begin(), entries.end());
}

// ---- little-endian 읽기 ----
struct Cursor {
  const std::uint8_t* data;
  std::size_t size;
  std::size_t at = 0;
  bool ok = true;

  bool need(std::size_t n) {
    if (!ok || n > size - at) {
      ok = false;
    }
    return ok;
  }
  std::uint64_t uint(int bytes) {
    if (!need(static_cast<std::size_t>(bytes))) {
      return 0;
    }
    std::uint64_t value = 0;
    for (int i = 0; i < bytes; ++i) {
      value |= static_cast<std::uint64_t>(data[at + static_cast<std::size_t>(i)]) << (8 * i);
    }
    at += static_cast<std::size_t>(bytes);
    return value;
  }
  std::string string() {
    const auto length = static_cast<std::size_t>(uint(4));
    if (!need(length)) {
      return {};
    }
    std::string value(reinterpret_cast<const char*>(data + at), length);
    at += length;
    return value;
  }
  Metadata map() {
    const auto length = static_cast<std::size_t>(uint(4));
    Metadata result;
    if (!need(length)) {
      return result;
    }
    const std::size_t end = at + length;
    while (ok && at < end) {
      std::string key = string();
      result[std::move(key)] = string();
    }
    return result;
  }
};

void prefix_into(std::vector<std::uint8_t>& out, std::uint8_t opcode, std::uint64_t length) {
  out.push_back(opcode);
  put_u64(out, length);
}

}  // namespace

bool zstd_available() {
#ifdef SRF_BAG_HAS_ZSTD
  return true;
#else
  return false;
#endif
}

// ---------------------------------------------------------------------------
// Writer
// ---------------------------------------------------------------------------

Writer::Writer(const std::string& path, Compression compression, std::size_t chunk_size)
    : compression_(compression), chunk_size_(chunk_size) {
  if (compression_ == Compression::Zstd && !zstd_available()) {
    throw srf_engine::i18n::Error("bag: this build has no zstd. Install libzstd and build again.");
  }
  file_ = std::fopen(path.c_str(), "wbx");  // x: 있는 파일은 열지 않는다 (O_EXCL). 끊긴 녹화도 그대로 남는다
  if (file_ == nullptr && errno == EEXIST) {
    throw srf_engine::i18n::Error("bag: %s is already there, and a recording is not overwritten: choose another name", path.c_str());
  }
  if (file_ == nullptr) {
    throw srf_engine::i18n::Error("bag: cannot open the file: %s", path.c_str());
  }
  std::setvbuf(file_, nullptr, _IOFBF, 1 << 20);  // 1 MiB 버퍼: 작은 메시지를 모아 쓴다
  raw(kMagic, sizeof(kMagic));
  std::vector<std::uint8_t> header;
  put_string(header, "srf");             // profile
  put_string(header, "srf-bag/0.1");     // library
  record(kHeader, header);
}

Writer::~Writer() {
  try {
    close();
  } catch (...) {  // 쓰기 실패 (디스크가 찼다): 소멸자는 던지지 않는다
  }
}

void Writer::raw(const void* data, std::size_t size) {
  if (std::fwrite(data, 1, size, file_) != size) {
    throw srf_engine::i18n::Error("bag: cannot write to the file");
  }
  offset_ += size;
}

void Writer::emit(std::uint8_t opcode, const std::uint8_t* head, std::size_t head_size, const std::uint8_t* data,
                  std::size_t data_size) {
  if (compression_ == Compression::None) {
    std::uint8_t prefix[9];
    prefix[0] = opcode;
    const std::uint64_t length = head_size + data_size;
    for (int i = 0; i < 8; ++i) {
      prefix[1 + i] = static_cast<std::uint8_t>(length >> (8 * i));
    }
    raw(prefix, sizeof(prefix));
    raw(head, head_size);
    if (data_size > 0) {
      raw(data, data_size);
    }
    return;
  }
  prefix_into(chunk_, opcode, head_size + data_size);
  chunk_.insert(chunk_.end(), head, head + head_size);
  chunk_.insert(chunk_.end(), data, data + data_size);
  if (chunk_.size() >= chunk_size_) {
    flush_chunk();
  }
}

// 모아 둔 레코드를 zstd로 압축해 Chunk 레코드 하나로 쓴다.
void Writer::flush_chunk() {
  if (chunk_.empty()) {
    return;
  }
#ifdef SRF_BAG_HAS_ZSTD
  std::vector<std::uint8_t> compressed(ZSTD_compressBound(chunk_.size()));
  const std::size_t size = ZSTD_compress(compressed.data(), compressed.size(), chunk_.data(), chunk_.size(), 3);
  if (ZSTD_isError(size)) {
    throw srf_engine::i18n::Error("bag: zstd cannot compress: %s", ZSTD_getErrorName(size));
  }
  compressed.resize(size);
#else
  std::vector<std::uint8_t> compressed;
#endif
  std::vector<std::uint8_t> body;
  put_u64(body, chunk_has_message_ ? chunk_start_ : 0);
  put_u64(body, chunk_has_message_ ? chunk_end_ : 0);
  put_u64(body, chunk_.size());  // uncompressed_size
  put_u32(body, 0);              // uncompressed_crc: 계산 안 함
  put_string(body, "zstd");
  put_u64(body, compressed.size());
  body.insert(body.end(), compressed.begin(), compressed.end());
  record(kChunk, body);
  chunk_.clear();
  chunk_has_message_ = false;
  ++chunk_count_;
}

void Writer::record(std::uint8_t opcode, const std::vector<std::uint8_t>& body) {
  std::uint8_t prefix[9];
  prefix[0] = opcode;
  const std::uint64_t length = body.size();
  for (int i = 0; i < 8; ++i) {
    prefix[1 + i] = static_cast<std::uint8_t>(length >> (8 * i));
  }
  raw(prefix, sizeof(prefix));
  raw(body.data(), body.size());
}

std::vector<std::uint8_t> Writer::schema_body(const Schema& schema) const {
  std::vector<std::uint8_t> body;
  put_u16(body, schema.id);
  put_string(body, schema.name);
  put_string(body, schema.encoding);  // "srf": SRF 타입 이름이 곧 스키마다 (data 없음)
  put_u32(body, static_cast<std::uint32_t>(schema.data.size()));
  body.insert(body.end(), schema.data.begin(), schema.data.end());
  return body;
}

std::vector<std::uint8_t> Writer::channel_body(const Channel& channel) const {
  std::vector<std::uint8_t> body;
  put_u16(body, channel.id);
  put_u16(body, channel.schema_id);
  put_string(body, channel.topic);
  put_string(body, channel.message_encoding);
  put_map(body, channel.metadata);
  return body;
}

std::uint16_t Writer::add_channel(const std::string& topic, const std::string& type, const Metadata& metadata,
                                  const std::string& message_encoding, const std::string& schema_encoding,
                                  const std::string& schema_data) {
  auto schema = schemas_.find(type);
  if (schema == schemas_.end()) {
    const Schema created{static_cast<std::uint16_t>(schemas_.size() + 1), type, schema_encoding, schema_data};  // 0은 "스키마 없음"
    schema = schemas_.emplace(type, created).first;
    const auto body = schema_body(created);
    emit(kSchema, body.data(), body.size(), nullptr, 0);
  }
  Channel channel{static_cast<std::uint16_t>(channels_.size()), schema->second.id, topic, metadata, message_encoding};
  const auto body = channel_body(channel);
  emit(kChannel, body.data(), body.size(), nullptr, 0);
  channels_.push_back(std::move(channel));
  return channels_.back().id;
}

void Writer::write(std::uint16_t channel, std::uint64_t log_time_ns, std::uint64_t publish_time_ns,
                   const std::uint8_t* data, std::size_t size) {
  Channel& target = channels_.at(channel);
  scratch_.clear();
  put_u16(scratch_, channel);
  put_u32(scratch_, static_cast<std::uint32_t>(target.count));
  put_u64(scratch_, log_time_ns);
  put_u64(scratch_, publish_time_ns);
  if (compression_ != Compression::None) {
    chunk_start_ = chunk_has_message_ ? std::min(chunk_start_, log_time_ns) : log_time_ns;
    chunk_end_ = chunk_has_message_ ? std::max(chunk_end_, log_time_ns) : log_time_ns;
    chunk_has_message_ = true;
  }
  emit(kMessage, scratch_.data(), scratch_.size(), data, size);  // 압축 안 하면 본문은 복사 없이 바로 쓴다
  ++target.count;
  if (message_count_ == 0 || log_time_ns < start_time_) {
    start_time_ = log_time_ns;
  }
  end_time_ = std::max(end_time_, log_time_ns);
  ++message_count_;
}

void Writer::close() {
  if (file_ == nullptr) {
    return;
  }
  flush_chunk();
  record(kDataEnd, std::vector<std::uint8_t>(4, 0));  // data_section_crc = 0 (계산 안 함)
  const std::uint64_t summary_start = offset_;
  for (const auto& [type, schema] : schemas_) {
    (void)type;
    record(kSchema, schema_body(schema));
  }
  for (const auto& channel : channels_) {
    record(kChannel, channel_body(channel));
  }
  std::vector<std::uint8_t> statistics;
  put_u64(statistics, message_count_);
  put_u16(statistics, static_cast<std::uint16_t>(schemas_.size()));
  put_u32(statistics, static_cast<std::uint32_t>(channels_.size()));
  put_u32(statistics, 0);  // attachments
  put_u32(statistics, 0);  // metadata
  put_u32(statistics, chunk_count_);
  put_u64(statistics, start_time_);
  put_u64(statistics, end_time_);
  std::vector<std::uint8_t> counts;
  for (const auto& channel : channels_) {
    put_u16(counts, channel.id);
    put_u64(counts, channel.count);
  }
  put_u32(statistics, static_cast<std::uint32_t>(counts.size()));
  statistics.insert(statistics.end(), counts.begin(), counts.end());
  record(kStatistics, statistics);
  std::vector<std::uint8_t> footer;
  put_u64(footer, summary_start);
  put_u64(footer, 0);  // summary_offset_start: 없음
  put_u32(footer, 0);  // summary_crc: 계산 안 함
  record(kFooter, footer);
  raw(kMagic, sizeof(kMagic));
  const bool written = std::fclose(file_) == 0;  // 버퍼에 남은 것은 여기서 나간다: 디스크가 찬 것을 여기서야 알 수 있다
  file_ = nullptr;
  if (!written) throw srf_engine::i18n::Error("bag: cannot write to the file");
}

// ---------------------------------------------------------------------------
// Reader
// ---------------------------------------------------------------------------

Reader::Reader(const std::string& path) : file_(std::fopen(path.c_str(), "rb")) {
  if (file_ == nullptr) {
    throw srf_engine::i18n::Error("bag: cannot open the file: %s", path.c_str());
  }
  std::setvbuf(file_, nullptr, _IOFBF, 1 << 20);
  rewind();
}

Reader::~Reader() {
  if (file_ != nullptr) {
    std::fclose(file_);
  }
}

void Reader::rewind() {
  chunk_.clear();
  chunk_at_ = 0;
  std::fseek(file_, 0, SEEK_SET);
  std::uint8_t magic[8];
  if (std::fread(magic, 1, sizeof(magic), file_) != sizeof(magic) || std::memcmp(magic, kMagic, sizeof(magic)) != 0) {
    throw srf_engine::i18n::Error("bag: not an MCAP file");
  }
}

void Reader::open_chunk(const std::uint8_t* data, std::size_t size) {
  Cursor cursor{data, size};
  cursor.uint(8);  // message_start_time
  cursor.uint(8);  // message_end_time
  const auto uncompressed_size = static_cast<std::size_t>(cursor.uint(8));
  cursor.uint(4);  // uncompressed_crc
  const std::string compression = cursor.string();
  const auto records_size = static_cast<std::size_t>(cursor.uint(8));
  if (!cursor.need(records_size)) {
    return;
  }
  const std::uint8_t* records = data + cursor.at;
  chunk_at_ = 0;
  if (compression.empty()) {
    chunk_.assign(records, records + records_size);
    return;
  }
#ifdef SRF_BAG_HAS_ZSTD
  if (compression == "zstd") {
    chunk_.resize(uncompressed_size);
    const std::size_t out = ZSTD_decompress(chunk_.data(), chunk_.size(), records, records_size);
    if (ZSTD_isError(out)) {
      chunk_.clear();
      skipped_chunks_ = true;
      return;
    }
    chunk_.resize(out);
    return;
  }
#endif
  (void)uncompressed_size;
  chunk_.clear();
  skipped_chunks_ = true;  // 이 빌드로는 풀 수 없는 압축
}

bool Reader::handle(std::uint8_t opcode, const std::uint8_t* data, std::size_t size, Message& message) {
  Cursor cursor{data, size};
  if (opcode == kSchema) {
    const auto id = static_cast<std::uint16_t>(cursor.uint(2));
    schemas_[id] = cursor.string();
    return false;
  }
  if (opcode == kChannel) {
    Channel channel;
    channel.id = static_cast<std::uint16_t>(cursor.uint(2));
    const auto schema_id = static_cast<std::uint16_t>(cursor.uint(2));
    channel.topic = cursor.string();
    channel.message_encoding = cursor.string();
    channel.metadata = cursor.map();
    if (const auto schema = schemas_.find(schema_id); schema != schemas_.end()) {
      channel.type = schema->second;
    }
    if (cursor.ok) {
      channels_[channel.id] = std::move(channel);
    }
    return false;
  }
  if (opcode == kChunk) {
    open_chunk(data, size);
    return false;
  }
  if (opcode != kMessage) {
    return false;
  }
  const auto channel_id = static_cast<std::uint16_t>(cursor.uint(2));
  message.sequence = static_cast<std::uint32_t>(cursor.uint(4));
  message.log_time = cursor.uint(8);
  message.publish_time = cursor.uint(8);
  const auto channel = channels_.find(channel_id);
  if (!cursor.ok || channel == channels_.end()) {
    return false;
  }
  message.channel = &channel->second;
  message.data.assign(data + cursor.at, data + size);
  return true;
}

bool Reader::read_summary(Summary& out) {
  std::uint8_t tail[9 + 20 + 8];  // Footer 레코드 + 끝 magic
  if (std::fseek(file_, -static_cast<long>(sizeof(tail)), SEEK_END) != 0 || std::fread(tail, 1, sizeof(tail), file_) != sizeof(tail) ||
      tail[0] != kFooter || std::memcmp(tail + sizeof(tail) - sizeof(kMagic), kMagic, sizeof(kMagic)) != 0) return false;
  const std::uint64_t at = Cursor{tail + 9, 8}.uint(8);
  if (at == 0 || std::fseek(file_, static_cast<long>(at), SEEK_SET) != 0) return false;
  for (;;) {
    std::uint8_t prefix[9];
    if (std::fread(prefix, 1, sizeof(prefix), file_) != sizeof(prefix)) return false;
    const auto length = static_cast<std::size_t>(Cursor{prefix + 1, 8}.uint(8));
    if (prefix[0] == kFooter || length > (1U << 28)) return false;
    body_.resize(length);
    if (std::fread(body_.data(), 1, length, file_) != length) return false;
    Message unused;
    if (prefix[0] == kSchema || prefix[0] == kChannel) (void)handle(prefix[0], body_.data(), length, unused);
    if (prefix[0] != kStatistics) continue;
    Cursor cursor{body_.data(), length};
    out.messages = cursor.uint(8);
    cursor.at += 2 + 4 * 4;  // schema · channel · attachment · metadata · chunk 수
    out.start = cursor.uint(8);
    out.end = cursor.uint(8);
    const std::size_t counts_end = static_cast<std::size_t>(cursor.uint(4)) + cursor.at;
    while (cursor.ok && cursor.at < counts_end) {
      const auto id = static_cast<std::uint16_t>(cursor.uint(2));
      const std::uint64_t count = cursor.uint(8);
      if (const auto channel = channels_.find(id); count > 0 && channel != channels_.end()) out.channels.push_back(channel->second);
    }
    return cursor.ok;
  }
}

Summary summary_of(const std::string& path) {
  Reader reader(path);
  Summary out;
  if (reader.read_summary(out)) return out;
  out = {};
  reader.rewind();
  Message message;
  std::set<std::uint16_t> seen;
  while (reader.next(message)) {
    out.start = out.messages == 0 ? message.log_time : std::min(out.start, message.log_time);
    out.end = std::max(out.end, message.log_time);
    ++out.messages;
    if (seen.insert(message.channel->id).second) out.channels.push_back(*message.channel);
  }
  return out;
}

bool Reader::next(Message& message) {
  for (;;) {
    // 풀어 둔 청크 안의 레코드부터 읽는다.
    while (chunk_at_ < chunk_.size()) {
      Cursor cursor{chunk_.data(), chunk_.size(), chunk_at_};
      const auto opcode = static_cast<std::uint8_t>(cursor.uint(1));
      const auto length = static_cast<std::size_t>(cursor.uint(8));
      if (!cursor.need(length)) {
        chunk_.clear();
        chunk_at_ = 0;
        break;
      }
      chunk_at_ = cursor.at + length;
      if (handle(opcode, chunk_.data() + cursor.at, length, message)) {
        return true;
      }
    }
    chunk_.clear();
    chunk_at_ = 0;
    std::uint8_t prefix[9];
    if (std::fread(prefix, 1, sizeof(prefix), file_) != sizeof(prefix)) {
      return false;  // 파일이 잘렸다 (녹화 중 강제 종료): 읽은 데까지 쓴다
    }
    std::uint64_t length = 0;
    for (int i = 0; i < 8; ++i) {
      length |= static_cast<std::uint64_t>(prefix[1 + i]) << (8 * i);
    }
    const std::uint8_t opcode = prefix[0];
    if (opcode == kDataEnd || opcode == kFooter) {
      return false;
    }
    if (opcode != kSchema && opcode != kChannel && opcode != kMessage && opcode != kChunk) {
      if (std::fseek(file_, static_cast<long>(length), SEEK_CUR) != 0) {
        return false;
      }
      continue;
    }
    body_.resize(static_cast<std::size_t>(length));
    if (std::fread(body_.data(), 1, body_.size(), file_) != body_.size()) {
      return false;
    }
    if (handle(opcode, body_.data(), body_.size(), message)) {
      return true;
    }
  }
}

}  // namespace srf::bag
