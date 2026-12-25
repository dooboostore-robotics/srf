#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "srf/bag/player.hpp"
#include "srf/bag/recorder.hpp"
#include "srf_engine/node.hpp"
#include "srf_engine/util/json.hpp"

namespace srf::bag {

struct BagNodeOptions {
  std::string folder = "bags";  // 노드 파라미터 folder 의 기본값. 파일을 찾고 녹화를 두는 폴더 하나. 이 밖의 파일은 열지 않는다 (.. 도, 밖을 가리키는 심볼릭 링크도). 없으면 처음 녹화할 때 만든다
};

// 이 App 에서 녹화하고 재생한다. 화면 (srf-viz 의 Bag 패널) 이 부른다. 파일을 지우는 길은 없다.
//   서비스 (모두 String JSON, 답에 ok · error):
//     bag/list                                → {folder, files: [{name, bytes, start, duration, complete}], free}
//     bag/inspect {file}                      → {file, start, end, topics: [{name, type, count, playable, command}], wheels, goals, arm, others, same_name, slam_inputs (그중 지도 · 자리의 재료), apps (고른 App 의 것만 담은 녹화면 그 글), marks: [{time, topic}]}: 재생하면 무엇이 나가나
//     bag/open {file, only_here, topics, start_offset, paused} → {file, id} 연다. 조작은 rosbag2_player/{pause, resume, seek, …} (Player), 자리는 rosbag2_player/status
//     bag/close · bag/record → {file} · bag/stop_record → {file}
//   토픽 bag/status (String JSON, latched, 1 Hz): {playing: {file, id, only_here, topics (비면 모두), apps (받는 App. 비면 이 App 안에서만)} | null, recording: {file, apps (이 App 이 낸 것만. 비면 모두), seconds, bytes, messages, dropped (이 컴퓨터가 버린 수), undelivered (여기까지 오지 못한 수), unsupported, behind, error (녹화가 죽었을 때만: 까닭)} | null, free}
class BagNode final : public srf_engine::Node {
 public:
  BagNode(srf_engine::Context& context, BagNodeOptions options);
  ~BagNode() override;

  [[nodiscard]] srf_engine::Json list() const;
  [[nodiscard]] srf_engine::Json inspect(const std::string& file) const;
  // 화면의 App 고르개 (이름 · "이름#id". 비면 모두): 재생은 이들에게만 나가고, 도는 중에 바꾸면 따라간다. 녹화는 시작할 때 고른 App 이 낸 것만 담고, 도중에 바꿔도 그대로다
  // 재생이 가는 곳은 고른 App 가운데 그때 (열 때 · 바꿀 때) 붙어 있는 것뿐이다: 나중에 붙은 로봇은 받지 않는다. replay = 옮길 재생의 번호 (bag/status 의 playing.id): 지금 도는 것이 그것이 아니면 (0 = 늘) 그대로 두고 다음 것부터
  void choose_apps(std::vector<std::string> apps, std::optional<std::int64_t> replay = std::nullopt);
  srf_engine::Json open(const srf_engine::Json& request);
  void close();
  std::string record();       // 새 파일 이름. 이미 녹화 중이면 오류
  std::string stop_record();  // 다 쓰고 닫은 파일 이름

 private:
  [[nodiscard]] std::string path_of(const std::string& file) const;  // 폴더 안의 있는 .mcap 만. 아니면 오류
  [[nodiscard]] std::pair<srf_engine::net::AppFilter, std::vector<std::string>> receivers() const;  // mutex_ 를 쥐고
  void publish_status();

  std::string folder_;
  mutable std::mutex mutex_;  // 아래 모두
  std::vector<std::string> apps_;
  std::unique_ptr<Player> player_;
  srf_engine::Json playing_;  // bag/status 의 playing
  std::unique_ptr<Recorder> recorder_;
  std::string recording_;
  std::vector<std::string> recorded_apps_;
  std::chrono::steady_clock::time_point record_start_{};
  double record_seconds_ = 0.0;  // 녹화한 길이. 죽으면 멈춘다
  std::int64_t opened_ = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();  // 재생마다 번호: 자기가 연 재생인지 화면이 안다. 다시 켜도 앞의 번호와 안 겹친다
};

}  // namespace srf::bag
