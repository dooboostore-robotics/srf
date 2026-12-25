#include "summary.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>

#include "../common.hpp"
#include "../terminal.hpp"
#include "srf/bag/player.hpp"
#include "srf/bag/recorder.hpp"
#include "srf_engine/msgs.hpp"
#include "srf_engine/net/origin.hpp"
#include "srf_engine/net/topic_codec.hpp"

namespace srf::cli {

namespace {

namespace msgs = srf_engine::msgs;

double quantile(std::vector<double> values, double q) {
  if (values.empty()) return 0.0;
  const auto at = values.begin() + static_cast<std::ptrdiff_t>(q * static_cast<double>(values.size() - 1));
  std::nth_element(values.begin(), at, values.end());
  return *at;
}
double median(std::vector<double> values) { return quantile(std::move(values), 0.5); }
double length(const msgs::Vector3& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
double turned(double angle) { return std::remainder(angle, 2.0 * M_PI); }

// 몰아서 내는 토픽 (여러 노드의 diagnostics) 은 가운데 간격이 덩어리 안의 짧은 간격이라, 짧은 것을 빼고 보통 간격을 잡는다
double usual_interval(const std::vector<double>& intervals) {
  double sum = 0.0;
  for (const double interval : intervals) sum += interval;
  std::vector<double> kept;
  for (const double interval : intervals)
    if (interval * 5.0 * static_cast<double>(intervals.size()) >= sum) kept.push_back(interval);
  // 거의 다 빠졌으면 덩어리가 아니라 한 번의 긴 끊김이 평균을 키운 것이다
  return median(kept.size() * 20 < intervals.size() ? intervals : kept);
}

// 한 곳에서 고르게 나오는 토픽 (센서 · odom). 나머지 (diagnostics · rosout · 글) 는 여러 노드가 섞이거나 일이 있을 때만 나온다
bool steady(const std::string& type) { return type.rfind("sensor_msgs/", 0) == 0 || type == "nav_msgs/Odometry" || type == "tf2_msgs/TFMessage"; }

// header 로 시작하는 타입의 시각. 본문을 풀지 않고 앞 8 바이트만 읽는다 (topic_codec 은 header.stamp 를 맨 앞에 쓴다)
std::optional<double> stamp_of(const srf::bag::Message& message) {
  const std::string& type = message.channel->type;
  const bool header = type.rfind("sensor_msgs/", 0) == 0 || type == "nav_msgs/Odometry" ||
                      (type.rfind("geometry_msgs/", 0) == 0 && type.size() > 7 && type.compare(type.size() - 7, 7, "Stamped") == 0);
  if (!header || message.channel->message_encoding != "srf" || message.data.size() < 8) return std::nullopt;
  std::uint64_t bits = 0;
  for (int i = 0; i < 8; ++i) bits |= static_cast<std::uint64_t>(message.data[static_cast<std::size_t>(i)]) << (8 * i);
  double stamp = 0.0;
  std::memcpy(&stamp, &bits, sizeof(stamp));
  return std::isfinite(stamp) && stamp > 0.0 ? std::optional(stamp) : std::nullopt;
}

// 또렷함: 네 줄마다 한 줄, 이웃 화소와의 차이 (Laplacian) 의 제곱 평균. 같은 장면끼리만 견줄 수 있다
double sharpness(const msgs::Image& image) {
  const std::size_t width = image.width, height = image.height, step = image.step;
  if (width < 3 || height < 3 || step < width * 3 || image.data.size() < step * height) return 0.0;
  double sum = 0.0;
  std::size_t count = 0;
  for (std::size_t y = 1; y + 1 < height; y += 4) {
    const std::uint8_t* row = image.data.data() + y * step + 1;  // 초록
    long long line = 0;
    for (std::size_t x = 1; x + 1 < width; ++x) {
      const std::uint8_t* at = row + 3 * x;
      const int d = 4 * at[0] - at[-3] - at[3] - at[-static_cast<std::ptrdiff_t>(step)] - at[step];
      line += d * d;
    }
    sum += static_cast<double>(line);
    count += width - 2;
  }
  return sum / static_cast<double>(count);
}

double empty_share(const msgs::Image& image) {
  const std::size_t pixels = image.data.size() / 2;
  std::size_t empty = 0;
  for (std::size_t i = 0; i < pixels; ++i) empty += image.data[2 * i] == 0 && image.data[2 * i + 1] == 0 ? 1 : 0;
  return pixels > 0 ? static_cast<double>(empty) / static_cast<double>(pixels) : 0.0;
}

// shortcut: 앞뒤 1초쯤 (15 장씩) 과 견준다 — 처음부터 끝까지 흐린 녹화는 못 가린다. 초점까지 보려면 기준 영상이 있어야 한다
double blurred_share(const std::vector<double>& sharp) {
  std::size_t blurred = 0;
  for (std::size_t i = 0; i < sharp.size(); ++i) {
    const std::size_t from = i > 15 ? i - 15 : 0, to = std::min(sharp.size(), i + 16);
    blurred += sharp[i] < 0.4 * median({sharp.begin() + static_cast<std::ptrdiff_t>(from), sharp.begin() + static_cast<std::ptrdiff_t>(to)}) ? 1 : 0;
  }
  return static_cast<double>(blurred) / static_cast<double>(sharp.size());
}

struct ImageTrack {
  ImageSummary summary;
  std::vector<double> stamps, sharp, empty;
};
struct ImuTrack {
  ImuSummary summary;
  std::vector<double> accel, off;    // 크기 · 앞뒤 값의 가운데에서 벗어난 크기
  std::deque<msgs::Vector3> recent;  // 마지막 셋
};
struct ScanTrack {
  ScanSummary summary;
  std::vector<double> valid;
  std::uint64_t beams = 0, spikes = 0;
};
using Series = std::vector<Sample>;

// 토픽 이름으로 찾고, 없으면 끝에 더한다 (처음 나온 차례)
template <class Track>
Track& track_of(std::vector<Track>& tracks, const std::string& topic) {
  for (auto& track : tracks)
    if (track.summary.topic == topic) return track;
  tracks.emplace_back().summary.topic = topic;
  return tracks.back();
}

void finish(ImageTrack& track) {
  auto& out = track.summary;
  std::vector<double> intervals;
  for (std::size_t i = 1; i < track.stamps.size(); ++i)
    if (track.stamps[i] > track.stamps[i - 1]) intervals.push_back(track.stamps[i] - track.stamps[i - 1]);
  if (const double period = median(intervals); period > 0.0)
    for (const double interval : intervals) out.missing += static_cast<std::uint64_t>(std::max(0.0, std::round(interval / period) - 1.0));
  if (track.sharp.size() >= 10) out.blurred = blurred_share(track.sharp);
  if (!track.empty.empty()) out.empty = median(track.empty), out.empty_worst = quantile(track.empty, 1.0);
}

// 깊이마다 짝이 되는 색 영상: 이름의 첫 마디 (camera/…) 가 같은 것
void pair_with_color(std::vector<ImageTrack>& images) {
  const auto root = [](const std::string& topic) { return topic.substr(0, topic.find('/')); };
  for (auto& depth : images) {
    if (depth.empty.empty()) continue;
    for (const auto& color : images) {
      if (!color.empty.empty() || root(color.summary.topic) != root(depth.summary.topic) || color.stamps.empty()) continue;
      auto stamps = color.stamps;
      std::sort(stamps.begin(), stamps.end());
      std::vector<double> offsets;
      for (const double stamp : depth.stamps) {
        const auto next = std::lower_bound(stamps.begin(), stamps.end(), stamp);
        double best = next == stamps.end() ? 1e18 : *next - stamp;
        if (next != stamps.begin()) best = std::min(best, stamp - *std::prev(next));
        offsets.push_back(best);
      }
      depth.summary.color = color.summary.topic;
      depth.summary.color_offset = median(offsets);
      depth.summary.color_offset_worst = quantile(offsets, 0.99);
      break;
    }
  }
}

void see(ImuTrack& track, const msgs::Imu& imu) {
  const double accel = length(imu.linear_acceleration), gyro = length(imu.angular_velocity);
  if (!std::isfinite(accel) || !std::isfinite(gyro)) {
    ++track.summary.invalid;
    return;
  }
  track.accel.push_back(accel);
  track.summary.accel_max = std::max(track.summary.accel_max, accel);
  track.summary.gyro_max = std::max(track.summary.gyro_max, gyro);
  track.recent.push_back(imu.linear_acceleration);
  if (track.recent.size() < 3) return;
  const auto &a = track.recent[0], &b = track.recent[1], &c = track.recent[2];
  track.off.push_back(length({b.x - (a.x + c.x) / 2, b.y - (a.y + c.y) / 2, b.z - (a.z + c.z) / 2}));
  track.recent.pop_front();
}

void see(ScanTrack& track, const msgs::LaserScan& scan) {
  const auto ok = [&](float range) { return std::isfinite(range) && range >= scan.range_min && range <= scan.range_max && range > 0.0F; };
  std::size_t valid = 0;
  for (std::size_t i = 0; i < scan.ranges.size(); ++i) {
    const float range = scan.ranges[i];
    if (!ok(range)) continue;
    if (track.beams == 0) track.summary.nearest = range;
    ++valid, ++track.beams;
    track.summary.nearest = std::min<double>(track.summary.nearest, range);
    track.summary.farthest = std::max<double>(track.summary.farthest, range);
    if (i == 0 || i + 1 == scan.ranges.size()) continue;
    const float left = scan.ranges[i - 1], right = scan.ranges[i + 1];
    track.spikes += ok(left) && ok(right) && std::abs(left - right) < 0.1F && std::abs(range - (left + right) / 2) > 0.5F ? 1 : 0;
  }
  if (!scan.ranges.empty()) track.valid.push_back(static_cast<double>(valid) / static_cast<double>(scan.ranges.size()));
}

void finish(OdomSummary& odom) {
  const auto& path = odom.path;
  if (path.empty()) return;
  PathPoint anchor = path.front();
  std::size_t back = 0;
  double still_since = path.front().time;
  const auto end_stop = [&](double now) {
    if (now - still_since > 1.0) ++odom.stops, odom.stopped += now - still_since;
  };
  for (std::size_t i = 1; i < path.size(); ++i) {
    const auto &p = path[i], &q = path[i - 1];
    const double step = std::hypot(p.x - q.x, p.y - q.y), dt = p.time - q.time;
    // shortcut: 3 m/s 를 넘는 것을 튐으로 본다 — 더 빠른 드론을 녹화하면 한계를 옵션으로
    if (step > 0.1 && step > 3.0 * dt) {
      ++odom.jumps;
      odom.max_jump = std::max(odom.max_jump, step);
      anchor = p, back = i, still_since = p.time;
      continue;
    }
    if (const double moved = std::hypot(p.x - anchor.x, p.y - anchor.y); moved >= 0.02) odom.distance += moved, anchor = p;  // 가만히 있을 때의 잡음은 거리가 아니다
    while (back + 1 < i && p.time - path[back + 1].time >= 0.5) ++back;
    const double window = p.time - path[back].time;
    if (window < 0.4) continue;
    const double speed = std::hypot(p.x - path[back].x, p.y - path[back].y) / window;
    odom.max_speed = std::max(odom.max_speed, speed);
    if (speed > 0.02 || std::abs(turned(p.yaw - path[back].yaw)) / window > 0.05) {
      end_stop(p.time);
      still_since = p.time;
    }
  }
  end_stop(path.back().time);
}

// 명령을 0 ~ 1초 밀어 보며 실제 값과 가장 잘 맞는 늦음을 찾는다. hold: 이 시간이 지난 명령은 0 이다 (속도), 0 이면 마지막 명령이 남는다 (관절)
void follow(BagSummary& summary, std::string name, std::string unit, const Series& command, const Series& actual, double hold) {
  const auto changes = [](const Series& series) { return std::any_of(series.begin(), series.end(), [&](const Sample& s) { return std::abs(s.value - series.front().value) > 1e-3; }); };
  if (command.size() < 5 || actual.size() < 20 || !changes(command)) return;
  FollowSummary best;
  best.error = -1.0;
  for (int shift = 0; shift <= 50; ++shift) {
    const double delay = 0.02 * shift;
    double sum = 0.0, worst = 0.0;
    std::size_t at = 0, count = 0;
    for (const auto& sample : actual) {
      const double time = sample.time - delay;
      if (time < command.front().time || (hold == 0.0 && time > command.back().time + 1.0)) continue;
      while (at + 1 < command.size() && command[at + 1].time <= time) ++at;
      const double wanted = hold > 0.0 && time - command[at].time > hold ? 0.0 : command[at].value;
      const double off = std::abs(sample.value - wanted);
      sum += off * off, worst = std::max(worst, off), ++count;
    }
    if (count < 20) return;
    if (const double error = std::sqrt(sum / static_cast<double>(count)); best.error < 0.0 || error < best.error) best.error = error, best.worst = worst, best.delay = delay;
  }
  best.name = std::move(name), best.unit = std::move(unit), best.command = command, best.actual = actual;
  summary.follows.push_back(std::move(best));
}

}  // namespace

void Missing::add(const std::map<std::string, srf::bag::Metadata>& metadata) {
  for (const auto& [name, values] : metadata)
    if (name.starts_with("srf.link/")) links[name.substr(9)] = {values.at("undelivered"), values.at("events"), values.at("breaks")};
  if (const auto found = metadata.find(srf::bag::kRecordedApps); found != metadata.end()) apps = found->second.at("apps");
  for (const auto& [name, counts] : {std::pair{"srf.dropped", &dropped}, std::pair{"srf.unsupported", &unsupported}, std::pair{"srf.withheld", &withheld}, std::pair{"srf.withheld_contents", &contents}})
    if (const auto found = metadata.find(name); found != metadata.end())
      for (const auto& [topic, count] : found->second) (*counts)[topic] = std::max<std::uint64_t>((*counts)[topic], std::strtoull(count.c_str(), nullptr, 10));  // 나눈 파일마다 이어 센 수다
}

std::vector<std::string> Missing::lines() const {
  std::vector<std::string> out;
  if (!apps.empty()) out.push_back(text("srf.summary.recorded_only_what_these_apps", apps.c_str()));
  for (const auto& [topic, count] : dropped) out.push_back(text("srf.summary.messages_were_dropped_while_recording", topic.c_str(), grouped(count).c_str()));
  for (const auto& [app, counts] : links) out.push_back(text("srf.summary.messages_did_not_reach_the", app.c_str(), counts[0].c_str(), counts[1].c_str(), counts[2].c_str()));
  for (const auto& [topic, count] : unsupported) out.push_back(count == 0 ? text("srf.summary.could_not_be_recorded_unknown", topic.c_str()) : text("srf.summary.messages_could_not_be_recorded", topic.c_str(), grouped(count).c_str()));
  for (const auto& [topic, count] : withheld) out.push_back(text("srf.summary.left_out_on_purpose_it", topic.c_str(), grouped(count).c_str()));
  std::string names;
  for (const auto& [name, count] : contents) names += (names.empty() ? "" : ", ") + name;
  if (!contents.empty()) out.push_back(text("srf.summary.contents_left_out_on_purpose", names.c_str()));
  return out;
}

BagSummary summarize(const std::vector<std::string>& paths) {
  BagSummary summary;
  summary.files = paths;
  struct Times {
    std::vector<std::uint64_t> log;
    std::vector<double> late;
  };
  std::map<std::pair<std::string, std::string>, std::size_t> index;  // (토픽, 타입) → topics의 자리
  std::vector<Times> times;
  std::vector<ImageTrack> images;
  std::vector<ImuTrack> imus;
  std::vector<ScanTrack> scans;
  std::map<std::string, std::vector<msgs::Twist>> twists;
  std::map<std::string, std::vector<double>> twist_times;
  std::map<std::string, std::size_t> nodes;  // srf.node/… → 파라미터 수
  std::map<std::pair<std::string, std::int64_t>, double> open_calls;  // 답을 기다리는 요청 → 시각
  std::map<std::string, std::map<std::string, Series>> joints;  // 토픽 → 관절 → 자리
  for (const auto& path : paths) {
    srf::bag::Reader reader(path);
    summary.file_bytes += std::filesystem::file_size(path);
    srf::bag::Message message;
    struct Source {
      std::size_t topic = 0, origin = 0;
      std::uint64_t log = 0;
      double stamp = 0.0;
    };
    std::map<std::uint16_t, Source> sources;  // 이 파일의 채널마다: 토픽 · 보낸 곳의 자리, 마지막 시각들
    while (reader.next(message)) {
      const auto& channel = *message.channel;
      const auto [source, first_time] = sources.try_emplace(channel.id);
      if (first_time) {
        const auto [found, created] = index.try_emplace({channel.topic, channel.type}, summary.topics.size());
        const auto meta = [&](const char* name) { const auto it = channel.metadata.find(name); return it == channel.metadata.end() ? std::string() : it->second; };
        if (created) {
          auto& topic = summary.topics.emplace_back();
          topic.topic = channel.topic;
          topic.type = channel.type;
          topic.latched = meta("srf.qos.durability") == "transient_local";
          topic.command = srf::bag::is_command(channel.topic, channel.type) || channel.type == "srf_msgs/ServiceEvent" || channel.type == srf::bag::kActionEventType;
          times.emplace_back();
        }
        source->second.topic = found->second;
        auto& origins = summary.topics[found->second].origins;
        TopicSummary::Origin origin{meta("srf.app"), meta("srf.node"), meta("srf.node_class")};
        if (const auto id = meta("srf.app_id"); !id.empty()) origin.app = srf_engine::net::app_tag(origin.app.empty() ? "?" : origin.app, std::strtoull(id.c_str(), nullptr, 16));
        const auto same = std::find_if(origins.begin(), origins.end(), [&](const auto& known) {  // 나눈 파일마다 채널 번호는 다르다
          return known.app == origin.app && known.node == origin.node && known.node_class == origin.node_class;
        });
        source->second.origin = static_cast<std::size_t>(same - origins.begin());
        if (same == origins.end()) origins.push_back(std::move(origin));
      }
      Source& from = source->second;
      TopicSummary& topic = summary.topics[from.topic];
      ++topic.count;
      topic.bytes += message.data.size();
      ++topic.origins[from.origin].count;
      times[from.topic].log.push_back(message.log_time);
      const double now = static_cast<double>(message.log_time) * 1e-9;
      if (!topic.latched) {
        topic.backwards += message.log_time < from.log ? 1 : 0;
        from.log = message.log_time;
        if (const auto stamp = stamp_of(message)) {
          topic.stamp_backwards += *stamp < from.stamp ? 1 : 0;
          from.stamp = *stamp;
          times[from.topic].late.push_back(now - *stamp);
        }
      }
      summary.begin = summary.total == 0 ? message.log_time : std::min(summary.begin, message.log_time);
      summary.end = std::max(summary.end, message.log_time);
      ++summary.total;

      static const std::map<std::string, int, std::less<>> read = {{"rcl_interfaces/Log", 0}, {"nav_msgs/Odometry", 1}, {"sensor_msgs/Image", 2}, {"sensor_msgs/Imu", 3},
                                                                   {"sensor_msgs/LaserScan", 4}, {"geometry_msgs/Twist", 5}, {"sensor_msgs/JointState", 6}, {"srf_msgs/ServiceEvent", 7}};
      const auto kind = read.find(channel.type);
      const auto* codec = kind == read.end() || channel.message_encoding != "srf" ? nullptr : srf_engine::net::find_topic_type(channel.type);
      const auto decoded = codec == nullptr ? nullptr : codec->decode(message.data.data(), message.data.size());
      if (!decoded) continue;
      switch (kind->second) {
        case 0: {
          const auto& log = *static_cast<const msgs::Log*>(decoded.get());
          ++summary.log_levels[log.level];
          if (log.level >= 30 && summary.warnings.size() < 1000) summary.warnings.push_back(LogEntry{log.stamp, log.level, log.name, log.msg, log.file, log.line});
          break;
        }
        case 1: {
          const auto& odom = *static_cast<const msgs::Odometry*>(decoded.get());
          auto found = std::find_if(summary.odoms.begin(), summary.odoms.end(), [&](const auto& o) { return o.topic == channel.topic; });
          if (found == summary.odoms.end()) {
            found = summary.odoms.insert(found, OdomSummary{});
            found->topic = channel.topic;
          }
          const auto& p = odom.pose.pose.position;
          const auto& q = odom.pose.pose.orientation;
          found->path.push_back({now, p.x, p.y, std::atan2(2.0 * (q.w * q.z + q.x * q.y), 1.0 - 2.0 * (q.y * q.y + q.z * q.z)), odom.twist.twist.linear.x, odom.twist.twist.angular.z});
          break;
        }
        case 2: {
          const auto& image = *static_cast<const msgs::Image*>(decoded.get());
          auto& track = track_of(images, channel.topic);
          track.summary.encoding = image.encoding, track.summary.width = image.width, track.summary.height = image.height;
          ++track.summary.count;
          track.stamps.push_back(image.header.stamp);
          if (image.encoding == "rgb8" || image.encoding == "bgr8") track.sharp.push_back(sharpness(image));
          if (image.encoding == "16UC1") track.empty.push_back(empty_share(image));
          break;
        }
        case 3: see(track_of(imus, channel.topic), *static_cast<const msgs::Imu*>(decoded.get())); break;
        case 4: see(track_of(scans, channel.topic), *static_cast<const msgs::LaserScan*>(decoded.get())); break;
        case 5:
          twists[channel.topic].push_back(*static_cast<const msgs::Twist*>(decoded.get()));
          twist_times[channel.topic].push_back(now);
          break;
        case 6: {
          const auto& state = *static_cast<const msgs::JointState*>(decoded.get());
          for (std::size_t i = 0; i < std::min(state.name.size(), state.position.size()); ++i) joints[channel.topic][state.name[i]].push_back({now, state.position[i]});
          break;
        }
        case 7: {
          const auto& event = *static_cast<const msgs::ServiceEvent*>(decoded.get());
          auto& call = summary.calls[channel.topic.substr(0, channel.topic.size() - std::string_view(srf_engine::SERVICE_EVENT_SUFFIX).size())];
          call.withheld = call.withheld || event.contents == msgs::ServiceEvent::WITHHELD;
          const auto asked = std::pair{channel.topic, event.sequence_number};
          if (event.event_type == msgs::ServiceEvent::REQUEST_RECEIVED) {
            ++call.calls;
            open_calls[asked] = event.stamp;
            call.callers.insert(event.client_app_name + (event.client_node.empty() ? "" : " · " + event.client_node));
          } else {
            if (event.event_type == msgs::ServiceEvent::RESPONSE_RECEIVED) ++call.calls;  // 서버에 닿지 못했다
            if (!event.ok) ++call.failed, call.last_error = event.error;
            if (const auto start = open_calls.find(asked); start != open_calls.end()) {
              call.slowest = std::max(call.slowest, event.stamp - start->second);
              open_calls.erase(start);
            }
          }
          break;
        }
      }
    }
    summary.skipped_chunks = summary.skipped_chunks || reader.skipped_chunks();
    const auto end = reader.metadata();
    summary.add(end);
    for (const auto& [name, values] : end) {
      const auto at = name.find('/');
      const auto id = at == std::string::npos ? std::string() : name.substr(at + 1, 16);
      const auto value = [&values = values](const char* key) { const auto found = values.find(key); return found == values.end() ? std::string() : found->second; };
      if (name.starts_with("srf.app/")) summary.apps[id].name = value("name"), summary.apps[id].left = value("left");
      if (name.starts_with("srf.node/")) nodes[name] = values.size() - 1;  // time 은 뺀다
    }
    if (const auto ending = srf::bag::summary_of(path, false); !ending.complete) summary.unfinished.emplace_back(path, ending.synced);
  }

  for (const auto& [name, parameters] : nodes) {
    auto& app = summary.apps[name.substr(9, 16)];
    ++app.nodes, app.parameters += parameters;
  }

  const std::size_t seconds = summary.total > 0 ? static_cast<std::size_t>((summary.end - summary.begin) / 1000000000ULL) + 1 : 0;
  for (std::size_t i = 0; i < summary.topics.size(); ++i) {
    auto& topic = summary.topics[i];
    auto& stamps = times[i].log;
    std::sort(stamps.begin(), stamps.end());
    topic.first = stamps.front();
    topic.last = stamps.back();
    topic.per_second.assign(seconds, 0);
    for (const auto stamp : stamps) ++topic.per_second[static_cast<std::size_t>((stamp - summary.begin) / 1000000000ULL)];
    const double span = static_cast<double>(topic.last - topic.first) * 1e-9;
    topic.hz = topic.count > 1 && span > 0.0 ? static_cast<double>(topic.count - 1) / span : 0.0;
    if (auto& late = times[i].late; !late.empty()) topic.late = median(late), topic.late_worst = quantile(std::move(late), 0.99);
    if (topic.latched || stamps.size() < 4) continue;
    std::vector<double> intervals;
    for (std::size_t k = 1; k < stamps.size(); ++k) intervals.push_back(static_cast<double>(stamps[k] - stamps[k - 1]));
    topic.period = static_cast<std::uint64_t>(usual_interval(intervals));
    const auto allowed = 3 * (steady(topic.type) ? topic.period : std::max(topic.period, static_cast<std::uint64_t>(quantile(intervals, 0.9))));
    for (std::size_t k = 0; k < intervals.size(); ++k) {
      const auto interval = static_cast<std::uint64_t>(intervals[k]);
      topic.long_gaps += allowed > 0 && interval > allowed ? 1 : 0;
      if (interval > topic.max_gap) topic.max_gap = interval, topic.max_gap_at = stamps[k];
    }
  }

  for (auto& track : images) finish(track);
  pair_with_color(images);
  for (auto& track : images) summary.images.push_back(std::move(track.summary));
  for (auto& track : imus) {
    track.summary.accel = median(track.accel);
    const double usual = median(track.off);
    for (const double off : track.off) track.summary.spikes += off > std::max(20.0 * usual, 5.0) ? 1 : 0;
    summary.imus.push_back(std::move(track.summary));
  }
  for (auto& track : scans) {
    track.summary.valid = median(track.valid);
    track.summary.spikes = track.beams > 0 ? static_cast<double>(track.spikes) / static_cast<double>(track.beams) : 0.0;
    summary.scans.push_back(std::move(track.summary));
  }
  for (auto& odom : summary.odoms) finish(odom);

  // 명령과 실제: 바퀴로 가는 마지막 명령 (cmd_vel, 없으면 하나뿐인 Twist) ↔ odom (없으면 첫 Odometry)
  auto twist = twists.find("cmd_vel");
  if (twist == twists.end() && twists.size() == 1) twist = twists.begin();
  auto odom = std::find_if(summary.odoms.begin(), summary.odoms.end(), [](const auto& o) { return o.topic == "odom"; });
  if (odom == summary.odoms.end()) odom = summary.odoms.begin();
  if (twist != twists.end() && odom != summary.odoms.end()) {
    const auto& when = twist_times[twist->first];
    Series forward, turn, speed, spin;
    for (std::size_t i = 0; i < when.size(); ++i) forward.push_back({when[i], twist->second[i].linear.x}), turn.push_back({when[i], twist->second[i].angular.z});
    for (const auto& p : odom->path) speed.push_back({p.time, p.speed}), spin.push_back({p.time, p.turn});
    follow(summary, twist->first + " linear.x → " + odom->topic, "m/s", forward, speed, 0.5);
    follow(summary, twist->first + " angular.z → " + odom->topic, "rad/s", turn, spin, 0.5);
  }
  // 관절: 명령 토픽 (…command…) 하나하나를 앞이름이 같은 joint_states 와
  for (const auto& [topic, commanded] : joints) {
    if (!srf::bag::is_command(topic, "sensor_msgs/JointState")) continue;
    const auto slash = topic.rfind('/');
    const auto states = joints.find((slash == std::string::npos ? "" : topic.substr(0, slash + 1)) + "joint_states");
    if (states == joints.end()) continue;
    for (const auto& [joint, command] : commanded)
      if (const auto actual = states->second.find(joint); actual != states->second.end()) follow(summary, topic + " " + joint, "", command, actual->second, 0.0);
  }
  return summary;
}

}  // namespace srf::cli
