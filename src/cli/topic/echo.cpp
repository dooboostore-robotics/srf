#include "../common.hpp"

#include "srf_engine/util/yaml.hpp"
#include "srf_engine/net/message_origin.hpp"
#include "srf_engine/net/app_filter.hpp"
#include "srf_engine/net/rpc_writer.hpp"

namespace srf::cli {

namespace {

using srf_engine::Json;

constexpr std::size_t kTruncateLength = 128;  // ros2 topic echo 의 기본값

// 긴 배열은 앞 128개와 길이만
Json truncated(const Json& value) {
  if (value.is_array()) {
    Json out = Json::array();
    for (const auto& item : value.as_array()) {
      if (out.as_array().size() == kTruncateLength) {
        out.push("... (" + std::to_string(value.as_array().size()) + " total)");
        break;
      }
      out.push(truncated(item));
    }
    return out;
  }
  if (value.is_object()) {
    Json out = Json::object();
    for (const auto& [key, item] : value.as_object()) {
      out[key] = truncated(item);
    }
    return out;
  }
  return value;
}

}  // namespace

std::string echo_text(const srf_engine::net::TopicType& type, const void* message, std::string field, bool full_length) {
  if (field.empty() && type.name == "std_msgs/String") {
    field = "data";  // 문자열은 따옴표 없이 그대로 (JSON 을 싣는 토픽을 파이프로 바로 읽는다)
  }
  std::string json;
  type.to_json(json, message);
  const auto parsed = Json::parse(json);
  if (!parsed) {
    return json + "\n";  // to_json 이 틀린 JSON 을 냈다: 받은 그대로 보인다
  }
  const Json* value = &*parsed;
  std::stringstream path(field);
  for (std::string key; std::getline(path, key, '.');) {
    if (!value->contains(key)) {
      throw srf_engine::i18n::Error("srf.echo.has_no_field", std::string(type.name).c_str(), field.c_str());
    }
    value = &std::as_const(*value)[key];
  }
  if (value->is_string()) {
    return value->as_string() + "\n";
  }
  return srf_engine::yaml::dump(full_length ? *value : truncated(*value));
}

std::string origin_text(const srf_engine::net::MessageOrigin& origin) {
  const auto known = [](const std::string& text) { return text.empty() ? std::string("?") : text; };
  Json json = Json::object();
  json["app"] = srf_engine::net::app_tag(known(origin.name), origin.id);
  json["node"] = srf_engine::net::app_tag(known(origin.node), origin.node_id, 6);
  json["node_class"] = known(origin.node_class);
  return srf_engine::yaml::dump(json);
}

int topic_echo(const srf_engine::Args& args) {
  if (args.positional().empty()) {
    std::fprintf(stderr, "usage: srf topic echo TOPIC [--once] [--field a.b] [--full-length] [-i] [--app APP]... [--server HOST:PORT]\n");
    return 2;
  }
  const std::string robot = server_address(args);
  const std::string topic = args.positional()[0];
  const std::string field = args.get("--field");
  const bool full_length = args.flag("--full-length");
  const bool once = args.flag("--once");
  const bool with_info = args.flag("-i") || args.flag("--include-message-info");
  const srf_engine::net::AppFilter from(args.values("--app"));
  srf_engine::App app(nullptr, peer_options(args, "srf_topic"));
  if (!wait_connected(app.context(), robot)) {
    return 1;
  }
  const auto* codec = resolve(app.context(), topic);
  if (codec == nullptr) {
    return 1;
  }
  std::atomic<std::uint64_t> count{0};
  std::atomic<bool> failed{false};
  auto subscription = codec->subscribe(app.context().topics(), topic, [&](const void* message) {
    if (g_stop.load()) {
      return;  // --once 뒤에 더 온 것
    }
    const auto origin = srf_engine::net::message_origin();
    if (!from.matches(origin.id, origin.name, origin.node, origin.node_id)) return;
    const auto n = ++count;
    if (with_info) std::printf("%s---\n", origin_text(origin).c_str());
    if (codec->name == "rcl_interfaces/Log" && field.empty()) {
      const auto& log = *static_cast<const srf_engine::msgs::Log*>(message);
      std::printf("[%.3f] [%s] [%s]: %s  (%s:%u)\n", log.stamp,
                  std::string(srf_engine::log_level_name(static_cast<srf_engine::LogLevel>(log.level))).c_str(), log.name.c_str(),
                  log.msg.c_str(), std::filesystem::path(log.file).filename().string().c_str(), log.line);
    } else if (codec->to_json != nullptr) {
      try {
        std::printf("%s---\n", echo_text(*codec, message, field, full_length).c_str());
      } catch (const std::exception& error) {
        std::fprintf(stderr, "srf: %s\n", srf_engine::i18n::local_message(error).c_str());
        failed = true;
        g_stop = true;
      }
    } else {
      srf_engine::net::RpcWriter writer;
      codec->encode(writer, message);
      std::printf("#%llu %s (%zu bytes)\n", static_cast<unsigned long long>(n), std::string(codec->name).c_str(),
                  writer.data.size());
    }
    std::fflush(stdout);
    if (once) {
      g_stop = true;
    }
  }, srf_engine::QOS_KEEP_ALL, {});
  while (!g_stop.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  subscription->cancel();
  return failed.load() ? 1 : 0;
}

}  // namespace srf::cli
