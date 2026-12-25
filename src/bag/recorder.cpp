#include "srf/bag/recorder.hpp"

#include <unistd.h>

#include <algorithm>
#include <chrono>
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
#include "srf_engine/net/net_peer.hpp"
#include "srf_engine/net/rpc.hpp"
#include "srf_engine/net/topic_codec.hpp"
#include "srf_engine/parameter_rpc.hpp"
#include "srf_engine/util/i18n.hpp"
#include "srf_engine/util/json.hpp"

namespace srf::bag {

namespace {
constexpr auto kSyncEvery = std::chrono::seconds(1);
constexpr const char* kSelf = "srf_bag_recorder";  // 상황을 물을 때의 노드 이름: 자기가 물은 것은 담지 않는다
constexpr std::string_view kAbout = "srf/apps/", kListParameters = "/list_parameters", kSendGoal = "/send_goal";
bool is_call(std::string_view topic) { return topic.ends_with(srf_engine::SERVICE_EVENT_SUFFIX); }
}  // namespace

bool recorded_by_default(const std::string& topic) {
  return is_call(topic) ? !topic.starts_with(kAbout) : topic.find("system/terminal/") == std::string::npos;  // 터미널 서비스는 내용을 빼고 온다 (ServiceIntrospection::Metadata)
}

Recorder::Recorder(RecorderOptions options)
    : options_(std::move(options)), filter_(options_.topics.begin(), options_.topics.end()) {
  if (options_.max_queue_bytes == 0) options_.max_queue_bytes = static_cast<std::uint64_t>(::sysconf(_SC_PHYS_PAGES)) * static_cast<std::uint64_t>(::sysconf(_SC_PAGESIZE)) / 4;
}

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
  self_ = context.id(), self_name_ = context.name();
  context_ = &context;  // 연 뒤에: 못 열었으면 shutdown 이 할 일이 없다
  files_.push_back(first);
  if (!options_.from.any()) situation_[kRecordedApps] = {{"apps", srf_engine::net::to_string(options_.from)}};
  thread_ = std::thread([this] {
    try {
      run();
    } catch (const std::exception& error) {  // 디스크가 찼다 등: 녹화만 멈춘다 (스레드 밖으로 던지면 로봇 앱 전체가 죽는다)
      system_log(srf_engine::LogLevel::Error, "srf.bag", "recording stopped: %s", error.what());
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;  // on_publish 가 더 쌓지 않게
      error_ = error.what();
      queue_.clear();
    }
  });
  hook_id_ = context.topics().add_publish_hook(
      [this, id = context.id(), name = context.name()](const std::string& topic, std::type_index type, const std::shared_ptr<const void>& message, srf_engine::QoS qos,
                                                       const srf_engine::detail::Delivery& delivery) {
        if (srf_engine::detail::from_chosen(options_.from, delivery, id, name)) on_publish(topic, type, message, qos, delivery);
      });
  // 녹화 전에 나왔거나 이미 받아 둔 latched 값 (지도 · 로봇 모양): 다시 나오지 않으니 여기서 담는다
  context.topics().each_kept([this](const std::string& topic, std::type_index type, const std::shared_ptr<const void>& message, srf_engine::QoS qos,
                                    const srf_engine::detail::Delivery& delivery) { on_publish(topic, type, message, qos, delivery); });
  if (filter_.empty() || std::ranges::any_of(filter_, is_call)) {
    context.services().record_events(true);
    records_calls_ = true;
  }
  watch_thread_ = std::thread([this] { watch_apps(); });
  if (!options_.quiet) {
    system_log(srf_engine::LogLevel::Info, "srf.bag", "recording → %s (%s%s%s)", files_.back().c_str(),
               filter_.empty() ? srf_engine::i18n::tr("srf.recorder.all_topics") : srf_engine::i18n::text("srf.recorder.topics", filter_.size()).c_str(),
               options_.compress ? ", zstd" : "",
               options_.max_bytes > 0 || options_.max_duration > 0.0 ? ", split" : "");
  }
}

