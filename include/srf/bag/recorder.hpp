#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <typeindex>
#include <unordered_set>
#include <vector>

#include "srf_engine/extension.hpp"
#include "srf_engine/net/app_filter.hpp"
#include "srf_engine/net/node_name.hpp"
#include "srf_engine/qos.hpp"

namespace srf_engine::net {
struct TopicType;
}
namespace srf_engine::net::detail {
struct NodeName;
}
namespace srf_engine::detail {
struct Delivery;
class SubscriptionBase;
}

namespace srf::bag {

class Writer;

// 이름을 직접 주지 않으면 (전부 녹화) 담지 않는 토픽: 로봇 터미널의 입출력 (system/terminal/…) — 친 비밀번호 · 화면의 토큰이 파일에 남는다.
// 화면들이 쉬지 않고 부르는 App 소개 서비스 (srf/apps/…) 가 불린 것도: 그 답은 App 마다 한 번 담는다
[[nodiscard]] bool recorded_by_default(const std::string& topic);
inline constexpr const char* kActionEventType = "srf_msgs/ActionEvent";  // 채널의 타입: 액션의 feedback · 결과. 내용은 그 액션의 코덱 (net::encode_action_event)

inline constexpr const char* kRecordedApps = "srf.recorded_apps";  // Summary::metadata: apps = RecorderOptions::from 의 글. 없으면 모두 담은 녹화

struct RecorderOptions {
  std::string path;                 // 예: "/data/run1.mcap"
  std::vector<std::string> topics;  // 비우면 전부 (recorded_by_default 가 아닌 것은 빼고)
  srf_engine::net::AppFilter from;  // 이 App · 노드가 낸 것만 ({"pak"} · {"pak:lidar_front"}). App 만 적으면 다른 App 이다 (녹화하는 App 자신의 것은 노드를 적어야 맞는다). 비우면 모두. 토픽 · 서비스 · 액션 · 상황이 다 그렇다. 그 App 에게 보낸 것은 보낸 App 의 것이라 빠진다. 고른 글은 파일에 남는다 (kRecordedApps)
  std::size_t max_queue = 100000;   // 기록 스레드가 밀릴 때 쌓아 둘 메시지 수. 넘치면 버리고 센다
  std::uint64_t max_queue_bytes = 0;  // 쌓아 둘 크기 (토픽마다 앞서 쓴 크기로 어림한다). 0 = 이 컴퓨터 메모리의 1/4: 느린 SD 카드에 영상을 담아도 메모리가 바닥나지 않게
  bool compress = false;            // zstd 청크로 압축 (이 빌드에 zstd가 있어야 한다)
  // 파일 나누기: 둘 중 하나라도 넘으면 다음 파일로 (0 = 나누지 않음). 나누면 이름은 run1_0.mcap, run1_1.mcap ...
  // 새 파일 맨 앞에 최근 latched 메시지(map, tf_static 등)를 다시 써서 파일 하나만 재생해도 되게 한다.
  std::uint64_t max_bytes = 0;
  double max_duration = 0.0;  // 초 (기록 시각 기준)
  bool quiet = false;         // 시작/종료 한 줄 요약을 찍지 않는다
};

// 발행되는 메시지를 MCAP 파일에 담는다.
// 발행한 스레드는 메시지 포인터(shared_ptr<const T>)를 큐에 넣기만 한다 (복사·인코딩 없음).
// 채널은 (토픽, 타입, 보낸 곳) 마다 하나: 보낸 App · 노드 · 클래스는 채널 메타데이터 (srf.app · srf.app_id · srf.node · srf.node_class) 에 한 번만 적는다.
// 인코딩(topic_codec)과 파일 쓰기는 기록 스레드가 한다. 밀리면 로봇을 막지 않고 버린 개수를 센다.
// 토픽 말고도: 이 App 의 서비스 · 액션이 불린 것 (<서비스>/_service_event), 시작할 때와 나중에 온 App 의 상황 (Summary::metadata 의 srf.app/<id>, srf.node/<id>/<노드> = 파라미터).
// 다른 App 의 서비스와 액션은 follow 가 구독한다 (srf bag record).
// 1초마다 디스크로 내려보낸다: 전원이 끊겨도 마지막 1초쯤만 잃는다. 버린 수는 토픽마다 파일에도 남는다 (Summary::metadata 의 srf.dropped · srf.unsupported · srf.withheld).
//
//   srf_engine::App app(create_nodes, options, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(opts)));
class Recorder final : public srf_engine::Extension {
 public:
  explicit Recorder(RecorderOptions options);
  ~Recorder() override;

  void start(srf_engine::Context& context) override;
  void shutdown() override;

