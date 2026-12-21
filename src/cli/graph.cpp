#include "common.hpp"

#include <functional>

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

// 왕복 지연 · 속도 (붙인 쪽에서 본 것: ↑ 보냄 ↓ 받음)
std::string link_stats(const srf_engine::Json& link) {
  const double rtt = link["rtt_ms"].as_double(-1.0);
  char text[96];
  char rtt_text[24] = "-";
  if (rtt >= 0.0) std::snprintf(rtt_text, sizeof(rtt_text), rtt < 10.0 ? "%.1fms" : "%.0fms", rtt);
  std::snprintf(text, sizeof(text), "rtt %s  ↑%s/s ↓%s/s", rtt_text,
                human(link["tx_rate"].as_double()).c_str(), human(link["rx_rate"].as_double()).c_str());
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

  // 트리: 받은 쪽 (서버) 이 부모, 붙인 쪽 (클라이언트) 이 자식. 아무 데도 안 붙은 App 이 뿌리.
  //   여러 서버에 붙은 App 은 각 부모 아래 다시 나온다 ("위" — 그 아래는 한 번만). 고리여도 끝난다
  std::map<std::string, std::vector<std::string>> children;  // 부모 id → 자식 id (모르는 App 은 "?이름")
  std::set<std::string> has_parent;
  std::map<std::string, std::string> via;  // "자식|부모" → 그 연결의 rtt · 속도
  for (const auto& entry : apps) {
    const std::string id = entry["id"].as_string();
    for (const auto& link : entry["links"].as_array()) {
      const std::string other = link["id"].as_string();
      if (other == self) continue;
      if (link["dir"].as_string() == "out" && label.count(other)) {
        children[other].push_back(id);
        has_parent.insert(id);
        via[id + "|" + other] = link_stats(link);
      } else if (link["dir"].as_string() == "in" && !label.count(other)) {
        children[id].push_back("?" + link["app"].as_string());  // 붙었지만 srf/apps 에 답하지 않은 App (닿지 않거나 늦었다)
        via["?" + link["app"].as_string() + "|" + id] = link_stats(link) + " (부모에서 본 것)";
      }
    }
  }
  std::set<std::string> shown;
  std::function<void(const std::string&, const std::string&, const std::string&, bool, bool)> print_tree =
      [&](const std::string& id, const std::string& parent, const std::string& prefix, bool root, bool last) {
        const bool unknown = id[0] == '?';
        const bool again = !unknown && shown.count(id);
        std::string listen;
        for (const auto& entry : apps)
          if (entry["id"].as_string() == id && entry["listen"].as_int()) listen = "  :" + std::to_string(entry["listen"].as_int());
        const auto stats = via.find(id + "|" + parent);
        std::printf("  %s%s%s%s%s%s\n", prefix.c_str(), root ? "" : (last ? "└─ " : "├─ "),
                    unknown ? (id.substr(1) + " (응답 없음)").c_str() : label[id].c_str(), listen.c_str(),
                    stats == via.end() ? "" : ("   " + stats->second).c_str(), again ? "  (위)" : "");
        if (unknown || again) return;
        shown.insert(id);
        const auto& kids = children[id];
        for (std::size_t i = 0; i < kids.size(); ++i)
          print_tree(kids[i], id, root ? "" : prefix + (last ? "   " : "│  "), false, i + 1 == kids.size());
      };
  std::printf("\n트리 (부모 = 받은 쪽, 자식 = 거기 붙은 App · rtt 왕복 지연 · ↑자식이 보냄 ↓자식이 받음)\n");
  for (const auto& entry : apps)
    if (!has_parent.count(entry["id"].as_string())) print_tree(entry["id"].as_string(), "", "", true, true);
  for (const auto& entry : apps)  // 뿌리 없이 고리로만 이어진 App 들
    if (!shown.count(entry["id"].as_string())) print_tree(entry["id"].as_string(), "", "", true, true);

  std::printf("\n연결 (붙인 쪽 → 받은 쪽, 숫자는 붙인 쪽에서 본 것)\n");
  for (const auto& entry : apps) {
    const std::string from = label[entry["id"].as_string()];
    for (const auto& link : entry["links"].as_array()) {
      const std::string other = link["id"].as_string();
      if (other == self) continue;  // 이 srf graph 자신
      const bool out = link["dir"].as_string() == "out";
      if (!out && label.count(other)) continue;  // 받은 쪽 몫 — 붙인 쪽이 이미 보였다
      const std::string to = label.count(other) ? label[other] : link["app"].as_string() + " (응답 없음)";
      std::printf("  %s %s %s  %s  %s  누적 보냄 %s 받음 %s  큐 %lld (%s) 버림 %lld%s\n", from.c_str(), out ? "→" : "←", to.c_str(),
                  link["endpoint"].as_string().c_str(), link_stats(link).c_str(), human(link["tx_bytes"].as_double()).c_str(),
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
