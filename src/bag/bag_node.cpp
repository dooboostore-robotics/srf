#include "srf/bag/bag_node.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <utility>

#include "srf/bag/mcap.hpp"
#include "srf_engine/context.hpp"
#include "srf_engine/net/net_peer.hpp"
#include "srf_engine/net/origin.hpp"
#include "srf_engine/util/i18n.hpp"

namespace srf::bag {

namespace fs = std::filesystem;
using srf_engine::Json;
using srf_engine::msgs::String;

namespace {

double seconds(std::uint64_t ns) { return static_cast<double>(ns) * 1e-9; }

Json free_bytes(const std::string& folder) {
  std::error_code error;
  fs::path at(folder);
  while (!fs::exists(at, error) && at.has_relative_path()) at = at.parent_path();
  const auto space = fs::space(at, error);
  return error ? Json() : Json(static_cast<double>(space.available));
}

Json names_json(const std::vector<std::string>& names) {
  Json out = Json::array();
  for (const auto& name : names) out.push(name);
  return out;
}

bool inside(const fs::path& folder, const fs::path& file) {
  return std::mismatch(folder.begin(), folder.end(), file.begin(), file.end()).first == folder.end();
}

enum class Moves { No, Wheels, Goal, Arm, Other };
Moves moves(const std::string& topic, const std::string& type) {
  if (!is_command(topic, type)) return Moves::No;
  if (type.starts_with("geometry_msgs/Twist")) return Moves::Wheels;
  const auto has = [&](const char* word) { return topic.find(word) != std::string::npos; };
  if (has("arm") || has("joint") || has("gripper") || has("trajectory") || type == "sensor_msgs/JointState") return Moves::Arm;
  return has("goal") || has("initialpose") || has("target") ? Moves::Goal : Moves::Other;
}

}  // namespace

BagNode::BagNode(srf_engine::Context& context, BagNodeOptions options) : Node(context, "bag"), folder_(std::move(options.folder)) {
  folder_ = declare_parameter<std::string>("folder", folder_);
  if (folder_.empty()) throw std::invalid_argument(srf_engine::i18n::english("srf.bag_node.bag_the_folder_is_empty"));
  folder_ = fs::absolute(folder_).lexically_normal().string();
  const auto serve = [this](const char* name, auto act) {
    create_service<String, String>(name, [act](const String& request) {
      const srf_engine::net::detail::PublishTargetScope everyone{{}};  // 화면이 "이 App 의 것" 을 고르고 불러도, 여기서 내는 상태는 모두에게
      Json reply = Json::object();
      try {
        const auto parsed = request.data.empty() ? std::optional<Json>(Json::object()) : Json::parse(request.data);
        if (!parsed || !parsed->is_object()) throw std::invalid_argument(srf_engine::i18n::english("srf.bag_node.bag_the_request_is_not"));
        reply = act(*parsed);
        reply["ok"] = true;
      } catch (const std::exception& error) {
        reply = Json::object();
        reply["ok"] = false;
        reply["error"] = std::string(error.what());
      }
      return String{reply.dump()};
    });
  };
  const auto named = [](std::string file) {
    Json out = Json::object();
    out["file"] = std::move(file);
    return out;
  };
  serve("bag/list", [this](const Json&) { return list(); });
  serve("bag/inspect", [this](const Json& request) { return inspect(request["file"].as_string()); });
  serve("bag/open", [this](const Json& request) { return open(request); });
  serve("bag/close", [this](const Json&) { return close(), Json::object(); });
  serve("bag/record", [this, named](const Json&) { return named(record()); });
  serve("bag/stop_record", [this, named](const Json&) { return named(stop_record()); });
  create_wall_timer(std::chrono::duration<double>(Recorder::kFollowEvery).count(), [this] {
    std::lock_guard<std::mutex> lock(mutex_);
    if (recorder_) recorder_->follow();  // 새로 온 App 의 토픽 · 서비스도
  });
  create_wall_timer(1.0, [this] { publish_status(); });  // 재생이 시계를 몰아도 (drive_clock) 녹화는 진짜 시간으로 센다
  publish_status();
}

BagNode::~BagNode() {
  shutdown();  // 콜백이 아래 멤버를 만지지 못하게
  if (player_) player_->shutdown();
  if (recorder_) recorder_->shutdown();
}

std::string BagNode::path_of(const std::string& file) const {
  std::error_code error;
  const auto folder = fs::canonical(folder_, error);
  const auto path = error ? fs::path() : fs::canonical(folder / file, error);  // 링크까지 푼 진짜 자리
  if (file.empty() || error || !inside(folder, path) || !fs::is_regular_file(path, error) || path.extension() != ".mcap")
    throw srf_engine::i18n::Error("srf.bag_node.no_such_recording_in", folder_.c_str(), file.c_str());
  return path.string();
}

Json BagNode::list() const {
  Json out = Json::object(), files = Json::array();
  out["folder"] = folder_;
  out["free"] = free_bytes(folder_);
  std::vector<std::pair<double, Json>> found;
  std::error_code error;
  for (fs::directory_iterator it(folder_, error), end; !error && it != end; it.increment(error)) {
    const std::string name = it->path().filename().string();
    try {
      const auto path = path_of(name);
      const auto summary = summary_of(path, false);  // 파일 끝만 읽는다
      Json one = Json::object();
      one["name"] = name;
      one["bytes"] = static_cast<double>(fs::file_size(path));
      one["complete"] = summary.complete;
      one["start"] = seconds(summary.start);
      one["duration"] = seconds(summary.end - summary.start);
      const auto written = std::chrono::duration<double>(fs::last_write_time(path).time_since_epoch()).count();
      found.emplace_back(written, std::move(one));
    } catch (const std::exception&) {  // MCAP 이 아니거나 폴더 밖을 가리킨다: 보이지 않는다
    }
  }
  std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });  // 새것부터
  for (auto& [written, one] : found) files.push(std::move(one));
  out["files"] = files;
  return out;
}

