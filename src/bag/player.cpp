#include "srf/bag/player.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <utility>

#include "srf/bag/mcap.hpp"
#include "srf/bag/rosbag2_interfaces.hpp"
#include "srf_engine/context.hpp"
#include "srf_engine/log/log.hpp"
#include "srf_engine/net/origin.hpp"
#include "srf/bag/recorder.hpp"
#include "srf_engine/net/rpc.hpp"
#include "srf_engine/net/topic_codec.hpp"
#include "srf_engine/time/time.hpp"

namespace srf::bag {

namespace {

constexpr const char* kStatusTopic = "rosbag2_player/status";

srf_engine::QoS qos_from(const Metadata& metadata) {
  srf_engine::QoS qos = srf_engine::QOS_DEFAULT;
  if (const auto depth = metadata.find("srf.qos.depth"); depth != metadata.end()) {
    qos.depth = depth->second == "keep_all" ? std::nullopt : std::optional<std::size_t>(std::stoul(depth->second));
  }
  if (const auto durability = metadata.find("srf.qos.durability"); durability != metadata.end()) {
    qos.durability = durability->second == "transient_local" ? srf_engine::Durability::TransientLocal : srf_engine::Durability::Volatile;
  }
  if (const auto lifespan = metadata.find("srf.qos.lifespan"); lifespan != metadata.end()) qos.lifespan = std::stod(lifespan->second);
  if (const auto deadline = metadata.find("srf.qos.deadline"); deadline != metadata.end()) qos.deadline = std::stod(deadline->second);
  return qos;
}

using Source = std::vector<std::string>;  // 토픽 · 타입 · 낸 App · 노드 (· 좌표계)
Source source_of(const std::string& topic, const Channel& channel) {
  const auto meta = [&](const char* name) { const auto it = channel.metadata.find(name); return it == channel.metadata.end() ? std::string() : it->second; };
  return {topic, channel.type, meta("srf.app_id"), meta("srf.node")};
}

const srf_engine::net::TopicType* codec_of(const Channel& channel) {
  return channel.message_encoding == "srf" ? srf_engine::net::find_topic_type(channel.type) : nullptr;
}

// 녹화 속 App 이 낸 것으로 이 App 안에 낸다: 로봇 둘의 녹화도 화면이 로봇마다 가른다. 네트워크로는 재생하는 이 App 의 것으로 나간다 (남의 id 로는 못 보낸다)
class RecordedOrigin {
 public:
  explicit RecordedOrigin(const Channel& channel) {
    const auto meta = [&](const char* name) { const auto it = channel.metadata.find(name); return it == channel.metadata.end() ? std::string() : it->second; };
    const std::uint64_t id = std::strtoull(meta("srf.app_id").c_str(), nullptr, 16);
    if (id == 0) return;
    srf_engine::net::detail::remember_app(id, meta("srf.app"));
    srf_engine::net::detail::receiving_origin() = id;
    if (const std::string node = meta("srf.node"); !node.empty()) srf_engine::net::detail::receiving_node() = srf_engine::net::detail::node_name(node, meta("srf.node_class"), 0);
  }
  ~RecordedOrigin() { srf_engine::net::detail::receiving_origin() = 0, srf_engine::net::detail::receiving_node() = nullptr; }
  RecordedOrigin(const RecordedOrigin&) = delete;
  RecordedOrigin& operator=(const RecordedOrigin&) = delete;
};

bool is_action_event(const Channel& channel) { return channel.type == kActionEventType; }  // 코덱이 액션마다 다르다
double seconds(std::uint64_t ns) { return static_cast<double>(ns) * 1e-9; }

}  // namespace

bool playable(const Channel& channel) {
  return is_action_event(channel) ? srf_engine::net::find_action_codec(srf_engine::net::action_name_from_event_topic(channel.topic)) != nullptr : codec_of(channel) != nullptr;
}

std::string_view to_string(PlayerState state) {
  switch (state) {
    case PlayerState::Waiting: return "waiting";
    case PlayerState::Playing: return "playing";
    case PlayerState::Paused: return "paused";
    case PlayerState::Finished: return "finished";
  }
  return "";
}

bool is_command(std::string_view topic, std::string_view type) {
  if (type == "srf_msgs/ServiceEvent" || type == kActionEventType) return false;  // 불렸다는 알림이다: 이것을 받아도 아무도 부르지 않는다
  if (type == "geometry_msgs/Twist" || type == "geometry_msgs/TwistStamped") return true;
  static const std::set<std::string, std::less<>> words = {"cmd",    "command", "commands", "goal",        "target", "setpoint", "trajectory",
                                                           "teleop", "jog",     "limit",    "initialpose", "play",   "terminal"};
  bool found = false;
  std::string_view last;
  while (!topic.empty()) {
    const auto end = std::min(topic.find_first_of("/_"), topic.size());
    last = topic.substr(0, end);
    found = found || words.count(last) != 0;
    topic.remove_prefix(std::min(end + 1, topic.size()));
  }
  return found && last != "status";
}

bool is_slam_input(std::string_view type) {
  return type == "sensor_msgs/LaserScan" || type == "nav_msgs/Odometry" || type == "tf2_msgs/TFMessage" || type == "sensor_msgs/Imu";
}

// 앞이름이 같은 파일들 = 녹화 하나. 처음 나온 차례
static std::vector<std::vector<std::string>> recordings_of(const PlayerOptions& options) {
  std::vector<std::vector<std::string>> out;
  std::map<std::string, std::size_t> index;
  for (const auto& path : options.paths) {
    const auto prefix = options.prefixes.find(path);
    const auto [at, added] = index.emplace(prefix == options.prefixes.end() ? "" : prefix->second, out.size());
    if (added) out.emplace_back();
    out[at->second].push_back(path);
  }
  return out;
}

// 녹화 하나의 파일들은 이어서, 녹화 여럿은 시각 차례로 읽으며 고른 토픽의, 낼 수 있는 메시지만 준다
class Player::Tape {
 public:
  Tape(const PlayerOptions& options, const std::vector<double>& shifts) : filter_(options.topics.begin(), options.topics.end()) {
    for (auto& paths : recordings_of(options)) tracks_.push_back({std::move(paths), shifts[tracks_.size()]});
  }

