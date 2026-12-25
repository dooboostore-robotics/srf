#include "collect.hpp"

namespace srf::cli {

// srf app list — 같은 네트워크의 App 과 그 너머 (중계) 의 App. 붙지 못한 App 도 까닭과 함께 한 줄
int app_list(const srf_engine::Args& args) {
  const auto found = collect_apps(args, "srf_app");
  if (found.apps.empty()) {
    std::printf("찾지 못했다. 같은 네트워크인지, App 이 기다리는 포트를 열고 알림 (announce) 을 켰는지 확인하라 — 주소를 알면 --server HOST:PORT\n");
    return 1;
  }
  std::printf("%-28s %-22s %-8s %-5s  %s\n", "app", "address", "protocol", "keys", "reach");
  for (const auto& app : found.apps) {
    const std::string reach = !app.problem.empty() ? "✗ " + app.problem : app.direct ? "직접" : "거쳐: " + (app.via.empty() ? "?" : app.via);
    std::printf("%-28s %-22s %-8s %-5s  %s\n", app.tag().c_str(), app.address.empty() ? "-" : app.address.c_str(),
                app.protocol ? ("v" + std::to_string(app.protocol)).c_str() : "?", app.listed_only ? "yes" : app.protocol ? "-" : "?", reach.c_str());
  }
  std::printf("\n붙기: --server <address>   자세히: srf app info '<app>'\n");
  return std::any_of(found.apps.begin(), found.apps.end(), [](const FoundApp& app) { return app.problem.empty(); }) ? 0 : 1;
}

}  // namespace srf::cli
