#include "common.hpp"

#include "srf_engine/msgs.hpp"
#include "srf_engine/util/json.hpp"

namespace srf::cli {

namespace {

std::string human(double bytes) {
  const char* units[] = {"B", "K", "M", "G", "T"};
  int unit = 0;
  while (bytes >= 1024.0 && unit < 4) bytes /= 1024.0, ++unit;
  char text[32];
  std::snprintf(text, sizeof(text), unit == 0 ? "%.0f%s" : "%.1f%s", bytes, units[unit]);
  return text;
}

std::string join(const std::vector<std::string>& items) {
  std::string out;
  for (const auto& item : items) out += (out.empty() ? "" : ", ") + item;
  return out;
}

}  // namespace

// srf graph — 붙은 App 들 · 연결 · 토픽별 발행 App · 서비스별 주인. 아무 App 하나에 붙으면 (중계로) 전체가 보인다.
//   App 마다 내장 서비스 srf/apps/<id> 가 자기 몫을 JSON 으로 준다 (srf-engine PeerNetwork).
int graph_command(const srf_engine::Args& args) {
  const std::string robot = robot_address(args);
  srf_engine::App app(nullptr, peer_options(args, "srf_graph"));
  if (!wait_connected(app.context(), robot)) {
    return 1;
  }
  auto* network = app.context().peer_network();
  // 서비스 광고가 중계로 다 퍼질 때까지: 목록이 0.5 초 그대로면 (최대 3 초)
  std::vector<std::string> names;
  const auto deadline = Clock::now() + std::chrono::seconds(3);
  auto stable_since = Clock::now();
  while (Clock::now() < deadline && !g_stop.load()) {
    std::vector<std::string> found;
    for (const auto& name : network->remote_services())
      if (name.rfind("srf/apps/", 0) == 0) found.push_back(name);
    if (found != names) {
      names = std::move(found);
      stable_since = Clock::now();
    } else if (!names.empty() && Clock::now() - stable_since > std::chrono::milliseconds(500)) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  if (names.empty()) {
    std::fprintf(stderr, "srf: srf/apps/* 서비스가 없다 (로봇 쪽 srf-engine 이 srf graph 를 지원하지 않는 버전)\n");
    return 1;
  }
  std::vector<srf_engine::Json> apps;
  for (const auto& name : names) {
    try {
      const auto reply = app.context().services().call<srf_engine::msgs::Empty, srf_engine::msgs::String>(name, {});
      if (auto json = srf_engine::Json::parse(reply.data)) apps.push_back(std::move(*json));
    } catch (const std::exception& error) {
      std::fprintf(stderr, "srf: %s: %s\n", name.c_str(), error.what());
    }
  }
  char self[17];
  std::snprintf(self, sizeof(self), "%016llx", static_cast<unsigned long long>(app.context().id()));
  std::map<std::string, std::string> label;  // id → 이름 (짧은 id 를 붙여 같은 이름 여럿을 구분)
  for (const auto& entry : apps) label[entry["id"].as_string()] = entry["app"].as_string() + "#" + entry["id"].as_string().substr(0, 6);

  std::printf("App %zu개\n", apps.size());
  std::printf("  %-40s %-7s %-6s %s\n", "app#id", "listen", "token", "servers");
  for (const auto& entry : apps) {
    std::vector<std::string> servers;
    for (const auto& server : entry["servers"].as_array()) servers.push_back(server.as_string());
    const auto listen = entry["listen"].as_int();
    std::printf("  %-40s %-7s %-6s %s\n", label[entry["id"].as_string()].c_str(),
                listen ? std::to_string(listen).c_str() : "-", entry["token"].as_bool() ? "yes" : "-", join(servers).c_str());
  }

  std::printf("\n연결 (붙인 쪽 → 받은 쪽, 숫자는 붙인 쪽에서 본 것)\n");
  for (const auto& entry : apps) {
    const std::string from = label[entry["id"].as_string()];
    for (const auto& link : entry["links"].as_array()) {
      const std::string other = link["id"].as_string();
      if (other == self) continue;  // 이 srf graph 자신
      const bool out = link["dir"].as_string() == "out";
      if (!out && label.count(other)) continue;  // 받은 쪽 몫 — 붙인 쪽이 이미 보였다
      const std::string to = label.count(other) ? label[other] : link["app"].as_string() + " (응답 없음)";
      std::printf("  %s %s %s  %s  보냄 %s 받음 %s  큐 %lld (%s) 버림 %lld%s\n", from.c_str(), out ? "→" : "←", to.c_str(),
                  link["endpoint"].as_string().c_str(), human(link["tx_bytes"].as_double()).c_str(),
                  human(link["rx_bytes"].as_double()).c_str(), static_cast<long long>(link["queued"].as_int()),
                  human(link["queued_bytes"].as_double()).c_str(), static_cast<long long>(link["dropped"].as_int()),
                  link["ready"].as_bool() ? "" : "  (인증 전)");
    }
  }

  std::map<std::string, std::vector<std::string>> publishers, subscribers, owners;
  for (const auto& entry : apps) {
    const std::string who = label[entry["id"].as_string()];
    for (const auto& topic : entry["publishes"].as_array()) publishers[topic.as_string()].push_back(who);
    for (const auto& topic : entry["subscribes"].as_array()) subscribers[topic.as_string()].push_back(who);
    for (const auto& service : entry["services"].as_array()) owners[service.as_string()].push_back(who);
  }
  // 원래 App 마다 내는 토픽 — 여럿이어도 표시하지 않는다
  const std::set<std::string> shared = {"rosout", "diagnostics", "parameter_events", "srf/apps"};
  std::printf("\n토픽 (! = 내는 App 이 둘 이상)\n");
  std::set<std::string> topics;
  for (const auto& [topic, who] : publishers) topics.insert(topic);
  for (const auto& [topic, who] : subscribers) topics.insert(topic);
  for (const auto& topic : topics) {
    const auto& pubs = publishers[topic];
    std::printf("  %s %-36s 냄: %s   받음: %s\n", pubs.size() > 1 && !shared.count(topic) ? "!" : " ", topic.c_str(),
                pubs.empty() ? "-" : join(pubs).c_str(), subscribers[topic].empty() ? "-" : join(subscribers[topic]).c_str());
  }
  // 서비스는 파라미터 서비스까지 수백 개라 기본은 주인이 둘 이상인 것만 (--services: 전부)
  const bool all = args.flag("--services");
  std::printf("\n서비스 %zu개%s (! = 주인이 둘 이상 — call 에 app 을 지정하지 않으면 가까운 쪽)\n", owners.size(),
              all ? "" : ", 주인이 둘 이상인 것만 — 전부: --services");
  for (const auto& [service, who] : owners)
    if (all || who.size() > 1) std::printf("  %s %-36s %s\n", who.size() > 1 ? "!" : " ", service.c_str(), join(who).c_str());
  return 0;
}

}  // namespace srf::cli