  // message.channel 은 다음에 부를 때까지만 산다. message.log_time 은 옮긴 시각, path 는 그 파일
  bool next(Message& message, const std::string*& path) {
    if (current_ != nullptr) read(*current_, std::move(message.data));  // 다 쓴 버퍼를 돌려 쓴다
    else for (auto& track : tracks_) read(track, {});
    current_ = nullptr;
    for (auto& track : tracks_)
      if (track.have && (current_ == nullptr || track.message.log_time < current_->message.log_time)) current_ = &track;
    if (current_ == nullptr) return false;
    message = std::move(current_->message);
    path = &current_->paths[current_->file - 1];
    return true;
  }
  // 색인으로 time 에 바로 간다. want · before 는 Reader::seek 의 것 (before 에는 그 파일도). 색인이 없는 파일이 있으면 false: 처음부터 읽는다
  bool seek(double time, const std::function<std::size_t(const Channel&)>& want, const std::function<void(const Message&, const std::string&)>& before) {
    current_ = nullptr;
    const auto wanted = [&](const Channel& channel) { return playable(channel) ? want(channel) : 0; };
    for (auto& track : tracks_) {
      const auto at = static_cast<std::uint64_t>(std::max(0.0, std::floor((time - track.shift) * 1e9) - 1000.0));  // double 의 반올림만큼 앞
      track.reader.reset();
      for (track.file = 0; track.file < track.paths.size() && !track.reader;) {  // 나눈 파일: 앞 파일의 마지막 값에 뒤 파일의 것을 덮는다
        const std::string& path = track.paths[track.file++];
        auto reader = std::make_unique<Reader>(path);
        const auto inside = reader->seek(at, wanted, [&](const Message& message) {
          Message moved = message;
          move(moved, track.shift);
          before(moved, path);
        });
        if (!inside) return false;
        if (*inside) track.reader = std::move(reader);
      }
    }
    return true;
  }
  void rewind() {
    current_ = nullptr;
    for (auto& track : tracks_) {
      track.reader.reset();
      track.file = 0;
    }
  }

 private:
  struct Track {
    std::vector<std::string> paths;
    double shift = 0.0;
    std::size_t file = 0;
    std::unique_ptr<Reader> reader{};
    Message message{};
    bool have = false;
  };

