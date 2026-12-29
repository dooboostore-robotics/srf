#include "collect.hpp"

#include <functional>
#include "srf_engine/util/i18n/text.hpp"

namespace srf::cli {

namespace {

std::string join(const std::vector<std::string>& items) {
  std::string out;
  for (const auto& item : items) out += (out.empty() ? "" : ", ") + item;
  return out;
}

}  // namespace

// srf app graph — App 들 · 연결 · 토픽별 발행 App · 서비스별 주인. App 마다 내장 서비스 srf/apps/<id> 가 자기 몫을 JSON 으로 준다 (srf-engine PeerNetwork).
int app_graph(const srf_engine::Args& args) {
  auto found = collect_apps(args, "srf_app");
  std::vector<srf_engine::Json> apps;
  std::map<std::string, std::string> label;  // id (16 진 16 자리) → "이름#id"
  for (auto& app : found.apps) {
    if (!app.problem.empty()) {
      std::fprintf(stderr, "srf: %s %s: %s\n", app.tag().c_str(), app.address.c_str(), app.problem.c_str());
      continue;
    }
    label[app.info["id"].as_string()] = app.tag();
    apps.push_back(std::move(app.info));
  }
  if (apps.empty()) {
    std::fprintf(stderr, "%s", tr("srf.graph.no_app_connected_see_srf"));
    return 1;
  }
  char self[17];
  std::snprintf(self, sizeof(self), "%016llx", static_cast<unsigned long long>(found.app->context().id()));

  std::fputs(srf_engine::i18n::text("srf.graph.apps", apps.size()).c_str(), stdout);
  std::printf("  %-40s %-7s %-6s %s\n", "app", "listen", "keys", "servers");
  for (const auto& entry : apps) {
    std::vector<std::string> servers;
    for (const auto& server : entry["servers"].as_array()) if (server["connect"].as_bool()) servers.push_back(srf_engine::net::server_text(server));
    const auto listen = entry["listen"].as_int();
    std::printf("  %-40s %-7s %-6s %s\n", label[entry["id"].as_string()].c_str(),
                listen ? std::to_string(listen).c_str() : "-", entry["authenticated"].as_bool() ? "yes" : "-", join(servers).c_str());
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
        via["?" + link["app"].as_string() + "|" + id] = link_stats(link) + " " + tr("srf.graph.as_its_parent_sees_it");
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
                    unknown ? (id.substr(1) + " " + tr("srf.graph.no_answer")).c_str() : label[id].c_str(), listen.c_str(),
                    stats == via.end() ? "" : ("   " + stats->second).c_str(), again ? tr("srf.graph.above") : "");
        if (unknown || again) return;
        shown.insert(id);
        const auto& kids = children[id];
        for (std::size_t i = 0; i < kids.size(); ++i)
          print_tree(kids[i], id, root ? "" : prefix + (last ? "   " : "│  "), false, i + 1 == kids.size());
      };
  std::printf("\n%s", tr("srf.graph.tree_parent_server_child_the"));
  for (const auto& entry : apps)
    if (!has_parent.count(entry["id"].as_string())) print_tree(entry["id"].as_string(), "", "", true, true);
  for (const auto& entry : apps)  // 뿌리 없이 고리로만 이어진 App 들
    if (!shown.count(entry["id"].as_string())) print_tree(entry["id"].as_string(), "", "", true, true);

  std::printf("\n%s", tr("srf.graph.links_client_server_numbers_as"));
  for (const auto& entry : apps) {
    const std::string from = label[entry["id"].as_string()];
    for (const auto& link : entry["links"].as_array()) {
      const std::string other = link["id"].as_string();
      if (other == self) continue;  // 이 명령 자신
      const bool out = link["dir"].as_string() == "out";
      if (!out && label.count(other)) continue;  // 받은 쪽 몫 — 붙인 쪽이 이미 보였다
      const std::string to = label.count(other) ? label[other] : link["app"].as_string() + " " + tr("srf.graph.no_answer");
      std::printf("  %s %s %s  %s  %s  sent %s received %s  queued %lld (%s) dropped %lld%s\n", from.c_str(), out ? "→" : "←", to.c_str(),
                  link["endpoint"].as_string().c_str(), link_stats(link).c_str(), short_bytes(link["tx_bytes"].as_double()).c_str(),
                  short_bytes(link["rx_bytes"].as_double()).c_str(), static_cast<long long>(link["queued"].as_int()),
                  short_bytes(link["queued_bytes"].as_double()).c_str(), static_cast<long long>(link["dropped"].as_int()),
                  link["ready"].as_bool() ? "" : tr("srf.graph.not_verified_yet"));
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
  std::printf("\n%s", tr("srf.graph.topics_more_than_one_app"));
  std::set<std::string> topics;
  for (const auto& [topic, who] : publishers) topics.insert(topic);
  for (const auto& [topic, who] : subscribers) topics.insert(topic);
  for (const auto& topic : topics) {
    const auto& pubs = publishers[topic];
    std::printf("  %s %-36s from: %s   to: %s\n", pubs.size() > 1 && !shared.count(topic) ? "!" : " ", topic.c_str(),
                pubs.empty() ? "-" : join(pubs).c_str(), subscribers[topic].empty() ? "-" : join(subscribers[topic]).c_str());
  }
  // 서비스는 파라미터 서비스까지 수백 개라 기본은 주인이 둘 이상인 것만 (--services: 전부)
  const bool all = args.flag("--services");
  std::fputs(srf_engine::i18n::text("srf.graph.services_more_than_one_app", owners.size()).c_str(), stdout);
  if (!all) std::printf("%s", tr("srf.graph.only_those_are_shown_all"));
  for (const auto& [service, who] : owners)
    if (all || who.size() > 1) std::printf("  %s %-36s %s\n", who.size() > 1 ? "!" : " ", service.c_str(), join(who).c_str());
  return 0;
}

}  // namespace srf::cli
