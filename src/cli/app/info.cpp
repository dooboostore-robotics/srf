#include "collect.hpp"
#include "srf_engine/net/message_origin.hpp"
#include "srf_engine/net/app_filter.hpp"
#include "srf_engine/util/i18n/text.hpp"

namespace srf::cli {

namespace {

const std::string kSendGoal = "/send_goal", kCancelGoal = "/cancel_goal";  // 액션 하나가 내는 서비스 둘

void section(const char* title, const std::vector<std::string>& lines) {
  std::printf("  %s:\n", title);
  for (const auto& line : lines) std::printf("    %s\n", line.c_str());
}

std::string qos_text(const srf_engine::Json& endpoint) {
  char text[96];
  std::string out = endpoint["depth"].is_null() ? "KEEP_ALL" : "KEEP_LAST (" + std::to_string(endpoint["depth"].as_int()) + ")";
  out += endpoint["latched"].as_bool() ? ", TRANSIENT_LOCAL" : ", VOLATILE";
  for (const char* key : {"lifespan", "deadline"}) {
    if (const double value = endpoint[key].as_double(); value > 0.0) std::snprintf(text, sizeof(text), ", %s %g s", key, value), out += text;
  }
  return out;
}

// 묶음의 차례 · 이름은 ros2 node info 와 같다 (Subscribers · Publishers · Service Servers · Action Servers). 앞의 Nodes 와 뒤의 Links 부터는 srf 가 더한 것.
//   서비스 · 액션을 부르는 쪽 (Service Clients · Action Clients) 은 App 이 알리지 않아 적지 않는다
//   self: 이 명령 자신 (연결 · 시계 차이에서 뺀다)
void print_app(const FoundApp& app, std::uint64_t self) {
  std::printf("%s\n", app.tag().c_str());
  if (!app.problem.empty()) {
    std::printf("  %s\n", app.problem.c_str());
    return;
  }
  const auto& info = app.info;
  std::map<std::string, std::string> nodes;  // 이름 → 클래스
  std::vector<std::string> topics[2];  // [0] 구독, [1] 발행
  for (const auto& endpoint : info["endpoints"].as_array()) {
    const std::string node = endpoint["node"].as_string();
    if (!node.empty()) nodes[node] = endpoint["node_class"].as_string();
    topics[endpoint["publisher"].as_bool() ? 1 : 0].push_back(endpoint["topic"].as_string() + ": " + endpoint["type"].as_string() + "  [" + qos_text(endpoint) + "]  " + (node.empty() ? "?" : node));
  }
  std::set<std::string> services;
  std::vector<std::string> actions;
  for (const auto& entry : info["services"].as_array()) services.insert(entry.as_string());
  for (const auto& service : std::set<std::string>(services)) {
    if (!service.ends_with(kSendGoal)) continue;
    const std::string action = service.substr(0, service.size() - kSendGoal.size());
    if (services.erase(action + kCancelGoal) == 0) continue;
    services.erase(service);
    actions.push_back(action);
  }
  for (auto& list : topics) std::sort(list.begin(), list.end());
  std::vector<std::string> node_lines;
  for (const auto& [node, node_class] : nodes) node_lines.push_back(node + ": " + (node_class.empty() ? "?" : node_class));
  section("Nodes", node_lines);
  section("Subscribers", topics[0]);
  section("Publishers", topics[1]);
  section("Service Servers", {services.begin(), services.end()});
  section("Action Servers", actions);
  std::vector<std::string> links, clocks;
  const auto id_of = [](const srf_engine::Json& entry) -> std::uint64_t { return std::strtoull(entry["id"].as_string().c_str(), nullptr, 16); };
  for (const auto& link : info["links"].as_array()) {
    if (id_of(link) == self) continue;
    links.push_back((link["dir"].as_string() == "out" ? "→ " : "← ") + srf_engine::net::app_tag(link["app"].as_string(), id_of(link)) + "  " +
                    link["endpoint"].as_string() + "  " + link_stats(link) + "  dropped " + std::to_string(link["dropped"].as_int()));
  }
  section("Links", links);
  std::vector<std::string> servers;
  for (const auto& server : info["servers"].as_array()) servers.push_back(srf_engine::net::server_text(server));
  section("Servers", servers);
  for (const auto& clock : info["clocks"].as_array())
    if (id_of(clock) != self) clocks.push_back(srf_engine::net::app_tag(clock["app"].as_string(), id_of(clock)) + "  " + clock["text"].as_string());
  section("Clock offsets", clocks);
  const std::string filter = srf_engine::net::relay_filter_text(info["relay"]);
  std::printf("  Relay: %s\n  Relay filter: %s\n", info["relay"]["enabled"].as_bool() ? "true" : "false", filter.empty() ? "-" : filter.c_str());
}

}  // namespace

// srf app info APP — App 하나 (같은 이름이 여럿이면 모두). APP = "이름" · "이름#id" · "#id"
int app_info(const srf_engine::Args& args) {
  if (args.positional().empty()) {
    std::fprintf(stderr, "usage: srf app info APP... [--server HOST:PORT]   APP = name · name#id · '#id' · '/regex/'\n");
    return 2;
  }
  const auto wanted = srf_engine::net::AppFilter(args.positional());
  srf_engine::net::refuse_nodes(wanted, "srf app info");
  const auto found = collect_apps(args, "srf_app");
  int shown = 0;
  for (const auto& app : found.apps) {
    if (!wanted.matches(app.id, app.name)) continue;
    if (shown++) std::printf("\n");
    print_app(app, found.app ? found.app->context().id() : 0);
  }
  if (shown == 0) {
    std::fputs(srf_engine::i18n::text("srf.info.no_such_app_see_srf", srf_engine::net::to_string(wanted).c_str()).c_str(), stderr);
    return 1;
  }
  return 0;
}

}  // namespace srf::cli
