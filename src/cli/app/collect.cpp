#include "collect.hpp"

#include <future>
#include <tuple>

#include "srf_engine/util/env.hpp"
#include "srf_engine/net/message_origin.hpp"
#include "srf_engine/net/app_filter.hpp"
#include "srf_engine/util/i18n/error.hpp"

namespace srf::cli {

namespace {
constexpr const char* kAppService = "srf/apps/";  // + App id (16 진 16 자리)

std::uint64_t parse_id(const std::string& hex) { return std::strtoull(hex.c_str(), nullptr, 16); }
}  // namespace

AppCollection collect_apps(const srf_engine::Args& args, const std::string& name) {
  AppCollection out;
  srf_engine::Context::Options options;
  options.name = options.network.name = name;
  const auto known = add_keys(args, options.network);
  options.network.rpc_timeout_sec = args.get("--timeout", options.network.rpc_timeout_sec);

  const std::string robot = args.get("--server", srf_engine::env::get("SRF_SERVER", "auto"));
  const double seconds = args.get("--seconds", 2.0);
  std::map<std::uint64_t, FoundApp> found;  // id → App
  if (robot != "auto") {
    options.network.servers.emplace_back(robot, server_public_key(args, known, robot));
  } else {
    for (const auto& peer : srf_engine::net::discover(seconds)) {
      FoundApp app;
      app.name = peer.name;
      app.id = peer.id;
      app.address = peer.host + ":" + std::to_string(peer.port);
      app.protocol = peer.version;
      app.listed_only = peer.auth;
      std::string key = peer.auth ? server_public_key(args, known, app.address) : "";
      if (peer.auth && key.empty()) {  // 이름은 상대가 댄 것이다: 가짜면 그 공개키를 증명하지 못해 붙지 않는다
        for (const auto& entry : options.network.apps) {
          if (srf_engine::net::parse_app(entry.app).matches(peer.id, peer.name)) {
            key = entry.public_key;
            break;
          }
        }
      }
      if (peer.version != srf_engine::net::kPeerProtocolVersion) {
        app.problem = text("srf.collect.another_protocol_v_this_srf", static_cast<int>(peer.version), static_cast<int>(srf_engine::net::kPeerProtocolVersion));
      } else if (peer.auth && (key.empty() || options.network.secret_key.empty())) {
        app.problem = key.empty() ? tr("srf.collect.its_security_is_on_give") : tr("srf.collect.its_security_is_on_give_2");
      } else if (peer.auth != options.network.security_on()) {
        app.problem = peer.auth ? tr("srf.collect.its_security_is_on_but") : tr("srf.collect.its_security_is_off_give");
      } else {
        app.problem = peer.auth ? tr("srf.collect.cannot_connect_another_key_or") : tr("srf.collect.cannot_connect");  // 붙으면 지운다
        options.network.servers.emplace_back(app.address, key);
      }
      if (app.id == 0) out.apps.push_back(std::move(app));  // id 를 안 알리는 옛 규격: 붙지 못한다
      else found[app.id] = std::move(app);
    }
  }
  if (options.network.servers.empty()) {  // 찾은 것이 없거나 붙을 수 있는 것이 없다
    for (auto& [id, app] : found) out.apps.push_back(std::move(app));
    return out;
  }

  const std::size_t expected = options.network.servers.size();
  out.app = std::make_unique<srf_engine::App>(nullptr, options);
  auto& context = out.app->context();
  const auto deadline = Clock::now() + std::chrono::seconds(robot != "auto" ? 5 : 3);
  while (Clock::now() < deadline && !g_stop.load() && context.peer_network()->peers().size() < expected) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  std::map<std::uint64_t, std::string> direct;  // id → 붙은 주소
  for (const auto& peer : context.peer_network()->peers()) direct[peer.id] = peer.endpoint;
  if (direct.empty() && robot != "auto") {
    FoundApp app;
    app.address = robot;
    app.problem = tr("srf.collect.cannot_connect_check_the_address");
    out.apps.push_back(std::move(app));
    return out;
  }

  // 닿는 App 모두에게 한꺼번에 묻는다 (답하지 않는 App 하나가 나머지를 늦추지 않게)
  std::map<std::uint64_t, std::future<std::string>> asked;
  for (const auto& service : app_services(context)) {
    const auto id = parse_id(service.substr(std::string(kAppService).size()));
    asked[id] = std::async(std::launch::async, [&context, service, id] {
      return context.services().call<srf_engine::msgs::Empty, srf_engine::msgs::String>(service, {}, srf_engine::net::app_id(id)).data;
    });
  }
  for (auto& [id, answer] : asked) {
    auto& app = found[id];
    app.id = id;
    if (app.name.empty()) app.name = srf_engine::net::app_name(id);
    if (const auto at = direct.find(id); at != direct.end()) {
      app.direct = true;
      if (app.address.empty()) app.address = at->second;
    }
    try {
      auto info = srf_engine::Json::parse(answer.get());
      if (!info) throw std::runtime_error(tr("srf.collect.the_answer_cannot_be_read"));
      app.info = std::move(*info);
      app.name = app.info["app"].as_string();
      app.protocol = static_cast<int>(app.info["protocol"].as_int());
      app.listed_only = app.info["authenticated"].as_bool();
      app.problem.clear();
    } catch (const std::exception& error) {
      app.problem = text("srf.collect.no_answer", srf_engine::i18n::local_message(error).c_str());
    }
  }

  // 무엇을 거쳐 닿나: 바로 붙은 App 에서 연결을 따라 가까운 것부터
  std::vector<std::uint64_t> reached;
  for (const auto& [id, app] : found) if (app.direct) reached.push_back(id);
  std::set<std::uint64_t> seen(reached.begin(), reached.end());
  for (std::size_t i = 0; i < reached.size(); ++i) {
    const auto& from = found[reached[i]];
    if (from.info.is_null()) continue;
    for (const auto& link : from.info["links"].as_array()) {
      const auto id = parse_id(link["id"].as_string());
      if (found.count(id) == 0 || !seen.insert(id).second) continue;
      if (!found[id].info.is_null()) found[id].via = from.tag();
      reached.push_back(id);
    }
  }
  for (auto& [id, app] : found) out.apps.push_back(std::move(app));
  std::sort(out.apps.begin(), out.apps.end(), [](const FoundApp& a, const FoundApp& b) { return std::tie(a.name, a.id) < std::tie(b.name, b.id); });
  return out;
}

}  // namespace srf::cli
