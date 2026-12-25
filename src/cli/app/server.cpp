#include "../common.hpp"
#include "srf_engine/msgs.hpp"

namespace srf::cli {

// srf app server add|move APP HOST:PORT PUBLIC_KEY · remove APP HOST:PORT — 켜져 있는 App 이 붙어 가는 서버를 바꾼다 (엔진의 nodes::AppNode)
int app_server(const srf_engine::Args& args) {
  const auto words = args.positional();
  const std::string what = words.empty() ? "" : words[0];
  if (!((what == "add" || what == "move") && words.size() == 4) && !(what == "remove" && words.size() == 3)) {
    std::fprintf(stderr, "usage: srf app server add|move APP HOST:PORT PUBLIC_KEY | remove APP HOST:PORT   [--server HOST:PORT] [--key-file FILE] [--server-key KEY] [--app-key APP=KEY] [--config APP_YAML]\n");
    return 2;
  }
  const auto app = srf_engine::net::parse_app(words[1]);
  srf_engine::msgs::ServerRequest request;
  const auto colon = words[2].rfind(':');
  const std::string port = colon == std::string::npos ? "" : words[2].substr(colon + 1);
  if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos || std::stoul(port) == 0 || std::stoul(port) > 65535 || colon == 0) throw std::invalid_argument("'" + words[2] + "' 는 HOST:PORT 가 아니다");
  request.host = words[2].substr(0, colon);
  request.port = static_cast<std::uint16_t>(std::stoul(port));
  if (words.size() == 4) request.public_key = words[3];

  srf_engine::App cli(nullptr, peer_options(args, "srf_app"));
  auto& context = cli.context();
  if (!wait_connected(context, server_address(args))) return 1;
  const auto deadline = Clock::now() + std::chrono::seconds(3);  // 막 붙어 아직 서비스 목록이 안 왔을 수 있다
  while (true) {
    try {
      const auto answer = context.services().call<srf_engine::msgs::ServerRequest, srf_engine::msgs::TriggerResponse>("app/" + what + "_server", request, app);
      std::fprintf(answer.success ? stdout : stderr, "%s: %s\n", words[1].c_str(), answer.message.c_str());
      return answer.success ? 0 : 1;
    } catch (const srf_engine::ServiceNotFoundError&) {
      if (g_stop.load() || Clock::now() > deadline) throw std::runtime_error(words[1] + " 에 닿지 않거나 그 App 이 이 명령을 받지 않는다 (그 App 의 network.security 가 켜져 있고, clients 에 이 명령의 열쇠가 있고, 이쪽에 그 App 의 공개키 --app-key · --config 가 있어야 한다)");
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
}

}  // namespace srf::cli