Json BagNode::inspect(const std::string& file) const {
  const std::string path = path_of(file);
  const auto summary = summary_of(path);
  std::set<std::string> live;
  if (const auto* network = context().peer_network(); network != nullptr)
    for (const auto& [topic, type] : network->remote_topics()) live.insert(topic);
  Json out = Json::object(), topics = Json::array();
  std::map<Moves, Json> commands;
  for (const auto kind : {Moves::Wheels, Moves::Goal, Moves::Arm, Moves::Other}) commands.emplace(kind, Json::array());
  std::map<std::string, std::uint64_t> counts;  // 한 토픽에 낸 App 마다 채널이 하나씩
  for (const auto& channel : summary.channels) counts[channel.topic] += summary.counts.at(channel.id);
  std::set<std::string> seen;
  Json same = Json::array(), slam = Json::array();
  for (const auto& channel : summary.channels) {
    if (!seen.insert(channel.topic).second) continue;
    const auto kind = playable(channel) ? moves(channel.topic, channel.type) : Moves::No;
    Json one = Json::object();
    one["name"] = channel.topic;
    one["type"] = channel.type;
    one["count"] = static_cast<double>(counts[channel.topic]);
    one["playable"] = playable(channel);
    one["command"] = kind != Moves::No;
    topics.push(std::move(one));
    if (kind != Moves::No) commands.at(kind).push(channel.topic);
    if (!playable(channel) || live.count(channel.topic) == 0) continue;
    same.push(channel.topic);
    if (is_slam_input(channel.type) && channel.topic != "tf_static") slam.push(channel.topic);
  }
  out["file"] = file;
  out["start"] = seconds(summary.start);
  out["end"] = seconds(summary.end);
  out["topics"] = topics;
  out["wheels"] = commands.at(Moves::Wheels);
  out["goals"] = commands.at(Moves::Goal);
  out["arm"] = commands.at(Moves::Arm);
  out["others"] = commands.at(Moves::Other);
  out["same_name"] = same;
  out["slam_inputs"] = slam;
  if (const auto apps = summary.metadata.find(kRecordedApps); apps != summary.metadata.end()) out["apps"] = apps->second.at("apps");
  // 시간 막대의 눈금: 목표를 낸 때. 색인으로 그 토픽만 읽는다 (색인이 없는 옛 녹화 · 끊긴 녹화는 처음부터 다 읽어야 해서 안 낸다)
  Json marks = Json::array();
  Reader reader(path);
  (void)reader.seek(summary.end, [](const Channel& channel) { return moves(channel.topic, channel.type) == Moves::Goal ? std::size_t{200} : std::size_t{0}; },
                    [&](const Message& message) {
                      Json mark = Json::object();
                      mark["time"] = seconds(message.log_time);
                      mark["topic"] = message.channel->topic;
                      marks.push(std::move(mark));
                    });
  out["marks"] = marks;
  return out;
}

// 고른 App 가운데 지금 붙어 있는 것 (id 로) 과 그 이름. 나중에 붙은 로봇이 도는 재생의 명령을 받아 움직이면 안 된다. 하나도 없으면 이 App 안에서만
std::pair<srf_engine::net::AppFilter, std::vector<std::string>> BagNode::receivers() const {
  const srf_engine::net::AppFilter chosen(apps_);
  std::vector<srf_engine::net::AppEntry> to{{context().id(), {}, 16, nullptr}};
  std::set<std::string> names;
  if (const auto* network = context().peer_network())
    for (const auto& peer : network->peers()) {
      if (!chosen.matches(peer.id, peer.name)) continue;
      to.push_back({peer.id, {}, 16, nullptr});
      names.insert(peer.name);
    }
  return {srf_engine::net::AppFilter(std::move(to)), {names.begin(), names.end()}};
}

