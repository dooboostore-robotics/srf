#include "../common.hpp"
#include "srf_engine/msgs.hpp"
#include "srf_engine/net/keys.hpp"
#include "srf_engine/service/service_not_found_error.hpp"
#include "srf_engine/net/app_filter.hpp"
#include "srf_engine/util/i18n/error.hpp"

namespace srf::cli {
namespace {

using srf_engine::msgs::TriggerResponse;

// 켜져 있는 App 의 "app/…" 서비스를 부르고 (엔진의 nodes::AppNode) 그 답을 찍는다
template <class Request>
int ask(const srf_engine::Args& args, const std::string& name, const std::string& service, const Request& request) {
  const auto app = srf_engine::net::parse_app(name);
  srf_engine::App cli(nullptr, peer_options(args, "srf_app"));
  auto& context = cli.context();
  if (!wait_connected(context, server_address(args))) return 1;
  const auto deadline = Clock::now() + std::chrono::seconds(3);  // 막 붙어 아직 서비스 목록이 안 왔을 수 있다
  while (true) {
    try {
      const auto answer = context.services().call<Request, TriggerResponse>("app/" + service, request, app);
      std::fprintf(answer.success ? stdout : stderr, "%s: %s\n", name.c_str(), answer.message.c_str());
      return answer.success ? 0 : 1;
    } catch (const srf_engine::ServiceNotFoundError&) {
      if (g_stop.load() || Clock::now() > deadline) throw srf_engine::i18n::Error("srf.server.cannot_reach_or_it_does", name.c_str());
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
}

constexpr const char* kCommon = "   [--server HOST:PORT] [--secret-key-file FILE] [--server-public-key KEY] [--app-public-key APP=KEY] [--config APP_YAML]\n";

int usage(const char* text) {
  std::fprintf(stderr, "usage: %s%s", text, kCommon);
  return 2;
}

// "HOST:PORT" 면 주소, 아니면 이름
srf_engine::msgs::ServerRequest server_request(const std::string& text, bool address_only) {
  srf_engine::msgs::ServerRequest request;
  const auto colon = text.rfind(':');
  const std::string port = colon == std::string::npos ? "" : text.substr(colon + 1);
  if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos || std::stoul(port) == 0 || std::stoul(port) > 65535 || colon == 0) {
    if (address_only || colon != std::string::npos) throw srf_engine::i18n::Error("srf.server.not_host_port", text.c_str());
    request.name = text;
    return request;
  }
  request.host = text.substr(0, colon);
  request.port = static_cast<std::uint16_t>(std::stoul(port));
  return request;
}

}  // namespace

// srf app server … — 켜져 있는 App 이 붙어 가는 서버를 바꾼다
int app_server(const srf_engine::Args& args) {
  constexpr const char* kUsage = "srf app server add APP HOST:PORT PUBLIC_KEY [--name NAME] [--no-connect] | move APP HOST:PORT PUBLIC_KEY | remove|connect|disconnect|return APP NAME|HOST:PORT";
  const auto words = args.positional();
  const std::string what = words.empty() ? "" : words[0];
  const bool to_new = what == "add" || what == "move";
  if (!(to_new && words.size() == 4) && !((what == "remove" || what == "connect" || what == "disconnect" || what == "return") && words.size() == 3)) return usage(kUsage);
  auto request = server_request(words[2], to_new);
  if (to_new) {
    if (!words[3].empty()) (void)srf_engine::net::parse_public_key(words[3], "PUBLIC_KEY");  // 비밀키를 적었으면 보내기 전에 거절한다
    request.public_key = words[3];
  }
  if (what == "add") request.name = args.get("--name", ""), request.connect = !args.flag("--no-connect");
  return ask(args, words[1], what + "_server", request);
}

// srf app fallback APP SERVER|--hand-out [OTHER…] — 그 서버가 안 되면 대신 붙을 서버들. --hand-out: 그 App 이 자기에게 붙은 App 들에게 알려 주는 것
int app_fallback(const srf_engine::Args& args) {
  auto words = args.positional();
  const bool hand_out = args.flag("--hand-out");
  if (words.size() < (hand_out ? 1U : 2U)) return usage("srf app fallback APP SERVER|--hand-out [OTHER_SERVER]... [--silent SEC] [--slow-over SEC --slow-for SEC] [--next SEC] [--return SEC]");
  srf_engine::msgs::FallbackRequest request;
  if (!hand_out) request.server = words[1];
  request.servers.assign(words.begin() + (hand_out ? 1 : 2), words.end());
  request.silent = args.get("--silent", request.silent);
  request.slow_over = args.get("--slow-over", request.slow_over);
  request.slow_for = args.get("--slow-for", request.slow_for);
  request.next = args.get("--next", request.next);
  request.return_after = args.get("--return", request.return_after);
  return ask(args, words[0], "set_fallback", request);
}

// srf app relay APP on|off — 그 App 에 붙은 App 들 사이를 잇는가
int app_relay(const srf_engine::Args& args) {
  const auto words = args.positional();
  if (words.size() != 2 || (words[1] != "on" && words[1] != "off")) return usage("srf app relay APP on|off [--filter-app APP]... [--filter-server NAME|all]...");
  srf_engine::msgs::RelayRequest request;
  request.enabled = words[1] == "on";
  request.apps = args.values("--filter-app");
  request.servers = args.values("--filter-server");
  request.all_servers = std::erase(request.servers, "all") != 0;
  return ask(args, words[0], "set_relay", request);
}

}  // namespace srf::cli
