#pragma once

// MCAP 파일 쓰기/읽기 (https://mcap.dev/spec). SRF bag에 필요한 레코드만 다룬다:
// Header, Schema, Channel, Message, Chunk, MessageIndex, ChunkIndex, DataEnd, Statistics, Footer.
// 메시지는 늘 청크 (1 MB) 로 묶는다: 전원이 끊기면 마지막 청크만 잃고, 색인으로 시각을 찾아간다. 압축 (zstd) 은 libzstd가 있을 때만 (zstd_available()).
// 메시지 본문은 SRF 바이너리(topic_codec)이고 message_encoding은 "srf"다.

#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace srf::bag {

using Metadata = std::map<std::string, std::string>;

enum class Compression { None, Zstd };

// 이 빌드가 zstd 압축을 쓰고 읽을 수 있는지 (libzstd를 찾았는지).
[[nodiscard]] bool zstd_available();

class Writer {
 public:
  // 열지 못하거나, zstd를 요청했는데 이 빌드에 없으면 std::runtime_error.
  // 있는 파일은 거절한다: 녹화는 다시 못 찍는다
  explicit Writer(const std::string& path, Compression compression = Compression::None);
  ~Writer();

  Writer(const Writer&) = delete;
  Writer& operator=(const Writer&) = delete;

  // 토픽 + 타입 하나 = 채널 하나. 같은 타입의 스키마는 한 번만 쓴다.
  // 기본 인코딩은 SRF 바이너리("srf"). export는 "json" + "jsonschema"로 쓴다 (Foxglove 등에서 열림).
  std::uint16_t add_channel(const std::string& topic, const std::string& type, const Metadata& metadata,
                            const std::string& message_encoding = "srf", const std::string& schema_encoding = "srf",
                            const std::string& schema_data = {});
  void add_metadata(const std::string& name, const Metadata& values);  // 메시지가 아닌 것 (놓친 수 …). 같은 이름은 나중 것이 이긴다
  void write(std::uint16_t channel, std::uint64_t log_time_ns, std::uint64_t publish_time_ns, const std::uint8_t* data,
             std::size_t size);
  void sync();   // 모은 청크를 쓰고 디스크까지 내려보낸다 (fdatasync): 여기까지는 전원이 끊겨도 남는다
  void close();  // Summary + Footer를 쓴다. 소멸자도 부른다.

  [[nodiscard]] std::uint64_t message_count() const { return message_count_; }
  [[nodiscard]] std::uint64_t bytes() const { return offset_; }

 private:
  struct Schema {
    std::uint16_t id;
    std::string name;
    std::string encoding;
    std::string data;
  };
  struct Channel {
    std::uint16_t id;
    std::uint16_t schema_id;
    std::string topic;
    Metadata metadata;
    std::string message_encoding;
    std::uint64_t count = 0;
  };

  void record(std::uint8_t opcode, const std::vector<std::uint8_t>& body);
  void raw(const void* data, std::size_t size);
  void emit(std::uint8_t opcode, const std::uint8_t* head, std::size_t head_size, const std::uint8_t* data,
            std::size_t data_size);  // 청크 모드면 청크 버퍼로, 아니면 파일로
  void flush_chunk();
  std::vector<std::uint8_t> schema_body(const Schema& schema) const;
  std::vector<std::uint8_t> channel_body(const Channel& channel) const;

  std::FILE* file_ = nullptr;
  std::uint64_t offset_ = 0;
  bool failed_ = false;  // 쓰기가 한 번 실패했다: 더 쓰지 않는다
  std::map<std::string, Schema> schemas_;  // type → schema
  std::vector<Channel> channels_;
  std::uint64_t message_count_ = 0;
  std::uint64_t start_time_ = 0;
  std::uint64_t end_time_ = 0;
  std::vector<std::uint8_t> scratch_;
  Compression compression_;
  std::vector<std::uint8_t> chunk_;  // 압축 전 레코드
  std::map<std::uint16_t, std::vector<std::pair<std::uint64_t, std::uint64_t>>> chunk_messages_;  // 채널 → (시각, 청크 안의 자리)
  std::vector<std::uint8_t> chunk_index_;     // 쓴 청크마다의 ChunkIndex 레코드 (요약에 쓴다)
  std::vector<std::uint8_t> metadata_index_;  // 쓴 Metadata 마다의 MetadataIndex 레코드
  std::uint32_t metadata_count_ = 0;
  std::uint64_t chunk_start_ = 0;
  std::uint64_t chunk_end_ = 0;
  bool chunk_has_message_ = false;
  std::uint32_t chunk_count_ = 0;
};