  [[nodiscard]] bool wanted(const Channel& channel) const {
    return (filter_.empty() || filter_.count(channel.topic) != 0) && channel.topic != kStatusTopic && srf::bag::playable(channel);
  }
  static void move(Message& message, double shift) {
    message.log_time = static_cast<std::uint64_t>(std::max<std::int64_t>(0, static_cast<std::int64_t>(message.log_time) + std::llround(shift * 1e9)));
  }

  void read(Track& track, std::vector<std::uint8_t> buffer) {
    track.message.data = std::move(buffer);
    for (track.have = false;;) {
      if (!track.reader) {
        if (track.file >= track.paths.size()) return;
        track.reader = std::make_unique<Reader>(track.paths[track.file++]);
      }
      while (track.reader->next(track.message)) {
        if (!wanted(*track.message.channel)) continue;
        move(track.message, track.shift);
        track.have = true;
        return;
      }
      track.reader.reset();
    }
  }

  const std::set<std::string> filter_;
  std::vector<Track> tracks_;
  Track* current_ = nullptr;
};

Player::Player(PlayerOptions options) : options_(std::move(options)), to_(options_.to), paused_(options_.start_paused), rate_(options_.rate) {
  if (!(options_.rate > 0.0) || !std::isfinite(options_.rate)) throw std::invalid_argument(srf_engine::i18n::english("srf.player.bag_rate_must_be_greater"));
  if (!(options_.start_offset >= 0.0) || !(options_.delay >= 0.0)) throw std::invalid_argument(srf_engine::i18n::english("srf.player.bag_start_offset_and_delay"));
  if (options_.loop && options_.drive_clock) throw std::invalid_argument(srf_engine::i18n::english("srf.player.bag_loop_cannot_drive_the"));
  if (options_.playback_duration && !(*options_.playback_duration > 0.0)) throw std::invalid_argument(srf_engine::i18n::english("srf.player.bag_playback_duration_must_be"));
}

Player::~Player() { shutdown(); }

template <class Request, class Response, class Handler>
void Player::serve(const char* name, Handler handler) {
  services_.push_back(context_->services().create_service<Request, Response>(std::string("rosbag2_player/") + name, std::move(handler)));
}

void Player::start(srf_engine::Context& context) {
  context_ = &context;
  if (options_.drive_clock) clock_ = dynamic_cast<srf_engine::SimulatedTimeSource*>(&context.time_source());
  if (options_.paths.empty()) {
    options_.paths.push_back(options_.path);
  }
  const std::set<std::string> filter(options_.topics.begin(), options_.topics.end());
  std::set<std::string> names;
  std::set<Source> latched;
  for (const auto& paths : recordings_of(options_)) {
    std::uint64_t first = std::numeric_limits<std::uint64_t>::max(), last = 0;
    for (const auto& path : paths) {  // 파일이 없거나 MCAP이 아니면 여기서 바로 실패한다
      const Summary summary = summary_of(path);
      if (!summary.complete && !options_.quiet) {
        if (summary.synced) system_log(srf_engine::LogLevel::Warn, "srf.bag", "%s was cut off while recording: about the last second is missing", path.c_str());
        else system_log(srf_engine::LogLevel::Warn, "srf.bag", "%s was cut off while recording: the end is missing", path.c_str());
      }
      if (summary.messages == 0) continue;
      first = std::min(first, summary.start);
      last = std::max(last, summary.end);
      for (const auto& channel : summary.channels) {
        if ((!filter.empty() && filter.count(channel.topic) == 0) || channel.topic == kStatusTopic) continue;
        const std::string name = published(path, channel.topic);
        if (const auto app = channel.metadata.find("srf.app_id"); app != channel.metadata.end()) recorded_apps_.insert(std::strtoull(app->second.c_str(), nullptr, 16));
        if (names.insert(name).second) topics_.push_back({name, channel.type, channel.topic, playable(channel)});
        const auto qos = qos_from(channel.metadata);
        if (qos.latched() && latched.insert(source_of(name, channel)).second) latched_depth_[name] += qos.depth.value_or(0);
      }
    }
    // 나눈 파일의 맨 앞에는 옛 시각의 latched 가 다시 들어 있다: 시간축은 그 다음 메시지에서 시작한다
    Reader reader(paths.front());
    Message message;
    while (reader.next(message)) {
      if (qos_from(message.channel->metadata).latched()) continue;
      first = message.log_time;
      break;
    }
    if (last == 0 && first != 0) {  // 빈 녹화
      shifts_.push_back(0.0);
      continue;
    }
    const double from = seconds(first), to = std::max(from, seconds(last));
    // 같은 때의 녹화들은 시각 그대로, 때가 겹치지 않는 녹화 (어제와 오늘, 진짜와 시뮬) 는 첫 녹화와 같이 시작하게 옮긴다
    const bool alone = std::all_of(shifts_.begin(), shifts_.end(), [](double shift) { return shift == 0.0; }) && end_ == 0.0;
    shifts_.push_back(alone || (from <= end_ && to >= start_) ? 0.0 : start_ - from);
    start_ = alone ? from : std::min(start_, from + shifts_.back());
    end_ = std::max(end_, to + shifts_.back());
  }
  std::sort(topics_.begin(), topics_.end(), [](const Topic& a, const Topic& b) { return a.name < b.name; });
  anchor_time_ = std::min(start_ + options_.start_offset, end_);

  // 누가 로봇의 E-STOP 을 누르면 재생도 멈춘다. 풀려도 저절로 이어지지 않는다 (사람이 resume). 녹화에 든 hardware/e_stop 은 듣지 않는다: 녹화 속 App 이 낸 것으로 나가지만 지금 붙어 있지 않다
  e_stop_line_ = std::make_shared<srf_engine::Strand>(context.executor());
  e_stop_ = context.topics().subscribe<srf_engine::msgs::Bool>("hardware/e_stop", [this, &context](const srf_engine::msgs::Bool& on) {
    const auto& from = srf_engine::net::message_origin();
    if (!on.data || !from.remote() || is_paused()) return;
    if (recorded_apps_.contains(from.id)) {  // 방금 녹화한 로봇은 아직 붙어 있다: 재생이 낸 것은 노드 번호가 0 이다 (RecordedOrigin)
      if (from.node_id == 0) return;
      const auto peers = context.peer_network() == nullptr ? std::vector<srf_engine::net::PeerInfo>{} : context.peer_network()->peers();
      if (std::none_of(peers.begin(), peers.end(), [&](const auto& peer) { return peer.id == from.id; })) return;
    }
    pause();
    system_log(srf_engine::LogLevel::Warn, "srf.bag", "bag: paused, the E-STOP of %s is on", srf_engine::net::message_origin().name.c_str());
  }, srf_engine::QOS_LATCHED, e_stop_line_);

  namespace msgs = rosbag2_interfaces;
  msgs::register_codecs();
  serve<msgs::PauseRequest, msgs::PauseResponse>("pause", [this](const auto&) { return pause(), msgs::PauseResponse{}; });
  serve<msgs::ResumeRequest, msgs::ResumeResponse>("resume", [this](const auto&) { return resume(), msgs::ResumeResponse{}; });
  serve<msgs::TogglePausedRequest, msgs::TogglePausedResponse>("toggle_paused", [this](const auto&) { return toggle_paused(), msgs::TogglePausedResponse{}; });
  serve<msgs::IsPausedRequest, msgs::IsPausedResponse>("is_paused", [this](const auto&) { return msgs::IsPausedResponse{is_paused()}; });
  serve<msgs::GetRateRequest, msgs::GetRateResponse>("get_rate", [this](const auto&) { return msgs::GetRateResponse{get_rate()}; });
  serve<msgs::SetRateRequest, msgs::SetRateResponse>("set_rate", [this](const auto& request) { return msgs::SetRateResponse{set_rate(request.rate)}; });
  serve<msgs::PlayNextRequest, msgs::PlayNextResponse>("play_next", [this](const auto&) { return msgs::PlayNextResponse{play_next()}; });
  serve<msgs::PlayPreviousRequest, msgs::PlayPreviousResponse>("play_previous", [this](const auto&) { return msgs::PlayPreviousResponse{play_previous()}; });
  serve<msgs::SeekRequest, msgs::SeekResponse>("seek", [this](const auto& request) { return msgs::SeekResponse{seek(request.time)}; });
}

std::string Player::published(const std::string& path, const std::string& topic) const {
  const auto prefix = options_.prefixes.find(path);
  const auto remapped = options_.remap.find(topic);
  return (prefix == options_.prefixes.end() ? "" : prefix->second) + (remapped == options_.remap.end() ? topic : remapped->second);
}

void Player::ready() {
  thread_ = std::thread([this] { run(); });
}

double Player::now_locked() const {
  if (waiting_ || paused_ || finished_.load()) return anchor_time_;
  return std::min(end_, anchor_time_ + std::chrono::duration<double>(Clock::now() - anchor_wall_).count() * rate_);
}

void Player::anchor_locked(double time) {
  anchor_time_ = time;
  anchor_wall_ = Clock::now();
}

void Player::pause() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (paused_) return;
  anchor_locked(now_locked());
  paused_ = changed_ = true;
  steps_ = 0;
  cv_.notify_all();
}

