#include "../common.hpp"
#include "srf_engine/net/topic_detail.hpp"
#include "srf_engine/util/i18n/text.hpp"

namespace srf::cli {

namespace {

std::string duration(double seconds) {
  if (!(seconds > 0.0)) return "Infinite";
  char text[32];
  std::snprintf(text, sizeof(text), "%g s", seconds);
  return text;
}

// 항목 이름 · 차례는 ros2 topic info -v (rclpy TopicEndpointInfo) 와 같다. srf 에 없는 것 (namespace · type hash · GID · Reliability · Liveliness) 은 적지 않는다.
//   Node class · App 은 srf 가 더한 것 (셋이 GID 를 대신한다), Statistics 는 그 App 이 센 것 (구독만)
void print_endpoint(const srf_engine::net::AppEndpoint& endpoint) {
  const auto& qos = endpoint.qos;
  std::printf("Node name: %s\nNode class: %s\nApp: %s\nTopic type: %s\nEndpoint type: %s\nQoS profile:\n", srf_engine::net::app_tag(endpoint.node.empty() ? "?" : endpoint.node, endpoint.node_id, 6).c_str(),
              endpoint.node_class.empty() ? "?" : endpoint.node_class.c_str(),
              srf_engine::net::app_tag(endpoint.app, std::strtoull(endpoint.app_id.c_str(), nullptr, 16)).c_str(), endpoint.type.c_str(), endpoint.publisher ? "PUBLISHER" : "SUBSCRIPTION");
  std::printf("  History (Depth): %s\n", qos.depth ? ("KEEP_LAST (" + std::to_string(*qos.depth) + ")").c_str() : "KEEP_ALL");
  std::printf("  Durability: %s\n  Lifespan: %s\n  Deadline: %s\n", qos.latched() ? "TRANSIENT_LOCAL" : "VOLATILE", duration(qos.lifespan).c_str(), duration(qos.deadline).c_str());
  if (!endpoint.publisher) {
    const auto& stats = endpoint.stats;
    char age[32] = "?";
    if (stats.age >= 0.0) std::snprintf(age, sizeof(age), "%.1f ms", stats.age * 1e3);
    const auto number = [](std::uint64_t value) { return static_cast<unsigned long long>(value); };
    std::printf("Statistics:\n  Received: %llu\n  Dropped (queue full): %llu\n  Dropped (lifespan): %llu\n  Age: %s\n  Deadline missed: %llu\n  Incompatible deadline: %llu\n",
                number(stats.received), number(stats.dropped), number(stats.expired), age, number(stats.deadline_missed), number(stats.incompatible));
  }
  std::printf("\n");
}

}  // namespace

// srf topic info [-v] TOPIC — 형 · 발행자 수 · 구독 수, -v 면 하나하나 (ros2 topic info 와 같다)
int topic_info(const srf_engine::Args& args) {
  if (args.positional().size() != 1) {
    std::fprintf(stderr, "usage: srf topic info [-v] TOPIC [--server HOST:PORT]\n");
    return 2;
  }
  const std::string robot = server_address(args);
  const std::string topic = args.positional()[0];
  srf_engine::App app(nullptr, peer_options(args, "srf_topic"));
  if (!wait_connected(app.context(), robot)) {
    return 1;
  }
  (void)app_services(app.context());  // 거쳐 닿는 App 까지 알려질 때까지
  const auto detail = srf_engine::net::topic_detail(app.context(), topic);
  for (const auto& name : detail.unknown) std::fputs(srf_engine::i18n::text("srf.info.no_answer_from_so_its", name).c_str(), stderr);
  if (detail.publishers.empty() && detail.subscriptions.empty()) {
    std::fputs(srf_engine::i18n::text("srf.common.no_such_topic_see_srf", topic).c_str(), stderr);
    return 1;
  }
  const bool verbose = args.flag("-v") || args.flag("--verbose");
  const char* end = verbose ? "\n\n" : "\n";
  std::printf("Type: %s%s", detail.type.c_str(), end);
  std::printf("Publisher count: %zu%s", detail.publishers.size(), end);
  if (verbose) for (const auto& endpoint : detail.publishers) print_endpoint(endpoint);
  std::printf("Subscription count: %zu%s", detail.subscriptions.size(), end);
  if (verbose) for (const auto& endpoint : detail.subscriptions) print_endpoint(endpoint);
  return 0;
}

}  // namespace srf::cli