void BagNode::choose_apps(std::vector<std::string> apps, std::optional<std::int64_t> replay) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    (void)srf_engine::net::AppFilter(apps);  // 글이 틀리면 여기서
    apps_ = std::move(apps);
    if (!player_ || (replay && *replay != playing_["id"].as_int()) || playing_["only_here"].as_bool()) return;
    const auto [to, names] = receivers();
    player_->send_to(to);
    playing_["apps"] = names_json(names);
  }
  publish_status();
}

Json BagNode::open(const Json& request) {
  PlayerOptions options;
  const std::string file = request["file"].as_string();
  options.path = path_of(file);
  options.quiet = true;
  options.start_paused = request["paused"].as_bool(false);
  options.start_offset = request["start_offset"].as_double(0.0);
  if (request["topics"].is_array())
    for (const auto& topic : request["topics"].as_array()) options.topics.push_back(topic.as_string());
  const bool only_here = request["only_here"].as_bool(false);
  if (only_here) options.to = srf_engine::net::app_id(context().id());
  auto player = std::make_unique<Player>(options);  // 값이 틀리면 여기서: 돌던 재생은 그대로
  Json opened = Json::object();
  opened["file"] = file;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (player_) player_->shutdown();  // 서비스 이름이 같아 둘이 같이 못 돈다
    player_.reset();
    const auto [to, names] = receivers();
    if (!only_here) player->send_to(to);
    player->start(context());
    player->ready();
    player_ = std::move(player);
    playing_ = Json::object();
    playing_["file"] = file;
    playing_["id"] = opened["id"] = ++opened_;
    playing_["only_here"] = only_here;
    playing_["apps"] = names_json(only_here ? std::vector<std::string>{} : names);
    playing_["topics"] = request["topics"].is_array() ? request["topics"] : Json::array();
  }
  publish_status();
  return opened;
}

void BagNode::close() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (player_) player_->shutdown();
    player_.reset();
    playing_ = Json();
  }
  publish_status();
}

std::string BagNode::record() {
  std::string file;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (recorder_) throw srf_engine::i18n::Error("srf.bag_node.already_recording", recording_.c_str());
    fs::create_directories(folder_);
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char name[40];
    std::strftime(name, sizeof(name), "run-%Y%m%d-%H%M%S.mcap", &local);
    RecorderOptions options;
    options.path = (fs::path(folder_) / name).string();
    options.quiet = true;
    options.from = srf_engine::net::AppFilter(apps_);
    auto recorder = std::make_unique<Recorder>(options);
    recorder->start(context());  // 못 열면 여기서
    recorder->follow();
    recorder_ = std::move(recorder);
    recording_ = file = name;
    recorded_apps_ = apps_;
    record_start_ = std::chrono::steady_clock::now();
  }
  publish_status();
  return file;
}

std::string BagNode::stop_record() {
  std::string file, error;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!recorder_) throw std::runtime_error(srf_engine::i18n::english("srf.bag_node.not_recording"));
    recorder_->shutdown();
    error = recorder_->stats().error;
    recorder_.reset();
    file = std::exchange(recording_, {});
  }
  publish_status();
  if (!error.empty()) throw srf_engine::i18n::Error("srf.bag_node.the_end_of_is_missing", file.c_str(), error.c_str());
  return file;
}

void BagNode::publish_status() {
  Json out = Json::object();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    out["free"] = free_bytes(folder_);
    std::set<std::string> attached;  // 재생이 갈 수 있는 App (녹화 속 App 은 화면의 목록에 보여도 붙어 있지 않다)
    if (const auto* network = context().peer_network()) for (const auto& peer : network->peers()) attached.insert(peer.name);
    out["attached"] = names_json({attached.begin(), attached.end()});
    out["playing"] = Json();
    out["recording"] = Json();
    if (player_) {
      out["playing"] = playing_;
    }
    if (recorder_) {
      const auto stats = recorder_->stats();
      if (stats.error.empty()) record_seconds_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - record_start_).count();
      Json recording = Json::object();
      recording["file"] = recording_;
      recording["apps"] = names_json(recorded_apps_);
      recording["seconds"] = record_seconds_;
      recording["bytes"] = static_cast<double>(stats.bytes);
      recording["messages"] = static_cast<double>(stats.recorded);
      recording["dropped"] = static_cast<double>(stats.dropped);
      recording["undelivered"] = static_cast<double>(stats.undelivered);
      recording["unsupported"] = static_cast<double>(stats.unsupported);
      recording["behind"] = stats.behind;
      if (!stats.error.empty()) recording["error"] = stats.error;
      out["recording"] = recording;
    }
  }
  publish("bag/status", String{out.dump()}, srf_engine::QOS_LATCHED);
}

}  // namespace srf::bag