  struct Stats {
    std::uint64_t recorded = 0;
    std::uint64_t dropped = 0;    // 큐가 넘쳐 버린 수
    std::uint64_t undelivered = 0;  // 이 App 까지 오지 못한 수: 보내는 App 이 줄이 밀려 버렸다 (그 App 이 2 초마다 알리는 srf/apps 로 안다). 연결이 끊긴 동안 낸 것은 셀 수 없어 끊긴 횟수만 파일에 남는다
    std::uint64_t undelivered_events = 0;  // 그 가운데 서비스 · 액션이 불린 것 (느린 녹화를 서비스가 기다리지 않는다)
    std::uint64_t unsupported = 0;  // 코덱이 없는 타입이라 못 담은 수
    std::uint64_t bytes = 0;     // 모든 파일 합
    std::size_t files = 0;
    double behind = 0.0;         // 기록이 밀린 시간 (초): 계속 늘면 디스크가 못 따라간다
    std::string error;           // 녹화가 죽은 까닭 (디스크가 찼다 등). 비면 멀쩡하다. 그 뒤의 것은 담기지 않는다
  };
  [[nodiscard]] Stats stats() const;
  // 붙은 App 들의 토픽과 서비스 · 액션이 불린 것을 구독한다 (kFollowEvery 마다 다시 부르면 새로 생긴 것도: 그 App 이 처음 낼 때 알려 온다). topics 를 골랐으면 고른 것만. 돌려주는 것은 구독한 토픽의 수
  static constexpr std::chrono::milliseconds kFollowEvery{50};
  std::size_t follow();
  [[nodiscard]] std::vector<std::string> files() const;  // 지금까지 쓴 파일들

 private:
  struct Item {
    std::string topic;
    const srf_engine::net::TopicType* codec = nullptr;
    std::shared_ptr<const void> message;
    srf_engine::QoS qos;
    std::uint64_t time_ns = 0;
    std::uint64_t bytes = 0;  // 어림. codec 이 nullptr 면 ActionEvent
    std::uint64_t app = 0;                                    // 보낸 App
    const srf_engine::net::detail::NodeName* node = nullptr;  // 낸 노드 (nullptr = 모른다)
  };

  [[nodiscard]] bool from(std::uint64_t app) const;  // 이 App 의 것을 담나
  void watch_link(std::uint64_t app, const std::string& about);  // srf/apps 한 통: 그 App 이 우리에게 못 보낸 수
  void on_publish(const std::string& topic, std::type_index type, const std::shared_ptr<const void>& message, srf_engine::QoS qos,
                  const srf_engine::detail::Delivery& delivery);
  void run();
  void watch_apps();  // 상황을 묻는다 (답을 기다리느라 막히므로 따로 돈다)
  std::string file_path(std::size_t index) const;

  RecorderOptions options_;
  std::unordered_set<std::string> filter_;
  srf_engine::Context* context_ = nullptr;
  std::uint64_t self_ = 0;  // 이 App. 훅을 뗀 뒤에도 불릴 수 있어 context_ 에서 읽지 않는다
  std::string self_name_;
  std::uint64_t hook_id_ = 0;
  std::unique_ptr<Writer> writer_;
  std::thread thread_;
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<Item> queue_;
  std::map<std::string, std::uint64_t> sizes_;  // mutex_: 토픽마다 마지막으로 쓴 크기
  std::atomic<std::uint64_t> queued_bytes_{0};
  bool stopping_ = false;
  std::string error_;  // mutex_
  bool records_calls_ = false;
  std::atomic<std::uint64_t> dropped_{0};
  std::atomic<std::uint64_t> unsupported_{0};
  std::atomic<std::uint64_t> recorded_{0};
  std::atomic<std::uint64_t> bytes_{0};
  std::atomic<double> behind_{0.0};
  std::atomic<std::uint64_t> newest_{0};  // 마지막으로 쌓인 것의 시각, ns
  std::map<std::string, std::uint64_t> lost_, unknown_, withheld_, withheld_contents_;  // mutex_: 토픽마다 버린 수 · 코덱이 없어 못 담은 수 (0 = 몇 개인지 모른다) · 일부러 뺀 수 (파일에도 적는다)
  struct Link {
    double last = 0.0, last_events = 0.0, sent = 0.0;  // 지금 연결에서 버린 수 · 그 가운데 서비스 · 액션 이벤트 · 보낸 바이트. 줄었으면 끊겼다 다시 붙었다
    std::uint64_t undelivered = 0, events = 0, breaks = 0;
  };
  std::map<std::uint64_t, Link> links_;  // mutex_: 낸 App → 우리에게 오는 연결
  std::map<std::string, std::map<std::string, std::string>> situation_;  // mutex_: 파일에 적을 이름 → App · 노드의 상황
  bool situation_changed_ = false;                                       // mutex_
  std::thread watch_thread_;
  std::condition_variable watch_cv_;
  std::map<std::string, std::shared_ptr<srf_engine::detail::SubscriptionBase>> followed_;
  std::chrono::steady_clock::time_point asked_{};  // 토픽 목록을 마지막으로 부탁한 때
  std::vector<std::string> files_;  // mutex_
};

}  // namespace srf::bag
