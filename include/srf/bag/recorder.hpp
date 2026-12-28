#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <typeindex>
#include <unordered_set>
#include <vector>

#include "srf_engine/extension.hpp"
#include "srf_engine/net/origin.hpp"
#include "srf_engine/qos.hpp"

namespace srf_engine::net {
struct TopicType;
}
namespace srf_engine::net::detail {
struct NodeName;
}
namespace srf_engine::detail {
struct Delivery;
}

namespace srf::bag {

class Writer;

// 이름을 직접 주지 않으면 (전부 녹화) 담지 않는 토픽: 로봇 터미널의 입출력 (system/terminal/…) — 친 비밀번호 · 화면의 토큰이 파일에 남는다
[[nodiscard]] bool recorded_by_default(const std::string& topic);

struct RecorderOptions {
  std::string path;                 // 예: "/data/run1.mcap"
  std::vector<std::string> topics;  // 비우면 전부 (recorded_by_default 가 아닌 것은 빼고)
  srf_engine::net::AppFilter from;  // 이 App · 노드가 낸 것만 ({"pak"} · {"pak:lidar_front"}). App 만 적으면 다른 App 이다 (녹화하는 App 자신의 것은 노드를 적어야 맞는다). 비우면 모두
  std::size_t max_queue = 100000;   // 기록 스레드가 밀릴 때 쌓아 둘 메시지 수. 넘치면 버리고 센다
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
    std::uint64_t unsupported = 0;  // 코덱이 없는 타입이라 못 담은 수
    std::uint64_t bytes = 0;     // 모든 파일 합
    std::size_t files = 0;
  };
  [[nodiscard]] Stats stats() const;
  [[nodiscard]] std::vector<std::string> files() const;  // 지금까지 쓴 파일들

 private:
  struct Item {
    std::string topic;
    const srf_engine::net::TopicType* codec = nullptr;
    std::shared_ptr<const void> message;
    srf_engine::QoS qos;
    std::uint64_t time_ns = 0;
    std::uint64_t app = 0;                                    // 보낸 App
    const srf_engine::net::detail::NodeName* node = nullptr;  // 낸 노드 (nullptr = 모른다)
  };

  void on_publish(const std::string& topic, std::type_index type, const std::shared_ptr<const void>& message, srf_engine::QoS qos,
                  const srf_engine::detail::Delivery& delivery);
  void run();
  std::string file_path(std::size_t index) const;

  RecorderOptions options_;
  std::unordered_set<std::string> filter_;
  srf_engine::Context* context_ = nullptr;
  std::uint64_t hook_id_ = 0;
  std::unique_ptr<Writer> writer_;
  std::thread thread_;
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<Item> queue_;
  bool stopping_ = false;
  std::atomic<std::uint64_t> dropped_{0};
  std::atomic<std::uint64_t> unsupported_{0};
  std::atomic<std::uint64_t> recorded_{0};
  std::atomic<std::uint64_t> bytes_{0};
  std::vector<std::string> files_;  // mutex_
};

}  // namespace srf::bag
