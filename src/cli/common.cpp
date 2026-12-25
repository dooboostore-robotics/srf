#include "common.hpp"

#include "srf_engine/app_config.hpp"
#include "srf_engine/net/keys.hpp"
#include "srf_engine/util/env.hpp"

#include <cctype>
#include <utility>

namespace srf::cli {

std::atomic<bool> g_stop{false};

std::string server_address(const srf_engine::Args& args) {
  const std::string robot = args.get("--server", srf_engine::env::get("SRF_SERVER", "127.0.0.1:9000"));
  if (robot != "auto") {
    return robot;
  }
  // --server auto: 같은 네트워크에서 알림을 보내는 SRF 앱이 하나면 거기에 붙는다. 한 번만 찾는다.
  static std::string discovered;
  if (!discovered.empty()) {
    return discovered;
  }
  const auto found = srf_engine::net::discover(2.0);
  if (found.size() == 1) {
    std::fputs(srf_engine::i18n::text("srf.common.found", found[0].name, found[0].host, static_cast<unsigned>(found[0].port)).c_str(), stderr);
    discovered = found[0].host + ":" + std::to_string(found[0].port);
    return discovered;
  }
  std::string message = found.empty() ? tr("srf.common.no_app_found_check_that")
                                      : tr("srf.common.found_more_than_one_app");
  for (const auto& peer : found) {
    message += "\n  " + peer.name + "  " + peer.host + ":" + std::to_string(peer.port);
  }
  throw std::runtime_error(message);
}

std::vector<std::string> split_commas(const std::string& text) {
  std::vector<std::string> items;
  std::stringstream stream(text);
  std::string item;
  while (std::getline(stream, item, ',')) {
    if (!item.empty()) {
      items.push_back(item);
    }
  }
  return items;
}

srf_engine::Context::Options peer_options(const srf_engine::Args& args, const std::string& name) {
  srf_engine::Context::Options options;
  options.name = name;
  options.network.name = name;
  const auto known = add_keys(args, options.network);
  const auto robot = server_address(args);
  options.network.servers.emplace_back(robot, server_public_key(args, known, robot));
  options.network.rpc_timeout_sec = args.get("--timeout", options.network.rpc_timeout_sec);
  return options;
}

std::vector<srf_engine::net::PeerServer> add_keys(const srf_engine::Args& args, srf_engine::net::PeerNetworkOptions& network, bool opens) {
  network.secret_key = srf_engine::net::secret_key_argument(args);
  for (const auto& entry : args.values("--app-public-key")) {
    const auto mark = entry.rfind('=', entry.find_last_not_of('='));  // regex 에도 = 이 들 수 있고, 공개키는 = 으로 끝난다
    if (mark == std::string::npos) throw std::invalid_argument(tr("srf.common.app_key_takes_app_public"));
    network.add_app(entry.substr(0, mark), entry.substr(mark + 1));
  }
  if (const auto key = args.value("--server-public-key")) (void)srf_engine::net::parse_public_key(*key, "--server-public-key");
  const auto path = args.value("--config");
  const auto config = path ? srf_engine::AppConfig::load(*path) : srf_engine::AppConfig();
  if (opens) {
    config.add_network(network, srf_engine::net::security_argument(args));
    network.trust_known_apps = true;  // --server 로 붙은 곳에도 낸다
    network.fallback.reset(), network.relay = {};  // 그 파일의 App 의 것이지 이 명령의 것이 아니다
    return std::exchange(network.servers, {});
  }
  config.add_tool_network(network, false, args.value("--server-public-key") ? std::optional<bool>(true) : std::nullopt);  // 붙기만 하는 명령: 준 열쇠가 있으면 보안 켬, 하나도 없으면 끔
  network.clients.clear();  // 그 파일의 App 이 받는 것이지 이 명령이 받는 것이 아니다
  network.fallback.reset(), network.relay = {};
  network.trust_known_apps = true;
  return std::exchange(network.servers, {});
}

std::string server_public_key(const srf_engine::Args& args, const std::vector<srf_engine::net::PeerServer>& known, const std::string& address) {
  if (const auto given = args.value("--server-public-key")) return *given;
  for (const auto& server : known)
    if (server.address == address) return server.public_key;
  return {};
}

bool wait_connected(srf_engine::Context& context, const std::string& robot, double seconds) {
  const auto deadline = Clock::now() + std::chrono::duration<double>(seconds);
  while (Clock::now() < deadline && !g_stop.load()) {
    if (!context.peer_network()->peer_endpoints().empty()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  std::fputs(srf_engine::i18n::text("srf.common.cannot_connect_to_check_that", robot).c_str(), stderr);
  return false;
}

std::map<std::string, std::string> remote_topics(srf_engine::Context& context) {
  context.peer_network()->request_remote_topics();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  return context.peer_network()->remote_topics();
}

const srf_engine::net::TopicType* resolve(srf_engine::Context& context, const std::string& topic) {
  for (int attempt = 0; attempt < 10 && !g_stop.load(); ++attempt) {
    const auto topics = remote_topics(context);
    if (topic.ends_with(srf_engine::SERVICE_EVENT_SUFFIX))  // 토픽 목록에는 없다: 서비스가 있으면 있다
      for (const auto& service : context.peer_network()->remote_services())
        if (topic == service + srf_engine::SERVICE_EVENT_SUFFIX) return srf_engine::net::find_topic_type(typeid(srf_engine::msgs::ServiceEvent));
    if (const auto found = topics.find(topic); found != topics.end()) {
      const auto* codec = srf_engine::net::find_topic_type(found->second);
      if (codec == nullptr) {
        std::fputs(srf_engine::i18n::text("srf.common.this_program_does_not_know", topic, found->second).c_str(), stderr);
      }
      return codec;
    }
  }
  std::fputs(srf_engine::i18n::text("srf.common.no_such_topic_see_srf", topic).c_str(), stderr);
  return nullptr;
}

std::vector<std::string> app_services(srf_engine::Context& context) {
  // 목록이 0.5 초 그대로면 다 퍼진 것으로 본다
  std::vector<std::string> names;
  const auto deadline = Clock::now() + std::chrono::seconds(3);
  auto stable_since = Clock::now();
  while (Clock::now() < deadline && !g_stop.load()) {
    std::vector<std::string> found;
    for (const auto& name : context.peer_network()->remote_services())
      if (name.rfind("srf/apps/", 0) == 0) found.push_back(name);
    if (found != names) {
      names = std::move(found);
      stable_since = Clock::now();
    } else if (!names.empty() && Clock::now() - stable_since > std::chrono::milliseconds(500)) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  return names;
}

std::string short_bytes(double bytes) {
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
                short_bytes(link["tx_rate"].as_double()).c_str(), short_bytes(link["rx_rate"].as_double()).c_str());
  return text;
}

std::string cut_text(bool synced) {
  return synced ? tr("srf.common.cut_off_while_recording_power")
                : tr("srf.common.cut_off_while_recording_power_2");
}
void refuse_recording(const std::string& output, const std::vector<std::string>& recordings) {
  for (const auto& recording : recordings) {
    std::error_code unknown;
    if (std::filesystem::equivalent(output, recording, unknown)) throw srf_engine::i18n::Error("srf.common.is_the_recording_itself_choose", output.c_str());
  }
  std::error_code unknown;
  std::string kind = std::filesystem::weakly_canonical(output, unknown).extension().string();  // 링크면 그 끝의 이름
  for (char& c : kind) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (kind == ".mcap" && std::filesystem::exists(output, unknown)) throw srf_engine::i18n::Error("srf.common.is_there_already_and_a", output.c_str());
}
std::string human_bytes(double bytes) {
  char text[32];
  if (bytes >= 1e9) {
    std::snprintf(text, sizeof(text), "%.1f GB", bytes / 1e9);
  } else if (bytes >= 1e6) {
    std::snprintf(text, sizeof(text), "%.1f MB", bytes / 1e6);
  } else if (bytes >= 1e3) {
    std::snprintf(text, sizeof(text), "%.1f KB", bytes / 1e3);
  } else {
    std::snprintf(text, sizeof(text), "%.0f B", bytes);
  }
  return text;
}

std::uint64_t parse_size(const std::string& text) {
  if (text.empty()) {
    return 0;
  }
  const char unit = static_cast<char>(std::toupper(static_cast<unsigned char>(text.back())));
  const double value = std::stod(text);
  const double scale = unit == 'K' ? 1e3 : unit == 'M' ? 1e6 : unit == 'G' ? 1e9 : 1.0;
  return static_cast<std::uint64_t>(value * scale);
}

double parse_duration(const std::string& text) {
  if (text.empty()) {
    return 0.0;
  }
  const char unit = text.back();
  const double value = std::stod(text);
  return unit == 'h' ? value * 3600.0 : unit == 'm' ? value * 60.0 : value;
}

}  // namespace srf::cli
