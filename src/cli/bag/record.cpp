#include "../common.hpp"
#include "../terminal.hpp"
#include "srf/bag/recorder.hpp"

namespace srf::cli {

int bag_record(const srf_engine::Args& args) {
  const std::string path = args.get("-o", args.get("--output"));
  const bool all = args.flag("-a");
  if (path.empty() || (!all && args.positional().empty())) {
    std::fprintf(stderr, "usage: srf bag record [-a | TOPIC...] -o FILE [--server HOST:PORT] [--duration SEC] [--compress] [--app APP]...\n"
                         "                      [--max-size 500M] [--max-duration 10m]\n");
    return 2;
  }
  const std::string robot = server_address(args);
  const double duration = parse_duration(args.get("--duration", "0"));
  srf::bag::RecorderOptions recorder_options;
  recorder_options.path = path;
  recorder_options.from = srf_engine::net::AppFilter(args.values("--app"));  // 이 App 들이 낸 것만 (화면의 App 고르개와 같은 뜻)
  recorder_options.compress = args.flag("--compress");
  recorder_options.max_bytes = parse_size(args.get("--max-size"));
  recorder_options.max_duration = parse_duration(args.get("--max-duration"));
  recorder_options.from = srf_engine::net::AppFilter(args.values("--app"));
  recorder_options.topics = all ? std::vector<std::string>{} : args.positional();
  auto recorder = std::make_unique<srf::bag::Recorder>(recorder_options);
  auto* recorder_ptr = recorder.get();
  srf_engine::App app(nullptr, peer_options(args, "srf_bag_record"), srf_engine::extensions(std::move(recorder)));
  if (!wait_connected(app.context(), robot)) {
    app.shutdown();
    for (const auto& file : recorder_ptr->files()) std::filesystem::remove(file);  // 방금 만든, 이 명령의 로그뿐인 파일: 남으면 같은 이름으로 다시 못 한다
    return 1;
  }
  std::size_t topics = 0;
  StatusLine line({tr("srf.record.ctrl_c_stop")});
  const auto start = Clock::now();
  auto counted_at = start;
  std::uint64_t counted = 0;
  double per_second = 0.0;
  auto shown = Clock::time_point{};
  while (!g_stop.load()) {
    topics = recorder_ptr->follow();
    if (Clock::now() - shown < std::chrono::milliseconds(200)) {
      std::this_thread::sleep_for(srf::bag::Recorder::kFollowEvery);
      continue;
    }
    shown = Clock::now();
    const auto stats = recorder_ptr->stats();
    if (!stats.error.empty()) break;  // 죽은 녹화를 "Recording" 으로 두지 않는다
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    if (const double passed = std::chrono::duration<double>(Clock::now() - counted_at).count(); passed >= 1.0) {
      per_second = static_cast<double>(stats.recorded - counted) / passed;
      counted = stats.recorded;
      counted_at = Clock::now();
    }
    std::error_code ignored;
    const auto space = std::filesystem::space(std::filesystem::absolute(path).parent_path(), ignored);
    line.show("recording", {std::string("● ") + tr("srf.record.recording"), clock_text(elapsed) + (duration > 0.0 ? " / " + clock_text(duration) : ""), human_bytes(static_cast<double>(stats.bytes)),
                            text("srf.record.topics", topics), "| " + grouped(static_cast<unsigned long long>(per_second)) + " msg/s", text("srf.record.dropped", grouped(stats.dropped).c_str()), stats.behind > 1.0 ? text("srf.record.s_behind", stats.behind) : "",
                            ignored ? "" : text("srf.record.free", human_bytes(static_cast<double>(space.available)).c_str())});
    if (duration > 0.0 && elapsed >= duration) {
      break;
    }
  }
  app.shutdown();
  if (const auto error = recorder_ptr->stats().error; !error.empty()) {
    std::fprintf(stderr, "%s\n", text("srf.bag_node.the_end_of_is_missing", path.c_str(), error.c_str()).c_str());
    return 1;
  }
  return 0;
}

}  // namespace srf::cli
