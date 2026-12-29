#include "srf/bag/mcap.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <stdexcept>

#ifdef SRF_BAG_HAS_ZSTD
#include <zstd.h>
#endif

#include "srf_engine/util/i18n/error.hpp"

namespace srf::bag {

namespace {

constexpr std::uint8_t kMagic[8] = {0x89, 'M', 'C', 'A', 'P', 0x30, '\r', '\n'};

constexpr std::uint8_t kHeader = 0x01;
constexpr std::uint8_t kFooter = 0x02;
constexpr std::uint8_t kSchema = 0x03;
constexpr std::uint8_t kChannel = 0x04;
constexpr std::uint8_t kMessage = 0x05;
constexpr std::uint8_t kChunk = 0x06;
constexpr std::uint8_t kMessageIndex = 0x07;
constexpr std::uint8_t kChunkIndex = 0x08;
constexpr std::uint8_t kStatistics = 0x0B;
constexpr std::uint8_t kMetadata = 0x0C;
constexpr std::uint8_t kMetadataIndex = 0x0D;
constexpr std::uint8_t kDataEnd = 0x0F;
constexpr std::size_t kChunkSize = 1 << 20;
constexpr const char* kLibrary = "srf-bag/0.2";  // 0.2 부터 청크 · 색인이 있고, Recorder 가 1초마다 디스크로 내려보낸다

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

// 전원이 끊겨도 남게 내려보낸다
bool to_disk(int file) {
#ifdef __APPLE__
  return ::fsync(file) == 0;
#else
  return ::fdatasync(file) == 0;
#endif
}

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

Writer::Writer(const std::string& path, Compression compression) : compression_(compression) {
  if (compression_ == Compression::Zstd && !zstd_available()) {
    throw srf_engine::i18n::Error("srf.mcap.bag_this_build_has_no");
  }
  file_ = std::fopen(path.c_str(), "wbx");  // x: 있는 파일은 열지 않는다 (O_EXCL). 끊긴 녹화도 그대로 남는다
  if (file_ == nullptr && errno == EEXIST) {
    throw srf_engine::i18n::Error("srf.common.bag_is_already_there_and", path.c_str());
  }
  if (file_ == nullptr) {
    throw srf_engine::i18n::Error("srf.mcap.bag_cannot_open_the_file", path.c_str());
  }
  raw(kMagic, sizeof(kMagic));
  std::vector<std::uint8_t> header;
  put_string(header, "srf");             // profile
  put_string(header, kLibrary);
  record(kHeader, header);
  sync();
  const auto folder = std::filesystem::absolute(path).parent_path();  // 새 파일의 이름도 디스크에 남게
  if (const int opened = ::open(folder.c_str(), O_RDONLY | O_CLOEXEC); opened >= 0) {
    (void)::fsync(opened);
    ::close(opened);
  }
}

Writer::~Writer() {
  try {
    close();
  } catch (...) {  // 쓰기 실패 (디스크가 찼다): 소멸자는 던지지 않는다
  }
}

void Writer::raw(const void* data, std::size_t size) {
  if (std::fwrite(data, 1, size, file_) != size) {
    failed_ = true;
    throw srf_engine::i18n::Error("srf.mcap.bag_cannot_write_to_the_2", std::strerror(errno));
  }
  offset_ += size;
}

void Writer::emit(std::uint8_t opcode, const std::uint8_t* head, std::size_t head_size, const std::uint8_t* data,
                  std::size_t data_size) {
  prefix_into(chunk_, opcode, head_size + data_size);
  chunk_.insert(chunk_.end(), head, head + head_size);
  chunk_.insert(chunk_.end(), data, data + data_size);
  if (chunk_.size() >= kChunkSize) {
    flush_chunk();
  }
}

// 모아 둔 레코드를 Chunk 레코드 하나로 쓰고 (zstd 면 압축해서), 그 뒤에 채널마다의 MessageIndex 를 쓴다.
void Writer::flush_chunk() {
  if (chunk_.empty()) {
    return;
  }
  std::vector<std::uint8_t> compressed;
#ifdef SRF_BAG_HAS_ZSTD
  if (compression_ == Compression::Zstd) {
    compressed.resize(ZSTD_compressBound(chunk_.size()));
    const std::size_t size = ZSTD_compress(compressed.data(), compressed.size(), chunk_.data(), chunk_.size(), 3);
    if (ZSTD_isError(size)) {
      throw srf_engine::i18n::Error("srf.mcap.bag_zstd_cannot_compress", ZSTD_getErrorName(size));
    }
    compressed.resize(size);
  }
#endif
  const std::string compression = compression_ == Compression::Zstd ? "zstd" : "";
  const auto& records = compression_ == Compression::Zstd ? compressed : chunk_;
  std::vector<std::uint8_t> body;
  put_u64(body, chunk_has_message_ ? chunk_start_ : 0);
  put_u64(body, chunk_has_message_ ? chunk_end_ : 0);
  put_u64(body, chunk_.size());  // uncompressed_size
  put_u32(body, 0);              // uncompressed_crc: 계산 안 함
  put_string(body, compression);
  put_u64(body, records.size());
  const std::uint64_t chunk_at = offset_;
  std::vector<std::uint8_t> prefix;
  prefix_into(prefix, kChunk, body.size() + records.size());
  raw(prefix.data(), prefix.size());
  raw(body.data(), body.size());
  raw(records.data(), records.size());  // 큰 본문은 복사 없이
  const std::uint64_t chunk_end_at = offset_;
  std::vector<std::uint8_t> offsets;  // 채널 → MessageIndex 의 자리
  for (const auto& [channel, messages] : chunk_messages_) {
    put_u16(offsets, channel);
    put_u64(offsets, offset_);
    std::vector<std::uint8_t> index;
    put_u16(index, channel);
    put_u32(index, static_cast<std::uint32_t>(messages.size() * 16));
    for (const auto& [time, at] : messages) {
      put_u64(index, time);
      put_u64(index, at);
    }
    record(kMessageIndex, index);
  }
  std::vector<std::uint8_t> index;
  put_u64(index, chunk_has_message_ ? chunk_start_ : 0);
  put_u64(index, chunk_has_message_ ? chunk_end_ : 0);
  put_u64(index, chunk_at);
  put_u64(index, chunk_end_at - chunk_at);
  put_u32(index, static_cast<std::uint32_t>(offsets.size()));
  index.insert(index.end(), offsets.begin(), offsets.end());
  put_u64(index, offset_ - chunk_end_at);
  put_string(index, compression);
  put_u64(index, records.size());
  put_u64(index, chunk_.size());
  prefix_into(chunk_index_, kChunkIndex, index.size());
  chunk_index_.insert(chunk_index_.end(), index.begin(), index.end());
  chunk_.clear();
  chunk_messages_.clear();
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
  chunk_start_ = chunk_has_message_ ? std::min(chunk_start_, log_time_ns) : log_time_ns;
  chunk_end_ = chunk_has_message_ ? std::max(chunk_end_, log_time_ns) : log_time_ns;
  chunk_has_message_ = true;
  chunk_messages_[channel].emplace_back(log_time_ns, chunk_.size());
  emit(kMessage, scratch_.data(), scratch_.size(), data, size);
  ++target.count;
  if (message_count_ == 0 || log_time_ns < start_time_) {
    start_time_ = log_time_ns;
  }
  end_time_ = std::max(end_time_, log_time_ns);
  ++message_count_;
}

void Writer::add_metadata(const std::string& name, const Metadata& values) {
  flush_chunk();
  std::vector<std::uint8_t> body;
  put_string(body, name);
  put_map(body, values);
  const std::uint64_t at = offset_;
  record(kMetadata, body);
  std::vector<std::uint8_t> index;
  put_u64(index, at);
  put_u64(index, offset_ - at);
  put_string(index, name);
  prefix_into(metadata_index_, kMetadataIndex, index.size());
  metadata_index_.insert(metadata_index_.end(), index.begin(), index.end());
  ++metadata_count_;
}

void Writer::sync() {
  flush_chunk();
  if (std::fflush(file_) != 0 || (!to_disk(::fileno(file_)) && errno != EINVAL && errno != ENOTSUP)) {  // 디스크가 아닌 곳 (파이프) 은 내려보낼 것이 없다
    failed_ = true;
    throw srf_engine::i18n::Error("srf.mcap.bag_cannot_write_to_the_2", std::strerror(errno));
  }
}

void Writer::close() {
  if (file_ == nullptr) {
    return;
  }
  if (failed_) {  // 반만 쓴 자리 뒤에 이으면 색인이 어긋난다: 끊긴 파일로 두면 차례로 읽힌다
    std::fclose(file_);
    file_ = nullptr;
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
  raw(chunk_index_.data(), chunk_index_.size());
  raw(metadata_index_.data(), metadata_index_.size());
  std::vector<std::uint8_t> statistics;
  put_u64(statistics, message_count_);
  put_u16(statistics, static_cast<std::uint16_t>(schemas_.size()));
  put_u32(statistics, static_cast<std::uint32_t>(channels_.size()));
  put_u32(statistics, 0);  // attachments
  put_u32(statistics, metadata_count_);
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
  sync();
  const bool written = std::fclose(file_) == 0;  // 버퍼에 남은 것은 여기서 나간다: 디스크가 찬 것을 여기서야 알 수 있다
  file_ = nullptr;
  if (!written) throw srf_engine::i18n::Error("srf.mcap.bag_cannot_write_to_the_2", std::strerror(errno));
}

// ---------------------------------------------------------------------------
// Reader
// ---------------------------------------------------------------------------

Reader::Reader(const std::string& path) : file_(std::fopen(path.c_str(), "rb")) {
  if (file_ == nullptr) {
    throw srf_engine::i18n::Error("srf.mcap.bag_cannot_open_the_file", path.c_str());
  }
  std::setvbuf(file_, nullptr, _IOFBF, 1 << 20);
  (void)std::fseek(file_, 0, SEEK_END);
  size_ = static_cast<std::uint64_t>(std::max(0L, std::ftell(file_)));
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
    throw srf_engine::i18n::Error("srf.mcap.bag_not_an_mcap_file");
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
  if (compression == "zstd" && uncompressed_size < (1ULL << 32)) {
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
    std::string type = cursor.string();
    if (type == "nvblox_msgs/Mesh") type = "srf_msgs/Mesh";  // its name in recordings made before 2026-12-29
    schemas_[id] = std::move(type);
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
  if (opcode == kMetadata) {
    const std::string name = cursor.string();
    if (auto values = cursor.map(); cursor.ok) metadata_[name] = std::move(values);
    return false;
  }
  if (opcode == kHeader) {
    (void)cursor.string();  // profile
    library_ = cursor.string();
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

bool Reader::read_record(std::uint64_t at, std::uint8_t opcode) {
  std::uint8_t prefix[9];
  if (std::fseek(file_, static_cast<long>(at), SEEK_SET) != 0 || std::fread(prefix, 1, sizeof(prefix), file_) != sizeof(prefix) || prefix[0] != opcode) return false;
  const std::uint64_t length = Cursor{prefix + 1, 8}.uint(8);
  if (length > size_) return false;
  body_.resize(static_cast<std::size_t>(length));
  return std::fread(body_.data(), 1, body_.size(), file_) == body_.size();
}

std::optional<bool> Reader::seek(std::uint64_t time, const std::function<std::size_t(const Channel&)>& want, const std::function<void(const Message&)>& before) {
  if (index_.empty()) {
    Summary unused;
    if (!read_summary(unused) || index_.empty()) {
      index_.clear();
      rewind();
      return std::nullopt;
    }
  }
  const auto here = std::find_if(index_.begin(), index_.end(), [&](const ChunkPlace& place) { return place.end >= time; });
  std::map<std::uint16_t, std::size_t> missing;
  for (const auto& [id, channel] : channels_)
    if (const std::size_t count = want(channel); count > 0) missing[id] = count;
  std::vector<Message> found;
  for (auto place = here; place != index_.begin() && !missing.empty();) {
    --place;
    std::vector<std::uint64_t> picks;  // 청크 안의 자리
    for (const auto& [channel, at] : place->messages) {
      const auto need = missing.find(channel);
      if (need == missing.end()) continue;
      if (!read_record(at, kMessageIndex) || body_.size() < 6) throw srf_engine::i18n::Error("srf.mcap.bag_the_index_of_the");
      const std::size_t entries = (body_.size() - 6) / 16, take = std::min(entries, need->second);  // 앞 6 바이트: 채널 · 길이
      for (std::size_t i = entries - take; i < entries; ++i) picks.push_back(Cursor{body_.data() + 6 + 16 * i + 8, 8}.uint(8));
      if ((need->second -= take) == 0) missing.erase(need);
    }
    if (picks.empty()) continue;
    if (!read_record(place->at, kChunk)) throw srf_engine::i18n::Error("srf.mcap.bag_the_index_of_the");
    open_chunk(body_.data(), body_.size());
    for (const std::uint64_t at : picks) {
      Cursor cursor{chunk_.data(), chunk_.size(), static_cast<std::size_t>(std::min<std::uint64_t>(at, chunk_.size()))};
      const auto opcode = static_cast<std::uint8_t>(cursor.uint(1));
      const auto length = static_cast<std::size_t>(cursor.uint(8));
      Message message;
      if (cursor.need(length) && handle(opcode, chunk_.data() + cursor.at, length, message)) found.push_back(std::move(message));
    }
  }
  std::stable_sort(found.begin(), found.end(), [](const Message& a, const Message& b) { return a.log_time < b.log_time; });
  for (const auto& message : found) before(message);
  chunk_.clear();
  chunk_at_ = 0;
  const auto& place = here == index_.end() ? index_.back() : *here;
  (void)std::fseek(file_, static_cast<long>(here == index_.end() ? place.at + place.length : place.at), SEEK_SET);
  return here != index_.end();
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
    if (prefix[0] == kMetadataIndex) metadata_at_.push_back(Cursor{body_.data(), length}.uint(8));
    if (prefix[0] == kChunkIndex) {
      Cursor cursor{body_.data(), length};
      ChunkPlace place;
      place.start = cursor.uint(8), place.end = cursor.uint(8), place.at = cursor.uint(8), place.length = cursor.uint(8);
      const std::size_t messages_end = static_cast<std::size_t>(cursor.uint(4)) + cursor.at;
      while (cursor.ok && cursor.at < messages_end) {
        const auto channel = static_cast<std::uint16_t>(cursor.uint(2));
        place.messages.emplace_back(channel, cursor.uint(8));
      }
      if (cursor.ok && !place.messages.empty()) index_.push_back(std::move(place));
    }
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
      if (const auto channel = channels_.find(id); count > 0 && channel != channels_.end()) out.channels.push_back(channel->second), out.counts[id] = count;
    }
    return cursor.ok;
  }
}

Summary summary_of(const std::string& path, bool scan) {
  Reader reader(path);
  Summary out;
  if (reader.read_summary(out)) {
    Message unused;
    for (const auto at : reader.metadata_at_)
      if (reader.read_record(at, kMetadata)) (void)reader.handle(kMetadata, reader.body_.data(), reader.body_.size(), unused);
    out.metadata = std::move(reader.metadata_);
    return out;
  }
  out = {};
  out.complete = false;
  reader.rewind();
  Message message;
  for (bool more = reader.next(message); more; more = scan && reader.next(message)) {
    out.start = out.messages == 0 ? message.log_time : std::min(out.start, message.log_time);
    out.end = std::max(out.end, message.log_time);
    ++out.messages;
    if (++out.counts[message.channel->id] == 1) out.channels.push_back(*message.channel);
  }
  out.synced = reader.library_ == kLibrary;
  out.metadata = std::move(reader.metadata_);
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
    if (opcode != kHeader && opcode != kMetadata && opcode != kSchema && opcode != kChannel && opcode != kMessage && opcode != kChunk) {
      if (std::fseek(file_, static_cast<long>(length), SEEK_CUR) != 0) {
        return false;
      }
      continue;
    }
    if (length > size_) {
      return false;  // 깨진 길이: 파일보다 길 수는 없다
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
