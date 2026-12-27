#include "../common.hpp"
#include "../terminal.hpp"
#include "srf/bag/recorder.hpp"

namespace srf::cli {

int bag_record(const srf_engine::Args& args) {
  const std::string path = args.get("-o", args.get("--output"));
  const bool all = args.flag("-a");
  if (path.empty() || (!all && args.positional().empty())) {
    std::fprintf(stderr, "usage: srf bag record [-a | TOPIC...] -o FILE [--server HOST:PORT] [--duration SEC] [--compress]\n"
                         "                      [--max-size 500M] [--max-duration 10m] [--app APP]...\n");
    return 2;
  }
  const std::string robot = server_address(args);
  const double duration = parse_duration(args.get("--duration", "0"));
  srf::bag::RecorderOptions recorder_options;
  recorder_options.path = path;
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
  // 로봇이 이 토픽들을 보내도록 구독한다 (콜백은 비어 있고, 녹화는 Recorder의 탭이 한다).
  const auto topics = args.positional();
  const std::set<std::string> wanted(topics.begin(), topics.end());
  std::map<std::string, std::shared_ptr<srf_engine::detail::SubscriptionBase>> subscriptions;
  StatusLine line({tr("srf.record.ctrl_c_stop")});
  const auto start = Clock::now();
  auto counted_at = start;
  std::uint64_t counted = 0;
  double per_second = 0.0;
  auto last_refresh = Clock::time_point{};
  while (!g_stop.load()) {
    if (Clock::now() - last_refresh > std::chrono::seconds(1)) {
      last_refresh = Clock::now();
      for (const auto& [topic, type] : remote_topics(app.context())) {
        if (subscriptions.count(topic) != 0 || (all ? !srf::bag::recorded_by_default(topic) : wanted.count(topic) == 0)) {
          continue;
        }
        const auto* codec = srf_engine::net::find_topic_type(type);
        if (codec == nullptr) {
          continue;  // 코덱이 없는 타입은 담을 수 없다 (info에 unsupported로 나온다)
        }
        subscriptions[topic] = codec->subscribe(app.context().topics(), topic, [](const void*) {}, srf_engine::QOS_KEEP_ALL);
      }
    }
    const auto stats = recorder_ptr->stats();
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    if (const double passed = std::chrono::duration<double>(Clock::now() - counted_at).count(); passed >= 1.0) {
      per_second = static_cast<double>(stats.recorded - counted) / passed;
      counted = stats.recorded;
      counted_at = Clock::now();
    }
    std::error_code ignored;
    const auto space = std::filesystem::space(std::filesystem::absolute(path).parent_path(), ignored);
    line.show("recording", {std::string("● ") + tr("srf.record.recording"), clock_text(elapsed) + (duration > 0.0 ? " / " + clock_text(duration) : ""), human_bytes(static_cast<double>(stats.bytes)),
                            text("srf.record.topics", subscriptions.size()), "| " + grouped(static_cast<unsigned long long>(per_second)) + " msg/s", text("srf.record.dropped", grouped(stats.dropped).c_str()),
                            ignored ? "" : text("srf.record.free", human_bytes(static_cast<double>(space.available)).c_str())});
    if (duration > 0.0 && elapsed >= duration) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  app.shutdown();
  return 0;
}

}  // namespace srf::cli
