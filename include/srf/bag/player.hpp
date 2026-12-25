#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "srf_engine/extension.hpp"
#include "srf_engine/service.hpp"
#include "srf_engine/time/time.hpp"
#include "srf_engine/topic.hpp"

namespace srf::bag {

struct PlayerOptions {
  std::string path;
  std::vector<std::string> paths;            // 여러 파일(나눠 녹화한 run1_0.mcap, run1_1.mcap ...)을 한 시간축으로. 있으면 path 대신
  std::map<std::string, std::string> prefixes;  // 파일 → 토픽 앞이름 ("real/"). 앞이름이 다른 파일은 서로 다른 녹화로 보고 나란히 재생한다 (같으면 나눠 녹화한 것)
  std::vector<std::string> topics;           // 비우면 전부
  std::map<std::string, std::string> remap;  // 파일의 토픽 이름 → 발행할 이름 (앞이름은 그 앞에 붙는다)
  double rate = 1.0;                         // 2.0 = 2배속
  double delay = 0.0;                        // 시작하기 전에 기다릴 초 (start_when 다음)
  double start_offset = 0.0;                 // 처음 몇 초를 건너뛴다. 그 안의 마지막 latched 값은 먼저 낸다
  std::optional<double> playback_duration;   // 녹화의 시간으로 이만큼만 (초)
  bool start_paused = false;
  bool loop = false;
  bool as_fast_as_possible = false;          // 시각 간격을 지키지 않고 바로바로 (결정적 재현·테스트용)
  bool drive_clock = false;                  // Context가 SimulatedTimeSource면 기록된 시각으로 시계를 맞춘다. 멈춘 동안 시계도 멈춘다. loop 와는 같이 못 쓴다
  std::function<bool()> start_when;          // 이 조건이 참이 될 때까지 기다렸다 시작 (예: 피어 연결)
  bool quiet = false;
};

// 로봇을 움직일 수 있는 토픽인가: Twist 이거나, 이름의 낱말 (/ 와 _ 로 나눈) 에 cmd · command · goal · target · trajectory · teleop · … 이 있다 (…_status 는 아니다).
// 건너뛰거나 옮길 때 이런 토픽의 지난 값은 다시 내지 않는다
[[nodiscard]] bool is_command(std::string_view topic, std::string_view type);

enum class PlayerState { Waiting, Playing, Paused, Finished };
[[nodiscard]] std::string_view to_string(PlayerState state);  // "waiting" · "playing" · "paused" · "finished"

struct PlayerStatus {
  PlayerState state = PlayerState::Waiting;
  double time = 0.0;        // 지금 재생하는 자리의 녹화된 시각 (초)
  double start = 0.0;       // 녹화의 시작 · 끝 (초)
  double end = 0.0;
  double rate = 1.0;
  double delay_left = 0.0;  // delay 가 끝날 때까지 (초)
  std::uint64_t played = 0;
  std::uint64_t loops = 0;  // 다 돈 횟수
  bool loop = false;
};

// MCAP 파일을 읽어 원래 시각 간격과 QoS로 토픽에 다시 발행한다.
// 노드를 다 만든 뒤(ready) 시작하므로 구독자가 첫 메시지부터 받는다.
//
//   srf_engine::App app(create_nodes, options, srf_engine::extensions(std::make_unique<srf::bag::Player>(opts)));
//   app_player->wait_finished();
//
// 조작은 ROS 2 의 rosbag2_player 와 같은 이름이다: 서비스 rosbag2_player/{pause, resume, toggle_paused, is_paused, get_rate, set_rate, play_next, seek}
//   (타입은 rosbag2_interfaces.hpp), 상태는 토픽 rosbag2_player/status (String JSON, latched: 바뀔 때와 1초마다).
class Player final : public srf_engine::Extension {
 public:
  explicit Player(PlayerOptions options);
  ~Player() override;

  void start(srf_engine::Context& context) override;
  void ready() override;
  void shutdown() override;

  // 어느 스레드에서나
  void pause();
  void resume();
  void toggle_paused();
  [[nodiscard]] bool is_paused() const;
  bool set_rate(double rate);  // 0 보다 커야 한다. 아니면 false
  [[nodiscard]] double get_rate() const;
  bool play_next();            // 멈춘 채 메시지 하나만. 멈춰 있지 않으면 false
  bool seek(double time);      // 녹화된 시각 (초) 으로 옮긴다. 그때의 마지막 latched 값을 먼저 낸다. 멈춰 있으면 다른 토픽의 마지막 값도 하나씩 (화면이 따라오게). 명령 (is_command) 은 빼고. 녹화 밖이거나 끝났으면 false. drive_clock 이면 뒤로도 못 간다 (시계는 되돌릴 수 없다)
  [[nodiscard]] PlayerStatus status() const;

  struct Topic {
    std::string name, type;  // name = 발행할 이름
    std::string recorded;    // 파일의 이름
    bool playable = true;  // false = 이 프로그램이 모르는 타입이라 내지 않는다
  };
  [[nodiscard]] const std::vector<Topic>& topics() const { return topics_; }  // 고른 토픽 (start 뒤에)

  [[nodiscard]] bool finished() const { return finished_.load(); }
  bool wait_finished(double timeout_seconds = -1.0);  // 끝까지 재생했으면 true
  [[nodiscard]] std::uint64_t played() const { return played_.load(); }

 private:
  using Clock = std::chrono::steady_clock;
  class Tape;

  std::string published(const std::string& path, const std::string& topic) const;
  void run();
  bool wait_start();
  double now_locked() const;            // 지금 재생하는 자리 (녹화된 시각)
  void anchor_locked(double time);      // 재생 시계를 이 자리에 맞춘다
  void publish_status();
  template <class Request, class Response, class Handler>
  void serve(const char* name, Handler handler);

  PlayerOptions options_;
  std::vector<Topic> topics_;
  std::vector<double> shifts_;                        // 녹화마다 시각에 더할 초
  std::map<std::string, std::size_t> latched_depth_;  // 발행할 토픽 → 낸 곳마다의 depth 를 더한 것
  double start_ = 0.0, end_ = 0.0;
  srf_engine::Context* context_ = nullptr;
  srf_engine::SimulatedTimeSource* clock_ = nullptr;  // drive_clock 일 때만
  std::shared_ptr<srf_engine::Strand> e_stop_line_;  // shutdown() waits here for a running callback
  srf_engine::Subscription<srf_engine::msgs::Bool> e_stop_;
  std::vector<srf_engine::ServiceServer> services_;
  std::thread thread_;
  std::atomic<bool> stopping_{false};
  std::atomic<bool> finished_{false};
  std::atomic<std::uint64_t> played_{0};
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  // 아래는 mutex_
  bool waiting_ = true;
  bool paused_ = false;
  bool changed_ = true;  // 상태를 내야 한다
  double rate_ = 1.0;
  std::uint64_t steps_ = 0;  // 멈춘 채 낼 메시지 수
  std::uint64_t loops_ = 0;
  std::optional<double> seek_;
  std::optional<Clock::time_point> delay_until_;
  double anchor_time_ = 0.0;
  Clock::time_point anchor_wall_{};
};

}  // namespace srf::bag
