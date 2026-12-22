#include "common.hpp"

#include "srf_engine/util/env.hpp"

#include <cctype>

namespace srf::cli {

std::atomic<bool> g_stop{false};

std::string robot_address(const srf_engine::Args& args) {
  const std::string robot = args.get("--robot", srf_engine::env::get("SRF_ROBOT", "127.0.0.1:9000"));
  if (robot != "auto") {
    return robot;
  }
  // --robot auto: 같은 네트워크에서 알림을 보내는 SRF 앱이 하나면 거기에 붙는다. 한 번만 찾는다.
  static std::string discovered;
  if (!discovered.empty()) {
    return discovered;
  }
  const auto found = srf_engine::net::discover(2.0);
  if (found.size() == 1) {
    std::fprintf(stderr, "srf: 찾음 %s (%s:%u)\n", found[0].name.c_str(), found[0].host.c_str(),
                 static_cast<unsigned>(found[0].port));
    discovered = found[0].host + ":" + std::to_string(found[0].port);
    return discovered;
  }
  std::string message = found.empty() ? "알림을 보내는 SRF 앱을 찾지 못했다 (같은 네트워크인지, 로봇 앱이 --port로 대기 중인지 확인)"
                                      : "여러 대를 찾았다 — --robot HOST:PORT로 고르라:";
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

std::vector<std::string> split_apps(const std::string& text) {
  std::vector<std::string> items;
  for (std::size_t at = 0; at < text.size();) {
    std::size_t end = std::min(text.find(',', at), text.size());
    if (text[at] == '/') {  // regex 는 바로 뒤가 쉼표나 끝인 / 에서 닫힌다. 없으면 / 로 시작하는 이름이다
      for (auto close = text.find('/', at + 1); close != std::string::npos; close = text.find('/', close + 1)) {
        if (close + 1 < text.size() && text[close + 1] != ',') continue;
        end = close + 1;
        break;
      }
    }
    if (end > at) items.push_back(text.substr(at, end - at));
    at = end + 1;
  }
  return items;
}

srf_engine::Context::Options peer_options(const srf_engine::Args& args, const std::string& name) {
  srf_engine::Context::Options options;
  options.name = name;
  options.network.name = name;
  options.network.servers.emplace_back(robot_address(args), srf_engine::net::token_argument(args));
  options.network.rpc_timeout_sec = args.get("--timeout", options.network.rpc_timeout_sec);
  add_app_tokens(args, options.network);
  return options;
}

void add_app_tokens(const srf_engine::Args& args, srf_engine::net::PeerNetworkOptions& network) {
  for (const auto& entry : split_commas(args.get("--app-token-file", std::string()))) {
    const auto mark = entry.find('=');
    if (mark == std::string::npos) throw std::invalid_argument("--app-token-file 은 App=파일 로 준다 (쉼표로 여럿): --app-token-file pak=secrets/pak.token");
    network.add_app(entry.substr(0, mark), srf_engine::net::read_token_file(entry.substr(mark + 1)));
  }
}

bool wait_connected(srf_engine::Context& context, const std::string& robot, double seconds) {
  const auto deadline = Clock::now() + std::chrono::duration<double>(seconds);
  while (Clock::now() < deadline && !g_stop.load()) {
    if (!context.peer_network()->peer_endpoints().empty()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  std::fprintf(stderr, "srf: 로봇 %s에 연결하지 못했다 (로봇 앱이 --port로 대기 중인지, 토큰이 있는 로봇이면 --token-file 을 확인)\n", robot.c_str());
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
    if (const auto found = topics.find(topic); found != topics.end()) {
      const auto* codec = srf_engine::net::find_topic_type(found->second);
      if (codec == nullptr) {
        std::fprintf(stderr, "srf: '%s'(%s)는 원격으로 받을 수 없는 타입이다\n", topic.c_str(), found->second.c_str());
      }
      return codec;
    }
  }
  std::fprintf(stderr, "srf: 로봇에 '%s' 토픽이 없다 (srf topic list로 확인)\n", topic.c_str());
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