void Player::resume() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!paused_) return;
  anchor_locked(anchor_time_);
  paused_ = false;
  changed_ = true;
  cv_.notify_all();
}

void Player::toggle_paused() { is_paused() ? resume() : pause(); }

bool Player::is_paused() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return paused_;
}

bool Player::set_rate(double rate) {
  if (!(rate > 0.0) || !std::isfinite(rate)) return false;
  std::lock_guard<std::mutex> lock(mutex_);
  anchor_locked(now_locked());
  rate_ = rate;
  changed_ = true;
  cv_.notify_all();
  return true;
}

double Player::get_rate() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return rate_;
}

bool Player::play_next() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!paused_ || waiting_ || finished_.load()) return false;
  ++steps_;
  cv_.notify_all();
  return true;
}

bool Player::play_previous() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!paused_ || waiting_ || finished_.load() || clock_ != nullptr) return false;
  --steps_;
  cv_.notify_all();
  return true;
}

void Player::send_to(const srf_engine::net::AppFilter& to) {
  std::lock_guard<std::mutex> sending(send_mutex_);
  std::vector<srf_engine::net::AppEntry> dropped;
  for (const auto& [id, name] : srf_engine::net::detail::known_apps())
    if (to_.matches(id, name) && !to.matches(id, name)) dropped.push_back({id, {}, 16, nullptr});
  if (!dropped.empty()) {
    const srf_engine::net::detail::PublishTargetScope to_apps{srf_engine::net::AppFilter(std::move(dropped))};
    for (const auto& [topic, stop] : moving_) stop();
  }
  to_ = to;
}

