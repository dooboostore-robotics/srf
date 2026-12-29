#include "../common.hpp"
#include "../terminal.hpp"
#include "srf/bag/player.hpp"
#include "srf_engine/util/i18n/text.hpp"
#include "srf_engine/util/i18n/error.hpp"

namespace srf::cli {

namespace {

constexpr const char* kPlayUsage =
    "usage: srf bag play [PREFIX/=]FILE... [--server HOST:PORT] [--port PORT [--host ADDRESS] [--security on|off]]\n"
    "                    [--rate R] [--loop] [--delay SEC] [--start-paused] [--start-offset SEC] [--playback-duration SEC]\n"
    "                    [--topics a,b] [--remap old:=new,...] [--app APP]...\n";

std::string joined(const std::vector<std::string>& items) {
  std::string out;
  for (const auto& item : items) out += (out.empty() ? "" : ", ") + item;
  return out;
}

void print_start(const srf::bag::Player& player, const srf::bag::PlayerOptions& options) {
  const auto status = player.status();
  std::vector<std::string> files;
  for (const auto& path : options.paths) files.push_back((options.prefixes.count(path) != 0 ? options.prefixes.at(path) + "=" : "") + std::filesystem::path(path).filename().string());
  std::fputs(srf_engine::i18n::text("srf.play.topics", joined(files).c_str(), clock_text(status.end - status.start).c_str(), player.topics().size()).c_str(), stderr);
  std::vector<std::string> skipped, commands;
  std::set<std::string> names;
  for (const auto& topic : player.topics()) {
    names.insert(topic.recorded);
    if (!topic.playable) skipped.push_back(topic.name + " (" + topic.type + ")");
    else if (srf::bag::is_command(topic.name, topic.type) || srf::bag::is_command(topic.recorded, topic.type)) commands.push_back(topic.name);
  }
  std::vector<std::string> missing;
  for (const auto& topic : options.topics) if (names.count(topic) == 0) missing.push_back(topic);
  if (!missing.empty()) std::fputs(srf_engine::i18n::text("srf.play.not_in_the_recording", joined(missing).c_str()).c_str(), stderr);
  if (!skipped.empty()) std::fputs(srf_engine::i18n::text("srf.play.not_played_this_program_does", joined(skipped).c_str()).c_str(), stderr);
  if (!commands.empty()) std::fputs(srf_engine::i18n::text("srf.play.warning_commands_are_played_too", joined(commands).c_str()).c_str(), stderr);
}

// 로봇이 지금 내고 있는 scan · odom · tf · imu 를 재생하면
std::string mixing_text(srf_engine::Context& context, const srf::bag::Player& player, const srf_engine::net::AppFilter& to) {
  const auto live = remote_topics(context);
  std::string topics;
  for (const auto& topic : player.topics())
    if (topic.playable && srf::bag::is_slam_input(topic.type) && topic.name != "tf_static" && live.count(topic.name) != 0) topics += (topics.empty() ? "" : " · ") + topic.name;
  if (topics.empty()) return {};
  std::set<std::string> apps;
  for (const auto& peer : context.peer_network()->peers()) if (to.matches(peer.id, peer.name)) apps.insert(peer.name);
  if (apps.empty()) return {};
  return text("srf.play.the_map_and_position_of", joined({apps.begin(), apps.end()}).c_str(), topics.c_str());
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
    if (prefixed && !options.prefixes.emplace(options.paths.back(), file.substr(0, at + 1)).second) throw srf_engine::i18n::Error("srf.play.the_same_file_is_given", options.paths.back().c_str());
  }
  options.rate = args.get("--rate", 1.0);
  options.loop = args.flag("--loop");
  options.delay = args.get("--delay", 0.0);
  options.start_offset = args.get("--start-offset", 0.0);
  if (args.value("--playback-duration")) options.playback_duration = args.get("--playback-duration", 0.0);
  options.start_paused = args.flag("--start-paused");
  options.quiet = true;  // 상태 줄이 말한다
  options.to = srf_engine::net::AppFilter(args.values("--app"));  // 이 App 들에게만 (화면의 App 고르개와 같은 뜻)
  options.topics = split_commas(args.get("--topics"));  // --remap 을 줘도 파일의 이름으로 고른다
  for (const auto& rule : split_commas(args.get("--remap"))) {
    const auto at = rule.find(":=");
    if (at == std::string::npos || at == 0 || at + 2 == rule.size()) {
      std::fputs(srf_engine::i18n::text("srf.play.remap_takes_old_new_got", rule).c_str(), stderr);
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
    if (port < 1 || port > 65535) throw srf_engine::i18n::Error("srf.play.port_takes_1_to_65535", port);
    network.port = static_cast<std::uint16_t>(port);
    network.host = args.get("--host", "0.0.0.0");
  }
  const auto known = add_keys(args, network, opens);
  if (!server.empty()) network.servers.emplace_back(server, server_public_key(args, known, server));

  std::atomic<bool> connected{false};
  options.start_when = [&] { return connected.load(); };
  auto owned = std::make_unique<srf::bag::Player>(options);
  auto& player = *owned;
  srf_engine::App app(nullptr, context_options, srf_engine::extensions(std::move(owned)));
  print_start(player, options);
  if (!server.empty()) {
    if (!wait_connected(app.context(), server)) return 1;
    std::fputs(srf_engine::i18n::text("srf.play.connected_to", server).c_str(), stderr);
  }
  if (opens) std::fputs(srf_engine::i18n::text("srf.play.listening_on", network.host.c_str(), static_cast<unsigned>(app.context().peer_network()->port()), network.security_on() ? "" : tr("srf.play.security_off_any_app_can")).c_str(), stderr);

  const bool closed = opens && server.empty() && network.security_on() && network.clients.empty();
  const std::string waiting_for = closed ? tr("srf.play.nobody_can_connect_add_the")
                                  : opens ? text("srf.play.listening_on_port_starts_when", static_cast<unsigned>(app.context().peer_network()->port())) : text("srf.play.for_the_topic_list_of", server.c_str());
  if (closed) std::fprintf(stderr, "%s\n", waiting_for.c_str());  // 좁은 창의 상태 줄에서는 잘린다
  Keys keys;
  StatusLine line(keys.active() ? std::vector<std::string>{tr("srf.play.space_pause"), tr("srf.play.one_message"), tr("srf.play.shift_5_s"), tr("srf.play.rate"), tr("srf.play.ctrl_c_quit")} : std::vector<std::string>{tr("srf.play.ctrl_c_quit")});
  std::optional<Clock::time_point> first_peer;
  auto counted_at = Clock::now();
  std::uint64_t counted = 0;
  double per_second = 0.0;
  const auto show = [&] {
    const auto status = player.status();
    std::set<std::string> apps;
    for (const auto& peer : app.context().peer_network()->peers()) if (options.to.matches(peer.id, peer.name)) apps.insert(peer.name);
    if (const double passed = std::chrono::duration<double>(Clock::now() - counted_at).count(); passed >= 1.0) {
      per_second = static_cast<double>(status.played - counted) / passed;
      counted = status.played;
      counted_at = Clock::now();
    }
    using srf::bag::PlayerState;
    const std::string who = apps.empty() ? "" : text(apps.size() == 1 ? "srf.play.app" : "srf.play.apps", apps.size(), joined({apps.begin(), apps.end()}).c_str());
    if (status.state == PlayerState::Waiting) {
      const bool delayed = status.delay_left > 0.0;
      return line.show(delayed ? "delay" : "waiting", {std::string("… ") + tr("srf.play.waiting"), delayed ? text("srf.play.starts_in", clock_text(status.delay_left + 0.9).c_str()) : waiting_for, who});
    }
    const std::string name = status.state == PlayerState::Paused ? std::string("⏸ ") + tr("srf.play.paused") : status.state == PlayerState::Finished ? std::string("■ ") + tr("srf.play.finished") : std::string("▶ ") + tr("srf.play.playing");
    const double length = status.end - status.start, at = status.time - status.start, part = length > 0.0 ? at / length : 1.0;
    char rate[24];
    std::snprintf(rate, sizeof(rate), "%.1fx", status.rate);
    line.show(name, {name, clock_text(at) + " / " + clock_text(length), bar_text(part) + " " + std::to_string(static_cast<int>(part * 100.0)) + "%", rate,
                     status.loop ? text("srf.play.loop", static_cast<unsigned long long>(status.loops + 1)) : "", who, "| " + grouped(static_cast<unsigned long long>(per_second)) + " msg/s"});
  };
  while (!g_stop.load() && !player.wait_finished(0.05)) {
    if (!first_peer && !app.context().peer_network()->peers().empty()) first_peer = Clock::now();
    if (!connected && first_peer && Clock::now() - *first_peer > std::chrono::milliseconds(300)) {  // 상대의 구독 목록을 받을 시간
      // shortcut: 처음 붙은 App 만 본다. 재생이 시작된 뒤에는 이 재생이 낸 토픽도 이웃의 목록에 있어 로봇의 것과 가를 수 없다
      if (const auto mixing = mixing_text(app.context(), player, options.to); !mixing.empty()) line.say(mixing);
      connected = true;
    }
    for (auto key = keys.read(); key != Keys::None; key = keys.read()) {
      if (key == Keys::Space) player.toggle_paused();
      if (key == Keys::Left || key == Keys::Right) {  // 재생 중이면 먼저 멈춘다
        if (!player.is_paused()) player.pause();
        else if (key == Keys::Right) player.play_next();
        else player.play_previous();
      }
      if (key == Keys::ShiftLeft || key == Keys::ShiftRight) {
        const auto now = player.status();
        player.seek(std::clamp(now.time + (key == Keys::ShiftRight ? 5.0 : -5.0), now.start, now.end));
      }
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
