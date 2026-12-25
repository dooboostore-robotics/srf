#pragma once

// bag 파일(들)을 한 번 읽어 srf bag report 가 쓰는 숫자를 만든다. 메시지마다 남기는 것은 수 몇 개뿐이다 (영상 · 점구름은 보고 버린다).
#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "srf/bag/mcap.hpp"

namespace srf::cli {

struct TopicSummary {
  std::string topic;
  std::string type;
  std::uint64_t count = 0;
  std::uint64_t bytes = 0;
  std::uint64_t first = 0;  // ns
  std::uint64_t last = 0;
  bool latched = false;     // 띄엄띄엄 나오는 것이 정상이라 간격을 보지 않는다
  bool command = false;     // 명령도 (srf::bag::is_command) 필요할 때만 나온다: 끊김을 세지만 흠으로 치지 않는다
  std::uint64_t period = 0;             // 보통 간격 (ns). 몰아서 내는 토픽은 덩어리 사이의 간격
  long long long_gaps = 0;              // 보통 간격의 3배를 넘는 간격 수
  std::uint64_t max_gap = 0;
  std::uint64_t max_gap_at = 0;         // 그 끊김이 시작한 시각
  long long backwards = 0;              // 앞 메시지보다 이른 기록 시각
  long long stamp_backwards = 0;        // 같은 곳에서 낸 앞 메시지보다 이른 header.stamp
  std::optional<double> late, late_worst;  // 기록 시각 - header.stamp (초): 가운데 값, 99 %
  double hz = 0.0;
  struct Origin {
    std::string app, node, node_class;  // 모르면 "" (이 칸이 없던 때의 녹화)
    std::uint64_t count = 0;
  };
  std::vector<Origin> origins;          // 보낸 곳마다, 처음 나온 순서
  std::vector<std::uint32_t> per_second;  // 녹화 시작부터 1초 칸마다 개수
};

struct LogEntry {
  double stamp = 0.0;
  int level = 0;
  std::string name;
  std::string message;
  std::string file;
  std::uint32_t line = 0;
};

struct ImageSummary {
  std::string topic, encoding;
  std::uint32_t width = 0, height = 0;
  std::uint64_t count = 0;
  std::uint64_t missing = 0;      // header.stamp 의 간격으로 본 빠진 장
  std::optional<double> blurred;  // 앞뒤 장보다 훨씬 흐린 장의 비율. JPEG 는 풀지 않아 모른다
  std::optional<double> empty, empty_worst;  // 깊이: 값이 없는 (0) 화소의 비율, 가운데 값과 가장 나쁜 장
  std::string color;              // 깊이: 짝이 되는 색 영상과
  double color_offset = 0.0, color_offset_worst = 0.0;  // 그 시각 차 (초)
};

struct ImuSummary {
  std::string topic;
  double accel = 0.0, accel_max = 0.0;  // 크기의 가운데 값 (가만히 있으면 9.81) · 최댓값, m/s²
  double gyro_max = 0.0;                // rad/s
  std::uint64_t spikes = 0;             // 앞뒤 값에서 혼자 튄 것
  std::uint64_t invalid = 0;            // nan · inf
};

struct ScanSummary {
  std::string topic;
  double nearest = 0.0, farthest = 0.0;  // 잰 거리, m
  double valid = 0.0;                    // 값이 있는 빛줄기의 비율 (가운데 값)
  double spikes = 0.0;                   // 두 이웃은 같은데 혼자 다른 빛줄기의 비율
};

struct PathPoint {
  double time = 0.0;  // 기록 시각, 초
  double x = 0.0, y = 0.0, yaw = 0.0;
  double speed = 0.0, turn = 0.0;  // 메시지에 적힌 속도
};
struct OdomSummary {
  std::string topic;
  std::vector<PathPoint> path;
  double distance = 0.0, max_speed = 0.0;
  int stops = 0;  // 1초 넘게 멈춘 횟수
  double stopped = 0.0;
  int jumps = 0;  // 갈 수 없는 거리를 한 번에 옮긴 횟수
  double max_jump = 0.0;
};

struct Sample {
  double time = 0.0, value = 0.0;
};
// 명령을 얼마나 늦게, 얼마나 가깝게 따랐나
struct FollowSummary {
  std::string name, unit;  // "cmd_vel → odom", "m/s"
  std::vector<Sample> command, actual;
  double delay = 0.0;             // 가장 잘 맞는 늦음, 초
  double error = 0.0, worst = 0.0;  // 그만큼 밀어 본 차이: RMS · 최댓값
};

// 서비스 하나가 불린 것 (<서비스>/_service_event)
struct CallSummary {
  std::uint64_t calls = 0, failed = 0;
  double slowest = 0.0;            // 요청부터 답까지, 초
  bool withheld = false;           // 서버가 내용을 빼라고 했다
  std::set<std::string> callers;   // App · 노드
  std::string last_error;
};
// 녹화할 때 있던 App (srf.app/… · srf.node/… 메타데이터)
struct AppSummary {
  std::string name;
  std::size_t nodes = 0, parameters = 0;
  std::string left;  // 떠난 시각, 초. "" = 끝까지 있었다
};

// 녹화에 없는 것, 토픽마다의 수: 못 담은 것 · 일부러 뺀 것. 파일 끝의 메타데이터에 있어 다 읽지 않아도 안다
struct Missing {
  std::map<std::string, std::uint64_t> dropped, unsupported, withheld;
  std::map<std::string, std::array<std::string, 3>> links;  // 낸 App → 오지 못한 수 · 그 가운데 서비스 · 액션 이벤트 · 끊긴 횟수
  std::string apps;                               // 이 App 들이 낸 것만 담았다. "" = 모두
  std::map<std::string, std::uint64_t> contents;  // 불린 것은 있고 내용만 뺀 서비스 · 액션

  void add(const std::map<std::string, srf::bag::Metadata>& metadata);
  [[nodiscard]] std::vector<std::string> lines() const;  // 사람이 읽을 글 (srf bag info · report)
};

struct BagSummary : Missing {
  std::vector<std::string> files;
  std::uint64_t file_bytes = 0;
  std::uint64_t begin = 0;  // ns
  std::uint64_t end = 0;
  std::uint64_t total = 0;
  std::vector<TopicSummary> topics;     // 처음 나온 순서
  std::vector<ImageSummary> images;
  std::vector<ImuSummary> imus;
  std::vector<ScanSummary> scans;
  std::vector<OdomSummary> odoms;
  std::vector<FollowSummary> follows;
  std::map<int, int> log_levels;        // 수준 → 개수
  std::vector<LogEntry> warnings;       // WARN 이상 (최대 1000개)
  std::map<std::string, CallSummary> calls;  // 서비스마다
  std::map<std::string, AppSummary> apps;    // id 마다
  bool skipped_chunks = false;
  std::vector<std::pair<std::string, bool>> unfinished;  // 끝을 맺지 못한 파일 (전원이 끊겼거나 녹화 중 꺼졌다) · 1초마다 디스크로 내려보냈나

  [[nodiscard]] double seconds() const { return total > 0 ? static_cast<double>(end - begin) * 1e-9 : 0.0; }
};

BagSummary summarize(const std::vector<std::string>& paths);

}  // namespace srf::cli
