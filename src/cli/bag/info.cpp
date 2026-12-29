#include <ctime>

#include "../common.hpp"
#include "summary.hpp"
#include "srf_engine/net/message_origin.hpp"

namespace srf::cli {

// ros2 bag info 처럼 파일 끝의 요약만 읽는다: 몇 GB 라도 바로 나온다. 내용까지 보는 것은 srf bag report
int bag_info(const srf_engine::Args& args) {
  if (args.positional().empty()) {
    std::fprintf(stderr, "usage: srf bag info [-v] FILE...\n");
    return 2;
  }
  const bool verbose = args.flag("-v") || args.flag("--verbose");
  struct Topic {
    std::string name, type;
    std::uint64_t count = 0;
    std::vector<std::pair<std::string, std::uint64_t>> origins;  // 앱 · 노드 · 클래스 → 개수
  };
  std::vector<Topic> topics;
  std::uint64_t start = 0, end = 0, messages = 0;
  double bytes = 0.0;
  std::vector<std::string> notes;
  Missing missing;
  for (const auto& path : args.positional()) {
    const auto summary = srf::bag::summary_of(path);
    bytes += static_cast<double>(std::filesystem::file_size(path));
    if (summary.messages > 0) start = messages == 0 ? summary.start : std::min(start, summary.start);
    end = std::max(end, summary.end);
    messages += summary.messages;
    missing.add(summary.metadata);
    if (!summary.complete) notes.push_back(std::filesystem::path(path).filename().string() + ": " + cut_text(summary.synced));
    for (const auto& channel : summary.channels) {
      auto topic = std::find_if(topics.begin(), topics.end(), [&](const Topic& t) { return t.name == channel.topic && t.type == channel.type; });
      if (topic == topics.end()) topic = topics.insert(topic, {channel.topic, channel.type, 0, {}});
      const auto count = summary.counts.at(channel.id);
      topic->count += count;
      const auto meta = [&](const char* name) { const auto it = channel.metadata.find(name); return it == channel.metadata.end() || it->second.empty() ? std::string("?") : it->second; };
      const std::string id = meta("srf.app_id");
      const std::string origin = (id == "?" ? meta("srf.app") : srf_engine::net::app_tag(meta("srf.app"), std::strtoull(id.c_str(), nullptr, 16))) + " · " + meta("srf.node") + " · " + meta("srf.node_class");
      const auto same = std::find_if(topic->origins.begin(), topic->origins.end(), [&](const auto& known) { return known.first == origin; });  // 나눈 파일의 같은 곳은 하나로
      if (same == topic->origins.end()) topic->origins.emplace_back(origin, count);
      else same->second += count;
    }
  }
  const double duration = static_cast<double>(end - start) * 1e-9;
  const std::time_t began = static_cast<std::time_t>(start / 1000000000ULL);
  char when[32];
  std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", std::localtime(&began));
  for (const auto& file : args.positional()) std::printf("file:      %s\n", file.c_str());
  std::printf("size:      %s\nstart:     %s\nduration:  %.2f s\nmessages:  %llu\n\n", human_bytes(bytes).c_str(), when, duration, static_cast<unsigned long long>(messages));
  std::printf("%-36s %-34s %9s %9s\n", "topic", "type", "count", "Hz");
  for (const auto& t : topics) {
    char hz[16] = "-";
    if (t.count > 1 && duration > 0.0) std::snprintf(hz, sizeof(hz), "%.1f", static_cast<double>(t.count) / duration);
    std::printf("%-36s %-34s %9llu %9s\n", t.name.c_str(), t.type.c_str(), static_cast<unsigned long long>(t.count), hz);
    if (verbose)
      for (const auto& [origin, count] : t.origins) std::printf("    %s  %llu\n", origin.c_str(), static_cast<unsigned long long>(count));
  }
  for (auto& line : missing.lines()) notes.push_back(std::move(line));
  for (const auto& note : notes) std::printf("\n%s\n", note.c_str());
  return 0;
}

}  // namespace srf::cli
