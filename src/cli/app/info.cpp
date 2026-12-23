#include "collect.hpp"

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
  for (const auto& clock : info["clocks"].as_array())
    if (id_of(clock) != self) clocks.push_back(srf_engine::net::app_tag(clock["app"].as_string(), id_of(clock)) + "  " + clock["text"].as_string());
  section("Clock offsets", clocks);
  std::string filter;
  for (const auto& entry : info["relay_filter"].as_array()) filter += (filter.empty() ? "" : ", ") + entry.as_string();
  std::printf("  Relay: %s\n  Relay filter: %s\n", info["relay"].as_bool() ? "true" : "false", filter.empty() ? "-" : filter.c_str());
}

}  // namespace

// srf app info APP — App 하나 (같은 이름이 여럿이면 모두). APP = "이름" · "이름#id" · "#id"
int app_info(const srf_engine::Args& args) {
  if (args.positional().size() != 1) {
    std::fprintf(stderr, "usage: srf app info APP [--robot HOST:PORT]   APP = 이름 · 이름#id · '#id' ('#' 으로 시작하면 셸이 주석으로 읽으니 따옴표로 감싼다)\n");
    return 2;
  }
  const auto wanted = srf_engine::net::parse_app(args.positional()[0]);
  const auto found = collect_apps(args, "srf_app");
  int shown = 0;
  for (const auto& app : found.apps) {
    const srf_engine::net::AppFilter by_id{wanted.id, {}, wanted.id_digits};
    if (!by_id.matches(app.id) || (!wanted.name.empty() && app.name != wanted.name)) continue;
    if (shown++) std::printf("\n");
    print_app(app, found.app ? found.app->context().id() : 0);
  }
  if (shown == 0) {
    std::fprintf(stderr, "srf: '%s' 인 App 이 없다 (srf app list 로 확인 — id 는 App 을 다시 켜면 바뀐다)\n", args.positional()[0].c_str());
    return 1;
  }
  return 0;
}

}  // namespace srf::cli
