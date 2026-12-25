#include "../common.hpp"

namespace srf::cli {

int topic_list(const srf_engine::Args& args) {
  const std::string robot = server_address(args);
  srf_engine::App app(nullptr, peer_options(args, "srf_topic"));
  if (!wait_connected(app.context(), robot)) {
    return 1;
  }
  const auto topics = remote_topics(app.context());
  for (const auto& [topic, type] : topics) {
    std::printf("%-32s %s%s\n", topic.c_str(), type.c_str(), srf_engine::net::find_topic_type(type) ? "" : tr("srf.list.type_not_known_here"));
  }
  return 0;
}

}  // namespace srf::cli
