#include "../common.hpp"

namespace srf::cli {

int topic_echo(const srf_engine::Args& args) {
  if (args.positional().empty()) {
    std::fprintf(stderr, "usage: srf topic echo TOPIC [--robot HOST:PORT]\n");
    return 2;
  }
  const std::string robot = robot_address(args);
  const std::string topic = args.positional()[0];
  srf_engine::App app(nullptr, peer_options(args, "srf_topic"));
  if (!wait_connected(app.context(), robot)) {
    return 1;
  }
  const auto* codec = resolve(app.context(), topic);
  if (codec == nullptr) {
    return 1;
  }
  std::atomic<std::uint64_t> count{0};
  auto subscription = codec->subscribe(app.context().topics(), topic, [&](const void* message) {
    const auto n = ++count;
    if (codec->name == "rcl_interfaces/Log") {
      const auto& log = *static_cast<const srf_engine::msgs::Log*>(message);
      std::printf("[%.3f] [%s] [%s]: %s  (%s:%u)\n", log.stamp,
                  std::string(srf_engine::log_level_name(static_cast<srf_engine::LogLevel>(log.level))).c_str(), log.name.c_str(),
                  log.msg.c_str(), std::filesystem::path(log.file).filename().string().c_str(), log.line);
    } else if (codec->name == "std_msgs/String") {
      std::printf("%s\n", static_cast<const srf_engine::msgs::String*>(message)->data.c_str());
    } else {
      srf_engine::net::RpcWriter writer;
      codec->encode(writer, message);
      std::printf("#%llu %s (%zu bytes)\n", static_cast<unsigned long long>(n), std::string(codec->name).c_str(),
                  writer.data.size());
    }
    std::fflush(stdout);
  }, srf_engine::QOS_KEEP_ALL);
  while (!g_stop.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  subscription->cancel();
  return 0;
}

}  // namespace srf::cli