struct Channel {
  std::uint16_t id = 0;
  std::string topic;
  std::string type;              // 스키마 이름 (예: "sensor_msgs/LaserScan")
  std::string message_encoding;  // SRF가 쓴 파일이면 "srf"
  Metadata metadata;
};

struct Message {
  const Channel* channel = nullptr;
  std::uint32_t sequence = 0;
  std::uint64_t log_time = 0;  // ns
  std::uint64_t publish_time = 0;
  std::vector<std::uint8_t> data;
};

// 파일 끝의 요약: 다 읽지 않고 길이와 토픽을 안다. 요약이 없으면 (녹화 중 꺼졌다) 처음부터 읽어 센다.
struct Summary {
  std::uint64_t start = 0, end = 0;  // log_time, ns
  std::uint64_t messages = 0;
  std::vector<Channel> channels;     // 메시지가 있는 것만
  std::map<std::uint16_t, std::uint64_t> counts;  // 채널 번호 → 메시지 수
  std::map<std::string, Metadata> metadata;  // Writer::add_metadata 의 것
  bool complete = true;              // false = 끝을 맺지 못한 파일 (전원이 끊겼거나 녹화 중 꺼졌다)
  bool synced = false;               // complete 가 false 일 때: 1초마다 디스크로 내려보낸 녹화 (잃은 것은 마지막 1초쯤)
};
// MCAP이 아니면 std::runtime_error. scan = false: 요약이 없어도 처음부터 읽지 않는다 (complete · synced 만 본다)
[[nodiscard]] Summary summary_of(const std::string& path, bool scan = true);

// 앞에서부터 차례로 읽는다. 압축 안 된 청크와 zstd 청크를 읽는다 (zstd는 이 빌드에 있을 때만).
class Reader {
 public:
  explicit Reader(const std::string& path);  // MCAP이 아니면 std::runtime_error
  ~Reader();

  Reader(const Reader&) = delete;
  Reader& operator=(const Reader&) = delete;

  bool next(Message& message);  // 끝이면 false
  void rewind();
  // 색인으로 time 에 바로 간다: 앞에서 채널마다 마지막 want(channel) 개를 before 로 (시각 차례) 주고, 다음 next() 는 time 이 든 청크의 처음부터.
  // true = 이 파일 안, false = 이 파일은 time 전에 끝난다, 빈 값 = 색인이 없다 (옛 녹화 · 끊긴 녹화): 처음부터 읽어야 한다
  std::optional<bool> seek(std::uint64_t time, const std::function<std::size_t(const Channel&)>& want, const std::function<void(const Message&)>& before);
  [[nodiscard]] const std::map<std::uint16_t, Channel>& channels() const { return channels_; }
  [[nodiscard]] const std::map<std::string, Metadata>& metadata() const { return metadata_; }  // 지금까지 읽은 것
  [[nodiscard]] bool skipped_chunks() const { return skipped_chunks_; }  // 풀 수 없는 압축 청크를 건너뛰었다

 private:
  friend Summary summary_of(const std::string& path, bool scan);
  bool read_summary(Summary& out);  // 요약이 없거나 깨졌으면 false

  bool read_record(std::uint64_t at, std::uint8_t opcode);  // at 의 레코드를 body_ 로. 다른 종류거나 잘렸으면 false

  // 레코드 하나를 처리한다. 메시지면 message를 채우고 true.
  bool handle(std::uint8_t opcode, const std::uint8_t* data, std::size_t size, Message& message);
  void open_chunk(const std::uint8_t* data, std::size_t size);

  std::FILE* file_ = nullptr;
  std::uint64_t size_ = 0;
  std::map<std::uint16_t, std::string> schemas_;  // id → name
  std::map<std::uint16_t, Channel> channels_;
  std::vector<std::uint8_t> body_;
  std::vector<std::uint8_t> chunk_;  // 풀어 둔 청크의 레코드들
  std::size_t chunk_at_ = 0;
  bool skipped_chunks_ = false;
  std::string library_;  // 쓴 프로그램
  struct ChunkPlace {
    std::uint64_t start = 0, end = 0, at = 0, length = 0;  // 시각 (ns) · 파일 안의 자리
    std::vector<std::pair<std::uint16_t, std::uint64_t>> messages;  // 채널 → MessageIndex 의 자리
  };
  std::vector<ChunkPlace> index_;
  std::map<std::string, Metadata> metadata_;
  std::vector<std::uint64_t> metadata_at_;  // 요약이 가리킨 자리
};

}  // namespace srf::bag
