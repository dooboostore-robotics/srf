#include "../common.hpp"
#include "srf_engine/app_config.hpp"
#include "srf_engine/net/keys.hpp"
#include "srf_engine/net/message_origin.hpp"

namespace srf::cli {

namespace {

std::string joined(const std::vector<std::string>& items) {
  std::string out;
  for (const auto& item : items) out += (out.empty() ? "" : ", ") + item;
  return out;
}

// 중계만 하는 App: 노드도 화면도 없다. 무엇을 누구 사이에 넘길지는 엔진 (PeerNetworkOptions::relay) 이 정한다
int run_router(const srf_engine::Args& args) {
  srf_engine::Context::Options options;
  options.name = options.network.name = args.get("--name", "router");
  options.network.host = args.get("--host", "0.0.0.0");
  options.network.port = static_cast<std::uint16_t>(args.get("--port", 9000));
  options.network.secret_key = srf_engine::net::secret_key_argument(args);
  const auto path = args.value("--config");
  (path ? srf_engine::AppConfig::load(*path) : srf_engine::AppConfig()).add_network(options.network, srf_engine::net::security_argument(args));  // 붙어도 되는 App 의 목록 (network.clients)
  options.network.relay.enabled = true;
  if (auto apps = args.values("--relay-filter"); !apps.empty()) options.network.relay.filter = {std::move(apps), {}, false};  // 명령줄이 파일의 network.relay.filter 보다 먼저다
  else if (args.flag("--relay-filter")) throw std::invalid_argument(tr("srf.run.relay_filter_has_no_value"));
  std::vector<std::string> filter = options.network.relay.filter.apps;
  if (options.network.relay.filter.all_servers) filter.push_back("servers");
  for (const auto& name : options.network.relay.filter.servers) filter.push_back("server " + name);
  if (const auto unknown = args.unknown(); !unknown.empty()) throw srf_engine::i18n::Error("srf.run.unknown_option", joined(unknown).c_str());
  if (!args.positional().empty()) throw srf_engine::i18n::Error("srf.run.unknown_argument", joined(args.positional()).c_str());

  srf_engine::App app(nullptr, options);
  auto& network = *app.context().peer_network();
  std::fputs(srf_engine::i18n::text("srf.run.relay_filter_ctrl_c_quit", srf_engine::net::app_tag(app.context().name(), app.context().id()).c_str(), options.network.host, static_cast<unsigned>(network.port()), filter.empty() ? tr("srf.run.none_all_apps") : joined(filter).c_str()).c_str(), stdout);
  if (filter.empty()) {
    std::printf("%s", tr("srf.run.warning_this_joins_every_app"));
  }
  std::fflush(stdout);
  std::map<std::uint64_t, srf_engine::net::PeerInfo> attached;
  while (!g_stop.load()) {
    std::map<std::uint64_t, srf_engine::net::PeerInfo> now;
    for (const auto& peer : network.peers()) now[peer.id] = peer;
    const auto report = [&](const char* what, const srf_engine::net::PeerInfo& peer) {
      std::fputs(srf_engine::i18n::text("srf.run.apps", what, srf_engine::net::app_tag(peer.name, peer.id).c_str(), peer.endpoint, now.size()).c_str(), stdout);
    };
    for (const auto& [id, peer] : attached) if (now.count(id) == 0) report(tr("srf.run.disconnected"), peer);
    for (const auto& [id, peer] : now) if (attached.count(id) == 0) report(tr("srf.run.connected"), peer);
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
  const char* what;
  int (*run)(const srf_engine::Args&);
};
constexpr Runnable kApps[] = {
    {"router", "[--name N] [--port P] [--host H] [--config APP_YAML] [--secret-key-file FILE] [--security on|off] [--relay-filter APP]...", srf_engine::i18n::tr_later("srf.run.joins_the_apps_that_connect"), run_router},
};

}  // namespace

// srf app run NAME — srf 에 든 App 을 띄운다. NAME 이 없으면 무엇이 있는지 보인다
int app_run(const std::string& name, const srf_engine::Args& args) {
  for (const auto& app : kApps)
    if (name == app.name && !args.help()) return app.run(args);
  const bool known = name.empty() || args.help();
  if (!known) std::fputs(srf_engine::i18n::text("srf.run.no_such_app", name).c_str(), stderr);
  std::fprintf(known ? stdout : stderr, "%s", tr("srf.run.apps_you_can_run"));
  for (const auto& app : kApps) std::fprintf(known ? stdout : stderr, "  srf app run %s %s   %s\n", app.name, app.usage, tr(app.what));
  return known ? 0 : 2;
}

}  // namespace srf::cli
