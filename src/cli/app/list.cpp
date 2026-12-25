#include "collect.hpp"

namespace srf::cli {

// srf app list — 같은 네트워크의 App 과 그 너머 (중계) 의 App. 붙지 못한 App 도 까닭과 함께 한 줄
int app_list(const srf_engine::Args& args) {
  const auto found = collect_apps(args, "srf_app");
  if (found.apps.empty()) {
    std::printf("%s", tr("No app found. Check that the apps run with --port, have announce on and are on the same network. If you know the address, use --server HOST:PORT.\n"));
    return 1;
  }
  std::printf("%-28s %-22s %-8s %-5s  %s\n", "app", "address", "protocol", "keys", "reach");
  for (const auto& app : found.apps) {
    const std::string reach = !app.problem.empty() ? "✗ " + app.problem : app.direct ? std::string("direct") : "via " + (app.via.empty() ? "?" : app.via);
    std::printf("%-28s %-22s %-8s %-5s  %s\n", app.tag().c_str(), app.address.empty() ? "-" : app.address.c_str(),
                app.protocol ? ("v" + std::to_string(app.protocol)).c_str() : "?", app.listed_only ? "yes" : app.protocol ? "-" : "?", reach.c_str());
  }
  std::printf("\n%s", tr("Connect: --server ADDRESS   Details: srf app info 'APP'\n"));
  return std::any_of(found.apps.begin(), found.apps.end(), [](const FoundApp& app) { return app.problem.empty(); }) ? 0 : 1;
}

}  // namespace srf::cli
