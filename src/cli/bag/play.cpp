#include "../common.hpp"
#include "../terminal.hpp"
#include "srf/bag/player.hpp"

namespace srf::cli {

namespace {

constexpr const char* kPlayUsage =
    "usage: srf bag play [PREFIX/=]FILE... [--server HOST:PORT] [--port PORT [--host ADDRESS] [--security on|off]]\n"
    "                    [--rate R] [--loop] [--delay SEC] [--start-paused] [--start-offset SEC] [--playback-duration SEC]\n"
    "                    [--topics a,b] [--remap old:=new,...]\n";

std::string joined(const std::vector<std::string>& items) {
  std::string out;
  for (const auto& item : items) out += (out.empty() ? "" : ", ") + item;
  return out;
}

void print_start(const srf::bag::Player& player, const srf::bag::PlayerOptions& options) {
  const auto status = player.status();
  std::vector<std::string> files;
  for (const auto& path : options.paths) files.push_back((options.prefixes.count(path) != 0 ? options.prefixes.at(path) + "=" : "") + std::filesystem::path(path).filename().string());
  std::fprintf(stderr, tr("%s: %s, topics: %zu\n"), joined(files).c_str(), clock_text(status.end - status.start).c_str(), player.topics().size());
  std::vector<std::string> skipped, commands;
  std::set<std::string> names;
  for (const auto& topic : player.topics()) {
    names.insert(topic.recorded);
    if (!topic.playable) skipped.push_back(topic.name + " (" + topic.type + ")");
    else if (srf::bag::is_command(topic.name, topic.type) || srf::bag::is_command(topic.recorded, topic.type)) commands.push_back(topic.name);
  }
  std::vector<std::string> missing;
  for (const auto& topic : options.topics) if (names.count(topic) == 0) missing.push_back(topic);
  if (!missing.empty()) std::fprintf(stderr, tr("Not in the recording: %s\n"), joined(missing).c_str());
  if (!skipped.empty()) std::fprintf(stderr, tr("Not played, this program does not know the type: %s\n"), joined(skipped).c_str());
  if (!commands.empty()) std::fprintf(stderr, tr("Warning: commands are played too: %s. A real robot that gets them moves. Choose topics with --topics.\n"), joined(commands).c_str());
}

}  // namespace

int bag_play(const srf_engine::Args& args) {
  if (args.positional().empty()) {
    std::fputs(kPlayUsage, stderr);
    return 2;
  }
  srf::bag::PlayerOptions options;
  for (const auto& file : args.positional()) {  // 나눠 녹화한 파일들은 한 시간축으로 이어서, real/=a.mcap sim/=b.mcap 은 나란히
    const auto at = file.find("/=");
    const bool prefixed = at != std::string::npos && !std::filesystem::exists(file);
    options.paths.push_back(prefixed ? file.substr(at + 2) : file);
    if (prefixed && !options.prefixes.emplace(options.paths.back(), file.substr(0, at + 1)).second) throw srf_engine::i18n::Error("The same file is given twice: %s", options.paths.back().c_str());
  }
  options.rate = args.get("--rate", 1.0);
  options.loop = args.flag("--loop");
  options.delay = args.get("--delay", 0.0);
  options.start_offset = args.get("--start-offset", 0.0);
  if (args.value("--playback-duration")) options.playback_duration = args.get("--playback-duration", 0.0);
  options.start_paused = args.flag("--start-paused");
  options.quiet = true;  // 상태 줄이 말한다
  options.topics = split_commas(args.get("--topics"));  // --remap 을 줘도 파일의 이름으로 고른다
  for (const auto& rule : split_commas(args.get("--remap"))) {
    const auto at = rule.find(":=");
    if (at == std::string::npos || at == 0 || at + 2 == rule.size()) {
      std::fprintf(stderr, tr("--remap takes old:=new, got %s\n"), rule.c_str());
      return 2;
    }
    options.remap.emplace(rule.substr(0, at), rule.substr(at + 2));
  }

  // --port: 자기가 문을 연다. --server 를 따로 주지 않으면 아무 데도 붙지 않는다 (SRF_SERVER 도 보지 않는다: 모르는 새 로봇에 재생하지 않게)
  const bool opens = args.value("--port").has_value();
  const std::string server = !opens || args.value("--server") ? server_address(args) : std::string();
  srf_engine::Context::Options context_options;
  context_options.name = context_options.network.name = "srf_bag_play";
  auto& network = context_options.network;
  if (opens) {
    const int port = args.get("--port", 0);
    if (port < 1 || port > 65535) throw srf_engine::i18n::Error("--port takes 1 to 65535, got %d", port);
    network.port = static_cast<std::uint16_t>(port);
    network.host = args.get("--host", "0.0.0.0");
  }
  const auto known = add_keys(args, network, opens);
  if (!server.empty()) network.servers.emplace_back(server, server_key(args, known, server));

  std::atomic<bool> connected{false};
  options.start_when = [&] { return connected.load(); };
  auto owned = std::make_unique<srf::bag::Player>(options);
  auto& player = *owned;
  srf_engine::App app(nullptr, context_options, srf_engine::extensions(std::move(owned)));
  print_start(player, options);
  if (!server.empty()) {
    if (!wait_connected(app.context(), server)) return 1;
    std::fprintf(stderr, tr("Connected to %s\n"), server.c_str());
  }
  if (opens) std::fprintf(stderr, tr("Listening on %s:%u%s\n"), network.host.c_str(), static_cast<unsigned>(app.context().peer_network()->port()), network.security ? "" : tr(", security off: any app can connect"));

  const bool closed = opens && server.empty() && network.security && network.clients.empty();
  const std::string waiting_for = closed ? tr("nobody can connect: add the app to network.clients or use --security off")
                                  : opens ? text("listening on port %u, starts when an app connects", static_cast<unsigned>(app.context().peer_network()->port())) : text("for the topic list of %s", server.c_str());
  if (closed) std::fprintf(stderr, "%s\n", waiting_for.c_str());  // 좁은 창의 상태 줄에서는 잘린다
  Keys keys;
  StatusLine line(keys.active() ? std::vector<std::string>{tr("Space pause"), tr("→ next"), tr("↑↓ rate"), tr("Ctrl+C quit")} : std::vector<std::string>{tr("Ctrl+C quit")});
  std::optional<Clock::time_point> first_peer;
  auto counted_at = Clock::now();
  std::uint64_t counted = 0;
  double per_second = 0.0;
  const auto show = [&] {
    const auto status = player.status();
    std::set<std::string> apps;
    for (const auto& peer : app.context().peer_network()->peers()) apps.insert(peer.name);
    if (const double passed = std::chrono::duration<double>(Clock::now() - counted_at).count(); passed >= 1.0) {
      per_second = static_cast<double>(status.played - counted) / passed;
      counted = status.played;
      counted_at = Clock::now();
    }
    using srf::bag::PlayerState;
    const std::string who = apps.empty() ? "" : text(apps.size() == 1 ? "| %zu app: %s" : "| %zu apps: %s", apps.size(), joined({apps.begin(), apps.end()}).c_str());
    if (status.state == PlayerState::Waiting) {
      const bool delayed = status.delay_left > 0.0;
      return line.show(delayed ? "delay" : "waiting", {std::string("… ") + tr("Waiting"), delayed ? text("starts in %s", clock_text(status.delay_left + 0.9).c_str()) : waiting_for, who});
    }
    const std::string name = status.state == PlayerState::Paused ? std::string("⏸ ") + tr("Paused") : status.state == PlayerState::Finished ? std::string("■ ") + tr("Finished") : std::string("▶ ") + tr("Playing");
    const double length = status.end - status.start, at = status.time - status.start, part = length > 0.0 ? at / length : 1.0;
    char rate[24];
    std::snprintf(rate, sizeof(rate), "%.1fx", status.rate);
    line.show(name, {name, clock_text(at) + " / " + clock_text(length), bar_text(part) + " " + std::to_string(static_cast<int>(part * 100.0)) + "%", rate,
                     status.loop ? text("loop %llu", static_cast<unsigned long long>(status.loops + 1)) : "", who, "| " + grouped(static_cast<unsigned long long>(per_second)) + " msg/s"});
  };
  while (!g_stop.load() && !player.wait_finished(0.05)) {
    if (!first_peer && !app.context().peer_network()->peers().empty()) first_peer = Clock::now();
    if (first_peer && Clock::now() - *first_peer > std::chrono::milliseconds(300)) connected = true;  // 상대의 구독 목록을 받을 시간
    for (auto key = keys.read(); key != Keys::None; key = keys.read()) {
      if (key == Keys::Space) player.toggle_paused();
      if (key == Keys::Right) player.play_next();
      if (key == Keys::Up) player.set_rate(player.get_rate() + 0.1);  // rosbag2_player 와 같은 폭
      if (key == Keys::Down) player.set_rate(std::max(0.1, player.get_rate() - 0.1));
    }
    show();
  }
  show();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));  // 마지막 프레임이 나가도록
  app.shutdown();
  return 0;
}

}  // namespace srf::cli