bool Recorder::from(std::uint64_t app) const {
  return options_.from.any() || options_.from.matches(app, app == self_ ? self_name_ : srf_engine::net::app_name(app));
}

void Recorder::watch_link(std::uint64_t app, const std::string& about) {
  const auto card = srf_engine::Json::parse(about);
  if (!card) return;
  char self[17];
  std::snprintf(self, sizeof(self), "%016llx", static_cast<unsigned long long>(self_));
  for (const auto& entry : (*card)["links"].as_array()) {
    if (entry["id"].as_string() != self) continue;
    const double dropped = entry["dropped"].as_double(), events = entry["events_lost"].as_double(), sent = entry["tx_bytes"].as_double();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto [found, first] = links_.try_emplace(app, Link{dropped, events, sent});
    auto& link = found->second;
    if (first) return;
    const bool again = sent < link.sent;
    const auto more = static_cast<std::uint64_t>(std::max(0.0, dropped - (again ? 0.0 : link.last)));
    link.events += static_cast<std::uint64_t>(std::max(0.0, events - (again ? 0.0 : link.last_events)));
    link.last = dropped, link.last_events = events, link.sent = sent;
    if (more == 0 && !again) return;
    link.undelivered += more, link.breaks += again ? 1 : 0;
    situation_["srf.link/" + srf_engine::net::app_tag(srf_engine::net::app_name(app), app)] = {{"undelivered", std::to_string(link.undelivered)}, {"events", std::to_string(link.events)}, {"breaks", std::to_string(link.breaks)}};
    situation_changed_ = true;
  }
}

