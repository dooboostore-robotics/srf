#include "../common.hpp"

namespace srf::cli {

namespace {

// 돌고 있는 srf topic relay 는 서비스 "srf/topic_relay/<App id>/<입력>><출력>" 으로 자기가 잇는 것을 알린다.
constexpr const char* kRelayService = "srf/topic_relay/";

struct Edge {
  std::string relay;  // 이은 App 의 id
  std::string input, output;
};

std::vector<Edge> running_relays(srf_engine::Context& context) {
  std::vector<Edge> edges;
  const std::size_t prefix = std::string(kRelayService).size();
  for (const auto& service : context.peer_network()->remote_services()) {
    if (service.rfind(kRelayService, 0) != 0) continue;
    const auto slash = service.find('/', prefix), arrow = service.find('>', prefix);
    if (slash == std::string::npos || arrow == std::string::npos || arrow < slash) continue;
    edges.push_back({service.substr(prefix, slash - prefix), service.substr(slash + 1, arrow - slash - 1), service.substr(arrow + 1)});
  }
  return edges;
}

// output 에서 다른 relay 들을 따라 input 으로 돌아오나. 돌아오면 그 길의 relay 들 (가까운 길)
std::vector<Edge> loop_back(const std::vector<Edge>& edges, const std::string& input, const std::string& output) {
  std::vector<std::vector<Edge>> paths{{}};
  std::set<std::string> seen{output};
  for (std::size_t i = 0; i < paths.size(); ++i) {
    const std::string at = paths[i].empty() ? output : paths[i].back().output;
    for (const auto& edge : edges) {
      if (edge.input != at) continue;
      auto path = paths[i];
      path.push_back(edge);
      if (edge.output == input) return path;
      if (seen.insert(edge.output).second) paths.push_back(std::move(path));
    }
  }
  return {};
}

std::string loop_text(const std::string& input, const std::string& output, const std::vector<Edge>& path) {
  std::string text = input + " → " + output;
  for (const auto& edge : path) text += " → " + edge.output;
  return text;
}

}  // namespace

// srf topic relay INPUT OUTPUT — 돌고 있는 토픽을 받아 다른 이름으로 다시 낸다 (topic_tools relay). 타입 · QoS 는 받은 메시지 그대로.
int topic_relay(const srf_engine::Args& args) {
  const auto topics = args.positional();
  if (topics.size() != 2) {
    std::fprintf(stderr, "usage: srf topic relay INPUT OUTPUT [--server HOST:PORT]\n");
    return 2;
  }
  const std::string input = topics[0], output = topics[1];
  if (input == output) {
    std::fprintf(stderr, tr("INPUT and OUTPUT are the same: %s\n"), input.c_str());
    return 2;
  }
  const std::string robot = server_address(args);
  std::atomic<std::uint64_t> count{0};
  auto options = peer_options(args, "srf_topic_relay");
  srf_engine::App app(nullptr, options);
  // 구독 콜백은 QoS 를 모른다: 받은 메시지를 QoS 와 함께 주는 발행 훅에서 잇는다 (녹화와 같은 자리).
  // 연결되기 전에 단다 — 구독을 알리기 전에 온 latched 값은 다시 오지 않는다 (중복으로 버려진다)
  app.context().topics().add_publish_hook([&](const std::string& topic, std::type_index type, const std::shared_ptr<const void>& message, srf_engine::QoS qos, const auto&) {
    if (topic != input) {
      return;
    }
    if (const auto* codec = srf_engine::net::find_topic_type(type)) {
      codec->publish(app.context().topics(), output, message, qos);
      ++count;
    }
  });
  if (!wait_connected(app.context(), robot)) {
    return 1;
  }
  const auto* codec = resolve(app.context(), input);
  if (codec == nullptr) {
    return 1;
  }
  // 다른 relay 와 고리가 되면 (a b 와 b a) 한 메시지가 끝없이 돈다: 이미 도는 것과 고리면 시작하지 않는다
  (void)app_services(app.context());  // 거쳐 닿는 relay 까지 알려질 때까지
  if (const auto path = loop_back(running_relays(app.context()), input, output); !path.empty()) {
    std::fprintf(stderr, tr("Not started, another srf topic relay would make a loop: %s\n"), loop_text(input, output, path).c_str());
    return 1;
  }
  char id[17];
  std::snprintf(id, sizeof(id), "%016llx", static_cast<unsigned long long>(app.context().id()));
  const auto announced = app.context().services().create_service<srf_engine::msgs::Empty, srf_engine::msgs::Empty>(
      std::string(kRelayService) + id + "/" + input + ">" + output, [](const srf_engine::msgs::Empty& request) { return request; });
  auto subscription = codec->subscribe(app.context().topics(), input, [](const void*) {}, srf_engine::QOS_KEEP_ALL);
  std::fprintf(stderr, tr("Relaying %s → %s (%s). Ctrl+C quit\n"), input.c_str(), output.c_str(), std::string(codec->name).c_str());
  int status = 0;
  while (!g_stop.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    // 거의 같이 시작했거나 나중에 이어진 것: 고리 안에서 id 가 가장 큰 하나만 멈춘다 (모두 같은 것을 보고 같은 답을 낸다)
    const auto path = loop_back(running_relays(app.context()), input, output);
    if (path.empty() || std::any_of(path.begin(), path.end(), [&](const Edge& edge) { return edge.relay > id; })) continue;
    std::fprintf(stderr, tr("Stopped, this relay became part of a loop: %s\n"), loop_text(input, output, path).c_str());
    status = 1;
    break;
  }
  subscription->cancel();
  app.shutdown();
  std::fprintf(stderr, tr("Relayed messages: %llu\n"), static_cast<unsigned long long>(count.load()));
  return status;
}

}  // namespace srf::cli
