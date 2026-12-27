#include "srf/bag/recorder.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "srf/bag/mcap.hpp"
#include "srf_engine/context.hpp"
#include "srf_engine/log/log.hpp"
#include "srf_engine/net/topic_codec.hpp"
#include "srf_engine/util/i18n.hpp"

namespace srf::bag {

bool recorded_by_default(const std::string& topic) { return topic.find("system/terminal/") == std::string::npos; }

Recorder::Recorder(RecorderOptions options)
    : options_(std::move(options)), filter_(options_.topics.begin(), options_.topics.end()) {}

Recorder::~Recorder() { shutdown(); }

void Recorder::start(srf_engine::Context& context) {
  const std::string first = file_path(0);
  if (first != options_.path) {  // 나누는 녹화: 뒤 번호 (run1_3.mcap) 만 남아 있어도 도중에 부딪힌다
    const std::filesystem::path path(first);
    const std::string head = std::filesystem::path(options_.path).stem().string() + "_", tail = path.extension().string();
    std::error_code missing;  // 폴더가 없으면 아래에서 못 연다고 한다
    for (const auto& entry : std::filesystem::directory_iterator(path.has_parent_path() ? path.parent_path() : ".", missing)) {
      const std::string name = entry.path().filename().string();
      if (name.size() > head.size() + tail.size() && name.starts_with(head) && name.ends_with(tail) &&
          name.find_first_not_of("0123456789", head.size()) == name.size() - tail.size()) {
        throw srf_engine::i18n::Error("srf.common.bag_is_already_there_and", entry.path().c_str());
      }
    }
  }
  writer_ = std::make_unique<Writer>(first, options_.compress ? Compression::Zstd : Compression::None);
  context_ = &context;  // 연 뒤에: 못 열었으면 shutdown 이 할 일이 없다
  files_.push_back(first);
  thread_ = std::thread([this] {
    try {
      run();
    } catch (const std::exception& error) {  // 디스크가 찼다 등: 녹화만 멈춘다 (스레드 밖으로 던지면 로봇 앱 전체가 죽는다)
      system_log(srf_engine::LogLevel::Error, "srf.bag", "recording stopped: %s", error.what());
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;  // on_publish 가 더 쌓지 않게
      queue_.clear();
    }
  });
  hook_id_ = context.topics().add_publish_hook(
      [this, id = context.id(), name = context.name()](const std::string& topic, std::type_index type, const std::shared_ptr<const void>& message, srf_engine::QoS qos,
                                                       const srf_engine::detail::Delivery& delivery) {
        if (srf_engine::detail::from_chosen(options_.from, delivery, id, name)) on_publish(topic, type, message, qos, delivery);
      });
  if (!options_.quiet) {
    system_log(srf_engine::LogLevel::Info, "srf.bag", "recording → %s (%s%s%s)", files_.back().c_str(),
               filter_.empty() ? srf_engine::i18n::tr("srf.recorder.all_topics") : srf_engine::i18n::text("srf.recorder.topics", filter_.size()).c_str(),
               options_.compress ? ", zstd" : "",
               options_.max_bytes > 0 || options_.max_duration > 0.0 ? ", split" : "");
  }
}

// 발행한 스레드에서 동기로 불린다: 포인터만 큐에 넣고 바로 돌아간다.
void Recorder::on_publish(const std::string& topic, std::type_index type, const std::shared_ptr<const void>& message,
                          srf_engine::QoS qos, const srf_engine::detail::Delivery& delivery) {
  if (filter_.empty() ? !recorded_by_default(topic) : filter_.count(topic) == 0) {
    return;
  }
  const srf_engine::net::TopicType* codec = srf_engine::net::find_topic_type(type);
  if (codec == nullptr) {
    unsupported_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  bool wake = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) {  // 훅을 뗀 뒤에도 그때 발행하던 스레드가 한 번 더 부를 수 있다: context_ 는 stopping_ 다음에 비워진다
      return;
    }
    const auto time_ns = static_cast<std::uint64_t>(std::llround(std::max(0.0, context_->now()) * 1e9));
    if (queue_.size() >= options_.max_queue) {
      dropped_.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    wake = queue_.empty();  // 기록 스레드는 깨면 쌓인 것을 한 번에 가져간다: 비어 있을 때만 깨운다
    queue_.push_back(Item{topic, codec, message, qos, time_ns, delivery.origin != 0 ? delivery.origin : context_->id(), delivery.node});
  }
  if (wake) {
    cv_.notify_one();
  }
}

std::string Recorder::file_path(std::size_t index) const {
  if (options_.max_bytes == 0 && options_.max_duration <= 0.0) {
    return options_.path;
  }
  // run1.mcap → run1_0.mcap, run1_1.mcap ... (rosbag2와 같은 규칙)
  const std::filesystem::path path(options_.path);
  const std::string extension = path.has_extension() ? path.extension().string() : std::string(".mcap");
  return (path.parent_path() / (path.stem().string() + "_" + std::to_string(index) + extension)).string();
}

void Recorder::run() {
  using Key = std::tuple<std::string, const srf_engine::net::TopicType*, std::uint64_t, const srf_engine::net::detail::NodeName*>;  // 토픽 · 타입 · 보낸 App · 노드
  struct Latched {
    std::size_t depth = 1;
    Metadata metadata;
    std::deque<std::pair<std::uint64_t, std::vector<std::uint8_t>>> messages;  // (시각, 바이트)
  };
  std::map<Key, std::uint16_t> channels;
  std::map<Key, Latched> latched;  // 파일을 나눌 때 새 파일 앞에 다시 쓴다
  std::uint64_t file_start = 0;
  bool file_has_message = false;
  std::uint64_t closed_bytes = 0;
  const std::uint64_t app_id = context_->id();
  const std::string app_name = context_->name();
  srf_engine::net::RpcWriter buffer;
  std::deque<Item> batch;
  const auto rotate = [&] {
    closed_bytes += writer_->bytes();
    writer_->close();
    const std::string next = file_path(files_.size());  // files_ 를 바꾸는 것은 이 스레드뿐
    writer_ = std::make_unique<Writer>(next, options_.compress ? Compression::Zstd : Compression::None);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      files_.push_back(next);  // 연 뒤에: 거절된 이름은 우리 파일이 아니다
    }
    channels.clear();
    file_has_message = false;
    std::multimap<std::uint64_t, std::pair<std::uint16_t, const std::vector<std::uint8_t>*>> again;  // 시각 순: 한 토픽을 여럿이 내도 마지막 값이 마지막에 남게
    for (const auto& [key, cache] : latched) {
      const auto channel = writer_->add_channel(std::get<0>(key), std::string(std::get<1>(key)->name), cache.metadata);
      channels.emplace(key, channel);
      for (const auto& [time, bytes] : cache.messages) again.emplace(time, std::pair{channel, &bytes});
    }
    for (const auto& [time, entry] : again) writer_->write(entry.first, time, time, entry.second->data(), entry.second->size());
    if (!options_.quiet) {
      system_log(srf_engine::LogLevel::Info, "srf.bag", "split → %s", next.c_str());
    }
  };
  for (;;) {
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
      if (queue_.empty() && stopping_) {
        return;
      }
      batch.swap(queue_);
    }
    for (auto& item : batch) {
      const Key key{item.topic, item.codec, item.app, item.node};
      auto channel = channels.find(key);
      if (channel == channels.end()) {
        Metadata metadata{
            {"srf.kind", std::to_string(static_cast<int>(item.codec->kind))},
            {"srf.qos.depth", item.qos.depth ? std::to_string(*item.qos.depth) : "keep_all"},
            {"srf.qos.durability", item.qos.latched() ? "transient_local" : "volatile"},
        };
        if (item.qos.lifespan > 0.0) metadata["srf.qos.lifespan"] = std::to_string(item.qos.lifespan);  // 초
        if (item.qos.deadline > 0.0) metadata["srf.qos.deadline"] = std::to_string(item.qos.deadline);
        char id[17];
        std::snprintf(id, sizeof(id), "%016llx", static_cast<unsigned long long>(item.app));
        metadata["srf.app_id"] = id;
        const auto put = [&](const char* name, const std::string& value) { if (!value.empty()) metadata[name] = value; };  // 모르면 뺀다
        put("srf.app", item.app == app_id ? app_name : srf_engine::net::app_name(item.app));
        if (item.node != nullptr) put("srf.node", item.node->node), put("srf.node_class", item.node->node_class);
        channel = channels.emplace(key, writer_->add_channel(item.topic, std::string(item.codec->name), metadata)).first;
        if (item.qos.latched()) {
          latched[key] = Latched{std::min<std::size_t>(item.qos.depth.value_or(1), 100), metadata, {}};
        }
      }
      buffer.data.clear();
      item.codec->encode(buffer, item.message.get());
      if (!file_has_message) {
        file_start = item.time_ns;
        file_has_message = true;
      }
      writer_->write(channel->second, item.time_ns, item.time_ns, buffer.data.data(), buffer.data.size());
      recorded_.fetch_add(1, std::memory_order_relaxed);
      if (const auto cache = latched.find(key); cache != latched.end()) {
        cache->second.messages.emplace_back(item.time_ns, buffer.data);
        while (cache->second.messages.size() > cache->second.depth) {
          cache->second.messages.pop_front();
        }
      }
      const bool too_big = options_.max_bytes > 0 && writer_->bytes() >= options_.max_bytes;
      const bool too_long = options_.max_duration > 0.0 &&
                            static_cast<double>(item.time_ns - file_start) * 1e-9 >= options_.max_duration;
      if (too_big || too_long) {
        rotate();
      }
    }
    bytes_.store(closed_bytes + writer_->bytes(), std::memory_order_relaxed);
    batch.clear();
  }
}