// 발행한 스레드에서 동기로 불린다: 포인터만 큐에 넣고 바로 돌아간다.
void Recorder::on_publish(const std::string& topic, std::type_index type, const std::shared_ptr<const void>& message,
                          srf_engine::QoS qos, const srf_engine::detail::Delivery& delivery) {
  if (!from(delivery.origin != 0 ? delivery.origin : self_)) return;
  if (topic == "srf/apps" && delivery.origin != 0 && type == typeid(srf_engine::msgs::String)) watch_link(delivery.origin, static_cast<const srf_engine::msgs::String*>(message.get())->data);
  if (type == typeid(srf_engine::ParameterEvent)) {  // 노드에게 물은 (watch_apps) 뒤에 선언한 것도 그 노드의 상황이다
    if (const auto& event = *static_cast<const srf_engine::ParameterEvent*>(message.get()); event.declared) {
      char name[34];
      std::snprintf(name, sizeof(name), "srf.node/%016llx/", static_cast<unsigned long long>(delivery.origin != 0 ? delivery.origin : self_));
      std::lock_guard<std::mutex> lock(mutex_);
      if (stopping_) return;
      auto& node = situation_[name + event.node];
      char time[32];
      std::snprintf(time, sizeof(time), "%.3f", context_->now());
      node.try_emplace("time", time);
      node["param." + event.name] = srf_engine::param_shown(event.name, event.new_value);
      situation_changed_ = true;
    }
  }
  if (filter_.empty() ? !recorded_by_default(topic) : filter_.count(topic) == 0) {
    if (filter_.empty() && !is_call(topic)) {
      std::lock_guard<std::mutex> lock(mutex_);
      ++withheld_[topic];
    }
    return;
  }
  std::string bare;  // 내용을 뺀 서비스 · 액션의 이름
  std::shared_ptr<const void> kept = message;
  if (type == typeid(srf_engine::msgs::ServiceEvent)) {
    const auto& event = *static_cast<const srf_engine::msgs::ServiceEvent*>(message.get());
    if (event.client_node == kSelf) return;
    if (event.event_type == event.REQUEST_RECEIVED && event.contents == event.WITHHELD) bare = topic.substr(0, topic.size() - std::string_view(srf_engine::SERVICE_EVENT_SUFFIX).size());
  } else if (type == typeid(srf_engine::ActionEvent)) {
    if (const auto& event = *static_cast<const srf_engine::ActionEvent*>(message.get()); event.withheld) {
      auto copy = event;
      copy.has_feedback = false;
      copy.feedback.reset(), copy.result.reset();
      kept = std::make_shared<const srf_engine::ActionEvent>(std::move(copy));
      bare = srf_engine::net::action_name_from_event_topic(topic);
    }
  }
  const srf_engine::net::TopicType* codec = srf_engine::net::find_topic_type(type);
  if (type == typeid(srf_engine::ActionEvent) ? srf_engine::net::find_action_codec(srf_engine::net::action_name_from_event_topic(topic)) == nullptr : codec == nullptr) {
    unsupported_.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(mutex_);
    ++unknown_[topic];
    return;
  }
  bool wake = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) {  // 훅을 뗀 뒤에도 그때 발행하던 스레드가 한 번 더 부를 수 있다: context_ 는 stopping_ 다음에 비워진다
      return;
    }
    if (!bare.empty()) ++withheld_contents_[bare];
    const auto time_ns = static_cast<std::uint64_t>(std::llround(std::max(0.0, context_->now()) * 1e9));
    const auto size = sizes_.find(topic);
    const std::uint64_t bytes = size == sizes_.end() ? 0 : size->second;
    if (queue_.size() >= options_.max_queue || queued_bytes_.load(std::memory_order_relaxed) + bytes > options_.max_queue_bytes) {
      dropped_.fetch_add(1, std::memory_order_relaxed);
      ++lost_[topic];
      return;
    }
    newest_.store(time_ns, std::memory_order_relaxed);
    wake = queue_.empty();  // 기록 스레드는 깨면 쌓인 것을 한 번에 가져간다: 비어 있을 때만 깨운다
    queued_bytes_.fetch_add(bytes, std::memory_order_relaxed);
    queue_.push_back(Item{topic, codec, std::move(kept), qos, time_ns, bytes, delivery.origin != 0 ? delivery.origin : context_->id(), delivery.node});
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
  // 전원이 끊겨도 마지막 1초쯤만 잃게: 조용한 토픽뿐이라 청크가 안 차도 시간이 되면 디스크로 내려보낸다
  using Clock = std::chrono::steady_clock;
  auto synced = Clock::now();
  bool unsynced = false;
  std::map<std::string, std::uint64_t> noted_lost, noted_unknown, noted_withheld, noted_contents;  // 이 파일에 적은 것
  std::map<std::string, Metadata> noted_situation;
  const auto note = [&] {
    std::unique_lock<std::mutex> lock(mutex_);
    const auto lost = lost_, unknown = unknown_, withheld = withheld_, contents = withheld_contents_;
    const auto situation = situation_changed_ || noted_situation.empty() ? situation_ : noted_situation;
    situation_changed_ = false;
    lock.unlock();
    const auto note_counts = [&](const char* name, const auto& now, auto& noted) {
      if (now == noted) return;
      Metadata values;
      for (const auto& [topic, count] : now) values[topic] = std::to_string(count);
      writer_->add_metadata(name, values);
      noted = now;
    };
    note_counts("srf.dropped", lost, noted_lost);
    note_counts("srf.unsupported", unknown, noted_unknown);
    note_counts("srf.withheld", withheld, noted_withheld);
    note_counts("srf.withheld_contents", contents, noted_contents);
    for (const auto& [name, values] : situation) {
      auto& noted = noted_situation[name];
      if (noted == values) continue;
      writer_->add_metadata(name, values);
      noted = values;
    }
  };
  bool warned = false;
  const auto sync_if_due = [&] {
    if (!unsynced || Clock::now() - synced < kSyncEvery) return;
    note();
    writer_->sync();
    synced = Clock::now();  // 느린 디스크 (SD 카드) 에서도 쓰는 시간이 있게, 끝난 때부터 센다
    unsynced = false;
  };
  const auto rotate = [&] {
    note();
    noted_lost.clear(), noted_unknown.clear(), noted_withheld.clear(), noted_contents.clear(), noted_situation.clear();  // 새 파일에도 적는다
    writer_->close();
    closed_bytes += writer_->bytes();
    const std::string next = file_path(files_.size());  // files_ 를 바꾸는 것은 이 스레드뿐
    writer_ = std::make_unique<Writer>(next, options_.compress ? Compression::Zstd : Compression::None);
    unsynced = false;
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
      const auto ready = [this] { return stopping_ || !queue_.empty() || situation_changed_; };
      if (unsynced) cv_.wait_until(lock, synced + kSyncEvery, ready);
      else cv_.wait(lock, ready);
      if (queue_.empty() && stopping_) {
        lock.unlock();
        note();
        return;
      }
      batch.swap(queue_);
      unsynced = unsynced || situation_changed_;
    }
    sync_if_due();
    for (auto& item : batch) {
      // 밀린 시간 = 이 묶음을 쓰는 동안 새로 쌓인 만큼까지: 가장 새 것과 지금 쓰는 것의 시각 차
      const double behind = static_cast<double>(newest_.load(std::memory_order_relaxed) - std::min(newest_.load(std::memory_order_relaxed), item.time_ns)) * 1e-9;
      behind_.store(behind, std::memory_order_relaxed);
      if (behind > 3.0 && !warned) {
        warned = true;
        system_log(srf_engine::LogLevel::Warn, "srf.bag", "the disk cannot keep up: writing is %.0f s behind. When the queue is full, messages are dropped", behind);
      }
      const Key key{item.topic, item.codec, item.app, item.node};
      auto channel = channels.find(key);
      if (channel == channels.end()) {
        Metadata metadata{
            {"srf.kind", std::to_string(static_cast<int>(item.codec == nullptr ? srf_engine::net::Kind::Rpc : item.codec->kind))},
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
        channel = channels.emplace(key, writer_->add_channel(item.topic, item.codec == nullptr ? kActionEventType : std::string(item.codec->name), metadata)).first;
        if (item.qos.latched()) {
          latched[key] = Latched{std::min<std::size_t>(item.qos.depth.value_or(1), 100), metadata, {}};
        }
      }
      buffer.data.clear();
      if (item.codec == nullptr) {
        buffer.data = srf_engine::net::encode_action_event(item.topic, *static_cast<const srf_engine::ActionEvent*>(item.message.get()));
      } else {
        item.codec->encode(buffer, item.message.get());
      }
      if (!file_has_message) {
        file_start = item.time_ns;
        file_has_message = true;
      }
      writer_->write(channel->second, item.time_ns, item.time_ns, buffer.data.data(), buffer.data.size());
      recorded_.fetch_add(1, std::memory_order_relaxed);
      item.message.reset();
      queued_bytes_.fetch_sub(item.bytes, std::memory_order_relaxed);
      if (item.bytes != buffer.data.size()) {
        std::lock_guard<std::mutex> lock(mutex_);
        sizes_[item.topic] = buffer.data.size();
      }
      unsynced = true;
      sync_if_due();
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

std::size_t Recorder::follow() {
  if (context_ == nullptr || context_->peer_network() == nullptr) return 0;
  auto& topics = context_->topics();
  const auto wanted = [&](const std::string& topic) { return followed_.count(topic) == 0 && (filter_.empty() ? recorded_by_default(topic) : filter_.count(topic) != 0); };
  const auto unsupported = [&](const std::string& topic) {  // 구독도 못 한다: 몇 개인지는 모르고 이름만 파일에
    std::lock_guard<std::mutex> lock(mutex_);
    unknown_.try_emplace(topic, 0);
  };
  if (const auto now = std::chrono::steady_clock::now(); now - asked_ >= std::chrono::seconds(1)) {  // 새로 붙은 App · 중계 너머 (답은 다음 번에)
    asked_ = now;
    context_->peer_network()->request_remote_topics();
  }
  std::size_t count = 0;
  for (const auto& [topic, type] : context_->peer_network()->remote_topics()) {
    if (type == "srf_msgs/ServiceEvent") continue;  // 아래에서
    count += followed_.count(topic);
    if (!wanted(topic)) continue;
    const auto* codec = srf_engine::net::find_topic_type(type);
    if (codec == nullptr) {
      unsupported(topic);
      continue;
    }
    followed_[topic] = codec->subscribe(topics, topic, [](const void*) {}, srf_engine::QOS_KEEP_ALL);
    ++count;
  }
  const auto follow = [&]<class Event>(const std::string& topic, std::in_place_type_t<Event>) {
    if (!wanted(topic)) return;
    followed_[topic] = topics.subscribe<Event>(topic, [](const Event&) {}, srf_engine::QOS_KEEP_ALL).base();
  };
  for (const auto& service : context_->peer_network()->remote_services()) {
    follow(service + srf_engine::SERVICE_EVENT_SUFFIX, std::in_place_type<srf_engine::msgs::ServiceEvent>);
    if (!service.ends_with(kSendGoal)) continue;
    const std::string events = srf_engine::net::action_name_from_service(service) + "/_action/event";
    if (srf_engine::net::find_action_codec(srf_engine::net::action_name_from_service(service)) != nullptr) follow(events, std::in_place_type<srf_engine::ActionEvent>);
    else if (wanted(events)) unsupported(events);
  }
  return count;
}

// App 이 보이면 그 소개와 노드마다의 파라미터를 한 번 묻는다. 그 뒤에 바뀐 파라미터는 parameter_events 가 알린다
void Recorder::watch_apps() {
  namespace rcl = srf_engine::msgs::rcl_interfaces;
  auto& context = *context_;
  auto& services = context.services();
  const auto call = [&]<class Request, class Response>(const std::string& name, const Request& request, std::uint64_t app, std::in_place_type_t<Response>) -> std::optional<Response> {
    try {
      srf_engine::net::detail::calling_node() = srf_engine::net::detail::node_name(kSelf, {}, 0);
      return services.call<Request, Response>(name, request, srf_engine::net::app_id(app));
    } catch (const std::exception&) {  // 떠났거나 답하지 않는다: 다음 번에 다시 묻는다
      return std::nullopt;
    }
  };
  const auto put = [&](const std::string& name, std::map<std::string, std::string> values) {
    char time[32];
    std::snprintf(time, sizeof(time), "%.3f", context.now());
    std::lock_guard<std::mutex> lock(mutex_);
    auto& kept = situation_[name];
    values.try_emplace("time", time);
    if (name.starts_with("srf.node/")) values.merge(kept);  // 묻는 사이에 선언한 것 (write_loop 이 적었다)
    kept = std::move(values);
    situation_changed_ = true;
    cv_.notify_one();
  };
  const auto stopping = [this] {
    std::lock_guard<std::mutex> lock(mutex_);
    return stopping_;
  };
  std::map<std::string, int> asked;                                 // 적은 것은 -1, 못 물은 것은 물은 횟수
  std::map<std::uint64_t, std::map<std::string, std::string>> apps;  // 지금 있는 App
  while (!stopping()) {
    auto names = services.names();
    if (context.peer_network() != nullptr) for (auto& name : context.peer_network()->remote_services()) names.push_back(std::move(name));
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    std::map<std::uint64_t, std::map<std::string, std::string>> now;
    std::vector<std::pair<std::uint64_t, std::string>> nodes;
    for (const auto& name : names) {
      const bool about = name.starts_with(kAbout);
      if (!about && !name.ends_with(kListParameters)) continue;
      for (const auto app : services.owners(name)) {
        if (!from(app)) continue;
        now[app];
        if (!about) nodes.emplace_back(app, name.substr(0, name.size() - kListParameters.size()));
      }
    }
    const auto id_of = [](std::uint64_t app) {
      char id[17];
      std::snprintf(id, sizeof(id), "%016llx", static_cast<unsigned long long>(app));
      return std::string(id);
    };
    for (auto& [app, values] : now) {
      const std::string name = "srf.app/" + id_of(app);
      if (const auto known = apps.find(app); known != apps.end()) {
        values = known->second;
      } else {
        values["name"] = app == context.id() ? context.name() : srf_engine::net::app_name(app);
        put(name, values);
      }
      if (asked[name] < 0 || asked[name] > 3 || stopping() || !std::binary_search(names.begin(), names.end(), std::string(kAbout) + id_of(app))) continue;
      if (const auto answer = call(std::string(kAbout) + id_of(app), srf_engine::msgs::Empty{}, app, std::in_place_type<srf_engine::msgs::String>)) {
        values["about"] = answer->data;
        put(name, values);
        asked[name] = -1;
      } else {
        ++asked[name];
      }
    }
    for (const auto& [app, values] : apps) {
      if (now.count(app) != 0) continue;
      auto gone = values;
      char time[32];
      std::snprintf(time, sizeof(time), "%.3f", context.now());
      gone["left"] = time;
      put("srf.app/" + id_of(app), gone);
    }
    apps = std::move(now);
    for (const auto& [app, node] : nodes) {
      const std::string name = "srf.node/" + id_of(app) + "/" + node;
      if (asked[name] < 0 || asked[name] > 3 || stopping()) continue;
      ++asked[name];
      const auto list = call(node + "/list_parameters", rcl::ListParametersRequest{}, app, std::in_place_type<rcl::ListParametersResponse>);
      if (!list) continue;
      const auto got = call(node + "/get_parameters", rcl::GetParametersRequest{list->result}, app, std::in_place_type<rcl::GetParametersResponse>);
      if (!got || got->values.size() != list->result.size()) continue;
      std::map<std::string, std::string> values;
      for (std::size_t i = 0; i < got->values.size(); ++i) {
        const auto value = srf_engine::param_value_from_message(got->values[i]);
        values["param." + list->result[i]] = srf_engine::param_shown(list->result[i], value);
      }
      put(name, std::move(values));
      asked[name] = -1;
    }
    std::unique_lock<std::mutex> lock(mutex_);
    watch_cv_.wait_for(lock, std::chrono::seconds(1), [this] { return stopping_; });
  }
}

void Recorder::shutdown() {
  if (context_ == nullptr) {
    return;
  }
  if (records_calls_) context_->services().record_events(false);
  records_calls_ = false;
  context_->topics().remove_publish_hook(hook_id_);
  for (auto& [topic, subscription] : followed_) subscription->cancel();
  followed_.clear();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  watch_cv_.notify_all();
  if (watch_thread_.joinable()) watch_thread_.join();
  cv_.notify_one();
  if (thread_.joinable()) {
    thread_.join();  // 쌓인 것을 다 쓰고 끝난다
  }
  const std::uint64_t before = writer_->bytes();
  try {
    writer_->close();
  } catch (const std::exception& error) {  // 소멸자에서도 온다: 던지지 않는다
    system_log(srf_engine::LogLevel::Error, "srf.bag", "cannot close the file: %s", error.what());
    std::lock_guard<std::mutex> lock(mutex_);
    error_ = error.what();
  }
  bytes_.store(bytes_.load() - std::min(bytes_.load(), before) + writer_->bytes(), std::memory_order_relaxed);
  if (!options_.quiet) {
    const Stats s = stats();
    system_log(srf_engine::LogLevel::Info, "srf.bag", "closed %s: %llu messages, %.1f MB, %zu file(s), dropped %llu, unsupported %llu, never arrived %llu (service and action events: %llu)",
               options_.path.c_str(), static_cast<unsigned long long>(s.recorded), static_cast<double>(s.bytes) / 1e6,
               s.files, static_cast<unsigned long long>(s.dropped), static_cast<unsigned long long>(s.unsupported), static_cast<unsigned long long>(s.undelivered), static_cast<unsigned long long>(s.undelivered_events));
  }
  context_ = nullptr;
}

Recorder::Stats Recorder::stats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::uint64_t undelivered = 0, events = 0;
  for (const auto& [app, link] : links_) undelivered += link.undelivered, events += link.events;
  return Stats{recorded_.load(), dropped_.load(), undelivered, events, unsupported_.load(), bytes_.load(), files_.size(), queue_.empty() ? 0.0 : behind_.load(), error_};
}

std::vector<std::string> Recorder::files() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return files_;
}

}  // namespace srf::bag
