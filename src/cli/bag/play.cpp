#include "../common.hpp"
#include "srf/bag/player.hpp"

namespace srf::cli {

int bag_play(const srf_engine::Args& args) {
  if (args.positional().empty()) {
    std::fprintf(stderr, "usage: srf bag play FILE... [--server HOST:PORT] [--rate R] [--loop] [--topics a,b] [--remap old:=new,...]\n");
    return 2;
  }
  const std::string robot = server_address(args);
  srf::bag::PlayerOptions options;
  options.paths = args.positional();  // 나눠 녹화한 파일들은 한 시간축으로 이어서
  options.rate = std::stod(args.get("--rate", "1"));
  options.loop = args.flag("--loop");
  options.start_offset = std::stod(args.get("--start-offset", "0"));
  options.topics = split_commas(args.get("--topics"));  // --remap 을 줘도 파일의 이름으로 고른다
  for (const auto& rule : split_commas(args.get("--remap"))) {
    const auto at = rule.find(":=");
    if (at == std::string::npos || at == 0 || at + 2 == rule.size()) {
      std::fprintf(stderr, "srf: --remap 은 old:=new 꼴이어야 한다: '%s'\n", rule.c_str());
      return 2;
    }
    options.remap.emplace(rule.substr(0, at), rule.substr(at + 2));
  }
  std::atomic<bool> connected{false};
  options.start_when = [&] { return connected.load(); };
  auto player = std::make_unique<srf::bag::Player>(options);
  auto* player_ptr = player.get();
  srf_engine::App app(nullptr, peer_options(args, "srf_bag_play"), srf_engine::extensions(std::move(player)));
  if (!wait_connected(app.context(), robot)) {
    return 1;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(300));  // 상대의 구독 목록을 받을 시간
  connected = true;
  std::fprintf(stderr, "playing %zu file(s) → %s (rate %.2f%s)\n", options.paths.size(), robot.c_str(), options.rate,
               options.loop ? ", loop" : "");
  while (!g_stop.load() && !player_ptr->wait_finished(0.2)) {
    std::fprintf(stderr, "\r  played %llu   ", static_cast<unsigned long long>(player_ptr->played()));
  }
  std::fprintf(stderr, "\n");
  std::this_thread::sleep_for(std::chrono::milliseconds(200));  // 마지막 프레임이 나가도록
  app.shutdown();
  return 0;
}

}  // namespace srf::cli