bool Player::seek(double time) {
  std::lock_guard<std::mutex> lock(mutex_);
  // 상태 토픽의 시각은 ms 로 반올림돼 있다: 그것으로 처음 · 끝을 부르면 그만큼 벗어난다
  if (time > start_ - 0.001 && time < end_ + 0.001) time = std::clamp(time, start_, end_);
  if (!(time >= start_ && time <= end_) || finished_.load() || (clock_ != nullptr && time < clock_->now())) return false;
  seek_ = time;
  steps_ = 0;
  cv_.notify_all();
  return true;
}

PlayerStatus Player::status() const {
  std::lock_guard<std::mutex> lock(mutex_);
  PlayerStatus out;
  out.state = finished_.load() ? PlayerState::Finished : waiting_ ? PlayerState::Waiting : paused_ ? PlayerState::Paused : PlayerState::Playing;
  out.time = seek_.value_or(now_locked());
  out.start = start_;
  out.end = end_;
  out.rate = rate_;
  if (waiting_ && delay_until_) out.delay_left = std::max(0.0, std::chrono::duration<double>(*delay_until_ - Clock::now()).count());
  out.played = played_.load();
  out.loops = loops_;
  out.loop = options_.loop;
  return out;
}

void Player::publish_status() {
  const PlayerStatus s = status();
  char text[320];
  std::snprintf(text, sizeof(text), "{\"state\":\"%s\",\"time\":%.3f,\"start\":%.3f,\"end\":%.3f,\"rate\":%g,\"delay_left\":%.1f,\"loop\":%s,\"loops\":%llu,\"played\":%llu}",
                std::string(to_string(s.state)).c_str(), s.time, s.start, s.end, s.rate, s.delay_left, s.loop ? "true" : "false",
                static_cast<unsigned long long>(s.loops), static_cast<unsigned long long>(s.played));
  context_->topics().publish(kStatusTopic, srf_engine::msgs::String{text}, srf_engine::QOS_LATCHED, "rosbag2_player");
}

