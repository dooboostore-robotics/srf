#include "../common.hpp"
#include "srf_engine/app_config.hpp"
#include "srf_engine/net/keys.hpp"

namespace srf::cli {

namespace {

std::string joined(const std::vector<std::string>& items) {
  std::string out;
  for (const auto& item : items) out += (out.empty() ? "" : ", ") + item;
  return out;
}

// 중계만 하는 App: 노드도 화면도 없다. 무엇을 누구 사이에 넘길지는 엔진 (PeerNetworkOptions::relay · relay_filter) 이 정한다
int run_router(const srf_engine::Args& args) {
  srf_engine::Context::Options options;
  options.name = options.network.name = args.get("--name", "router");
  options.network.host = args.get("--host", "0.0.0.0");
  options.network.port = static_cast<std::uint16_t>(args.get("--port", 9000));
  options.network.relay = true;
  options.network.secret_key = srf_engine::net::key_argument(args);
  const auto path = args.value("--config");
  (path ? srf_engine::AppConfig::load(*path) : srf_engine::AppConfig()).add_network(options.network, srf_engine::net::security_argument(args));  // 붙어도 되는 App 의 목록 (network.clients)
  options.network.relay_filter = args.values("--relay-filter");
  if (options.network.relay_filter.empty() && args.flag("--relay-filter")) {
    throw std::invalid_argument("--relay-filter 의 값이 비었다 — '#id' 로 시작하는 글은 셸이 주석으로 읽는다. 따옴표로 감싼다: --relay-filter '#e2a643'");
  }
  if (const auto unknown = args.unknown(); !unknown.empty()) throw std::invalid_argument("모르는 옵션: " + joined(unknown));
  if (!args.positional().empty()) throw std::invalid_argument("모르는 인자: " + joined(args.positional()));

  srf_engine::App app(nullptr, options);
  auto& network = *app.context().peer_network();
  std::printf("%s  %s:%u  relay_filter: %s   (Ctrl+C 로 끝낸다)\n", srf_engine::net::app_tag(app.context().name(), app.context().id()).c_str(), options.network.host.c_str(),
              static_cast<unsigned>(network.port()), options.network.relay_filter.empty() ? "없음 (모두)" : joined(options.network.relay_filter).c_str());
  if (options.network.relay_filter.empty()) {
    std::printf("주의: 붙은 App 모두를 잇는다 — 로봇이 여럿이면 한 로봇의 cmd_vel 이 다른 로봇을 몬다. viz 와만 이으려면 --relay-filter viz\n");
  }
  std::fflush(stdout);
  std::map<std::uint64_t, srf_engine::net::PeerInfo> attached;
  while (!g_stop.load()) {
    std::map<std::uint64_t, srf_engine::net::PeerInfo> now;
    for (const auto& peer : network.peers()) now[peer.id] = peer;
    const auto report = [&](const char* what, const srf_engine::net::PeerInfo& peer) {
      std::printf("%s %s  %s  (App %zu 개)\n", what, srf_engine::net::app_tag(peer.name, peer.id).c_str(), peer.endpoint.c_str(), now.size());
    };
    for (const auto& [id, peer] : attached) if (now.count(id) == 0) report("떨어짐", peer);
    for (const auto& [id, peer] : now) if (attached.count(id) == 0) report("붙음", peer);
    std::fflush(stdout);
    attached = std::move(now);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  app.shutdown();
  return 0;
}

struct Runnable {
  const char* name;
  const char* usage;
  int (*run)(const srf_engine::Args&);
};
constexpr Runnable kApps[] = {
    {"router", "[--name N] [--port P] [--host H] [--config APP_YAML] [--key-file FILE] [--security on|off] [--relay-filter APP]...   붙은 App 들을 이어 준다 (중계 서버)", run_router},
};

}  // namespace

// srf app run NAME — srf 에 든 App 을 띄운다. NAME 이 없으면 무엇이 있는지 보인다
int app_run(const std::string& name, const srf_engine::Args& args) {
  for (const auto& app : kApps)
    if (name == app.name && !args.help()) return app.run(args);
  const bool known = name.empty() || args.help();
  if (!known) std::fprintf(stderr, "srf: '%s' 이라는 App 이 없다\n", name.c_str());
  std::fprintf(known ? stdout : stderr, "띄울 수 있는 App:\n");
  for (const auto& app : kApps) std::fprintf(known ? stdout : stderr, "  srf app run %s %s\n", app.name, app.usage);
  return known ? 0 : 2;
}

}  // namespace srf::cli