void Recorder::shutdown() {
  if (context_ == nullptr) {
    return;
  }
  context_->topics().remove_publish_hook(hook_id_);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  cv_.notify_one();
  if (thread_.joinable()) {
    thread_.join();  // 쌓인 것을 다 쓰고 끝난다
  }
  const std::uint64_t before = writer_->bytes();
  try {
    writer_->close();
  } catch (const std::exception& error) {  // 소멸자에서도 온다: 던지지 않는다
    system_log(srf_engine::LogLevel::Error, "srf.bag", "cannot close the file: %s", error.what());
  }
  bytes_.store(bytes_.load() - std::min(bytes_.load(), before) + writer_->bytes(), std::memory_order_relaxed);
  if (!options_.quiet) {
    const Stats s = stats();
    system_log(srf_engine::LogLevel::Info, "srf.bag", "closed %s: %llu messages, %.1f MB, %zu file(s), dropped %llu, unsupported %llu",
               options_.path.c_str(), static_cast<unsigned long long>(s.recorded), static_cast<double>(s.bytes) / 1e6,
               s.files, static_cast<unsigned long long>(s.dropped), static_cast<unsigned long long>(s.unsupported));
  }
  context_ = nullptr;
}

Recorder::Stats Recorder::stats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return Stats{recorded_.load(), dropped_.load(), unsupported_.load(), bytes_.load(), files_.size()};
}

std::vector<std::string> Recorder::files() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return files_;
}

}  // namespace srf::bag