// start_when 과 delay 를 기다린다. 그사이 멈추면 false
bool Player::wait_start() {
  publish_status();
  while (options_.start_when && !options_.start_when()) {
    if (stopping_.load()) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  std::unique_lock<std::mutex> lock(mutex_);
  if (options_.delay > 0.0) {
    delay_until_ = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(options_.delay));
    while (!stopping_.load() && Clock::now() < *delay_until_) {
      cv_.wait_until(lock, std::min(*delay_until_, Clock::now() + std::chrono::seconds(1)));
      lock.unlock();
      publish_status();
      lock.lock();
    }
  }
  waiting_ = false;
  anchor_locked(anchor_time_);
  changed_ = true;
  return !stopping_.load();
}

void Player::run() {
  if (options_.drive_clock && clock_ == nullptr) {
    system_log(srf_engine::LogLevel::Warn, "srf.bag", "drive_clock: the Context has no SimulatedTimeSource, so the clock is left alone");
  }
  const double from = anchor_time_, to = options_.playback_duration ? from + *options_.playback_duration : std::numeric_limits<double>::infinity();

  struct Kept {
    Channel channel;
    std::deque<std::pair<std::uint64_t, std::vector<std::uint8_t>>> messages;  // (시각, 바이트)
  };
  std::map<Source, Kept> latched;  // 지금 자리까지의 마지막 latched 값
  Tape tape(options_, shifts_);
  Message message;
  const std::string* path = nullptr;  // message 가 든 파일
  bool have = false;
  double reached = -std::numeric_limits<double>::infinity();  // 읽은 데까지의 시각
  double shown = -std::numeric_limits<double>::infinity();    // 마지막으로 낸 메시지의 시각: 하나 뒤로는 이 앞까지

  // 재생이 서면 로봇도 선다: 멈춤 · 끝 · 옮김 · 닫힘. 이번에 속도를 낸 토픽에만
  const auto stop_moving = [&] {
    std::lock_guard<std::mutex> sending(send_mutex_);
    const srf_engine::net::detail::PublishTargetScope to_apps(to_);
    for (const auto& [topic, stop] : moving_) stop();
    moving_.clear();
  };
  const auto watch_speed = [&](const std::string& topic, const std::string& type, const void* decoded, const srf_engine::QoS& qos) {
    const auto note = [&](const srf_engine::msgs::Twist& twist, auto zero) {
      if (twist.linear.x == 0.0 && twist.linear.y == 0.0 && twist.linear.z == 0.0 && twist.angular.x == 0.0 && twist.angular.y == 0.0 && twist.angular.z == 0.0) moving_.erase(topic);
      else moving_[topic] = [this, topic, qos, zero] { context_->topics().publish(topic, zero, qos); };
    };
    if (type == "geometry_msgs/Twist") {
      note(*static_cast<const srf_engine::msgs::Twist*>(decoded), srf_engine::msgs::Twist{});
    } else if (type == "geometry_msgs/TwistStamped") {
      auto zero = *static_cast<const srf_engine::msgs::TwistStamped*>(decoded);
      const auto twist = zero.twist;
      zero.twist = {};
      note(twist, zero);
    }
  };
  const auto publish = [&](const std::string& topic, const Channel& channel, const std::vector<std::uint8_t>& data) {
    std::lock_guard<std::mutex> sending(send_mutex_);
    const srf_engine::net::detail::PublishTargetScope to_apps(to_);
    const RecordedOrigin origin(channel);
    if (is_action_event(channel)) {
      auto event = srf_engine::net::decode_action_event(channel.topic, data.data(), data.size());
      if (!event) return;
      context_->topics().publish(topic, std::move(*event), srf_engine::QOS_KEEP_ALL);
      played_.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    const auto* codec = codec_of(channel);
    auto decoded = codec->decode(data.data(), data.size());
    if (!decoded) return;
    auto qos = qos_from(channel.metadata);
    // shortcut: 여러 곳이 낸 latched 토픽 (App 마다의 tf_static) 은 depth 를 더해 늦은 구독자도 저마다의 값을 받게 한다. 한 곳만 자꾸 새로 내면 다른 곳의 값이 밀려난다: 그런 녹화가 생기면 낸 곳마다 다른 App 으로 재생한다
    if (const auto depth = latched_depth_.find(topic); qos.latched() && qos.depth && depth != latched_depth_.end()) qos.depth = std::max(*qos.depth, depth->second);
    watch_speed(topic, channel.type, decoded.get(), qos);
    codec->publish(context_->topics(), topic, std::move(decoded), qos);
    played_.fetch_add(1, std::memory_order_relaxed);
  };
  const auto read = [&] {
    have = tape.next(message, path);
    if (have) reached = std::max(reached, seconds(message.log_time));
  };
  const auto remember = [&](const Message& seen, const std::string& from_path) {
    const auto qos = qos_from(seen.channel->metadata);
    if (!qos.latched()) return;
    auto& kept = latched[source_of(published(from_path, seen.channel->topic), *seen.channel)];
    kept.channel = *seen.channel;
    kept.messages.emplace_back(seen.log_time, seen.data);
    while (qos.depth && kept.messages.size() > std::max<std::size_t>(1, *qos.depth)) kept.messages.pop_front();
  };
  // time 앞을 건너뛰고, 그 안의 마지막 latched 값을 낸 차례대로 낸다. 다음 메시지는 time 이후의 첫 것
  //   still (멈춰 있다): latched 가 아닌 토픽도 마지막 값을 하나씩 낸다. 명령은 어느 때나 뺀다: 옮긴 것만으로 로봇이 움직이면 안 된다
  // 색인이 있으면 그 자리로 바로 간다. 없으면 (옛 녹화 · 끊긴 녹화) 파일을 차례로 읽는다: 큰 녹화는 몇 초
  const auto skip_to = [&](double time, bool still) {
    std::map<Source, Kept> last;  // still 일 때, latched 가 아닌 것
    const auto note = [&](const Message& seen, const std::string& from_path) {
      remember(seen, from_path);
      shown = std::max(shown, seconds(seen.log_time));
      const Channel& channel = *seen.channel;
      if (still && !qos_from(channel.metadata).latched()) {
        Source source = source_of(published(from_path, channel.topic), channel);
        if (channel.type == "tf2_msgs/TFMessage") {  // 한 노드가 좌표계를 나눠 낸다: 토픽의 마지막 하나로는 모자란다
          if (const auto decoded = codec_of(channel)->decode(seen.data.data(), seen.data.size()))
            for (const auto& transform : static_cast<const srf_engine::msgs::TFMessage*>(decoded.get())->transforms) source.push_back(transform.child_frame_id);
        }
        auto& kept = last[std::move(source)];
        if (kept.messages.empty()) {
          kept.channel = channel;
          kept.messages.emplace_back();
        }
        kept.messages.front() = {seen.log_time, seen.data};
      }
    };
    // shortcut: 좌표계를 나눠 내는 tf 는 마지막 100 개를 본다 — 그보다 드물게 나오는 좌표계가 있으면 멈춘 화면에서 빠진다. 그때는 시간으로 찾는다
    const auto want = [&](const Channel& channel) -> std::size_t {
      const auto qos = qos_from(channel.metadata);
      if (qos.latched()) return qos.depth ? std::max<std::size_t>(1, *qos.depth) : std::numeric_limits<std::size_t>::max();
      return !still ? 0 : channel.type == "tf2_msgs/TFMessage" ? 100 : 1;
    };
    if (time <= reached || !have || time > seconds(message.log_time) + 1.0) {
      latched.clear();
      shown = -std::numeric_limits<double>::infinity();
      have = false;
      reached = -std::numeric_limits<double>::infinity();
      if (!tape.seek(time, want, note)) {
        tape.rewind();
        latched.clear();
        last.clear();
      }
    }
    if (!have) read();
    while (have && seconds(message.log_time) < time && !stopping_.load()) {
      note(message, *path);
      read();
    }
    if (!still) shown = time;  // 토픽마다의 마지막 값은 안 봤다
    if (clock_ != nullptr) clock_->set(time);
    std::multimap<std::uint64_t, std::pair<const Source*, std::pair<const Channel*, const std::vector<std::uint8_t>*>>> order;
    for (const auto* values : {&latched, &last})
      for (const auto& [source, kept] : *values) {
        if (is_command(source.front(), kept.channel.type) || is_command(kept.channel.topic, kept.channel.type)) continue;
        for (const auto& [at, data] : kept.messages) order.emplace(at, std::pair{&source, std::pair{&kept.channel, &data}});
      }
    for (const auto& [at, entry] : order) publish(entry.first->front(), *entry.second.first, *entry.second.second);
  };

  try {
    auto next_status = Clock::now();
    if (wait_start()) skip_to(from, is_paused());
    std::unique_lock<std::mutex> lock(mutex_);
    anchor_locked(anchor_time_);
    while (!stopping_.load()) {
      if (changed_ || Clock::now() >= next_status) {
        changed_ = false;
        next_status = Clock::now() + std::chrono::seconds(1);
        lock.unlock();
        publish_status();
        lock.lock();
        continue;
      }
      if (!moving_.empty() && (seek_ || (paused_ && steps_ == 0))) {
        lock.unlock();
        stop_moving();
        lock.lock();
        continue;
      }
      if (seek_) {
        const double time = *seek_;
        const bool still = paused_;
        lock.unlock();
        skip_to(time, still);
        lock.lock();
        anchor_locked(time);
        if (seek_ == time) seek_.reset();
        changed_ = true;
        continue;
      }
      if (paused_ && steps_ < 0) {  // 하나 뒤로: 마지막으로 낸 메시지 바로 앞의 화면
        ++steps_;
        const double last = shown;
        lock.unlock();
        if (std::isfinite(last)) skip_to(last, true);
        lock.lock();
        anchor_locked(std::max(start_, shown));
        changed_ = true;
        continue;
      }
      const double at = have ? seconds(message.log_time) : 0.0;
      if ((!have || at > to) && !(paused_ && steps_ == 0)) {  // 멈춰 있으면 끝에서도 기다린다: 뒤로 갈 수 있다
        if (!options_.loop) break;
        ++loops_;
        lock.unlock();
        reached = std::numeric_limits<double>::infinity();
        skip_to(from, false);
        lock.lock();
        anchor_locked(from);
        changed_ = true;
        if (!have || seconds(message.log_time) > to) break;  // 낼 것이 없다: 끝없이 돌지 않는다
        continue;
      }
      const bool step = paused_ && steps_ > 0;
      if (!step && (paused_ || (!options_.as_fast_as_possible && now_locked() < at))) {
        auto wake = next_status;
        if (!paused_) wake = std::min(wake, anchor_wall_ + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(std::min(3600.0, (at - anchor_time_) / rate_) + 1e-6)));
        cv_.wait_until(lock, wake);
        continue;
      }
      if (step) {
        --steps_;
        changed_ = true;
      }
      if (step || options_.as_fast_as_possible) anchor_locked(std::max(anchor_time_, at));
      lock.unlock();
      if (clock_ != nullptr) clock_->set(std::max(at, clock_->now()));
      publish(published(*path, message.channel->topic), *message.channel, message.data);
      remember(message, *path);
      shown = at;
      read();
      lock.lock();
    }
  } catch (const std::exception& error) {
    system_log(srf_engine::LogLevel::Error, "srf.bag", "play failed: %s", error.what());
  }
  stop_moving();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    anchor_time_ = now_locked();
    finished_.store(!stopping_.load());
  }
  cv_.notify_all();
  if (finished_.load()) publish_status();
  if (!options_.quiet && finished_.load()) {
    system_log(srf_engine::LogLevel::Info, "srf.bag", "played %zu file(s): %llu messages", options_.paths.size(),
               static_cast<unsigned long long>(played_.load()));
  }
}

bool Player::wait_finished(double timeout_seconds) {
  std::unique_lock<std::mutex> lock(mutex_);
  const auto done = [this] { return finished_.load() || stopping_.load(); };
  if (timeout_seconds < 0.0) {
    cv_.wait(lock, done);
  } else {
    cv_.wait_for(lock, std::chrono::duration<double>(timeout_seconds), done);
  }
  return finished_.load();
}

void Player::shutdown() {
  e_stop_.cancel();
  while (e_stop_line_ && !e_stop_line_->wait_running(2.0)) {}  // cancel() does not wait, and the callback uses this
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_.store(true);
  }
  cv_.notify_all();
  if (thread_.joinable()) {
    thread_.join();
  }
  for (auto& service : services_) service.destroy();
  services_.clear();
  context_ = nullptr;
}

}  // namespace srf::bag
