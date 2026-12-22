#include "param.hpp"

#include <cctype>
#include <variant>

#include "../common.hpp"
#include "srf_engine/parameter_rpc.hpp"
#include "srf_engine/util/yaml.hpp"

namespace srf::cli {

namespace {
namespace rcl = srf_engine::msgs::rcl_interfaces;
using srf_engine::Json;
using srf_engine::ParamValue;

template <class T>
std::string text_of(const T& value) {
  if constexpr (std::is_same_v<T, bool>) {
    return value ? "True" : "False";
  } else if constexpr (std::is_same_v<T, std::string>) {
    return value;
  } else if constexpr (std::is_arithmetic_v<T>) {
    return Json(value).dump();
  } else {
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
      const typename T::value_type item = value[i];
      out += (i > 0 ? ", " : "") + (std::is_same_v<typename T::value_type, std::string> ? "'" + text_of(item) + "'" : text_of(item));
    }
    return "[" + out + "]";
  }
}

template <class T>
T item_of(const Json& value) {
  if constexpr (std::is_same_v<T, bool>) {
    if (value.is_bool()) return value.as_bool();
  } else if constexpr (std::is_same_v<T, std::string>) {
    if (value.is_string()) return value.as_string();
  } else if constexpr (std::is_same_v<T, std::int64_t>) {
    if (value.is_number() && value.as_double() == static_cast<double>(value.as_int())) return value.as_int();
  } else {
    if (value.is_number()) return value.as_double();
  }
  throw std::invalid_argument("");
}

// 이 노드의 파라미터 서비스를 부른다. 막 붙어 아직 서비스 목록이 안 왔을 수 있어 잠깐 다시 해 본다
template <class Request, class Response>
Response ask(srf_engine::Context& context, const std::string& node, const char* service, const Request& request, const srf_engine::net::AppFilter& app) {
  const auto deadline = Clock::now() + std::chrono::seconds(2);
  while (true) {
    try {
      return context.services().call<Request, Response>(node + "/" + service, request, app);
    } catch (const srf_engine::ServiceNotFoundError&) {
      if (g_stop.load() || Clock::now() > deadline) throw std::runtime_error("Node not found: " + node);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
}

ParamValue current(srf_engine::Context& context, const std::string& node, const std::string& name, const srf_engine::net::AppFilter& app) {
  const auto got = ask<rcl::GetParametersRequest, rcl::GetParametersResponse>(context, node, "get_parameters", {{name}}, app);
  if (got.values.size() != 1 || got.values[0].type == static_cast<std::uint8_t>(rcl::ParameterType::NotSet)) throw std::runtime_error("Parameter not set: " + name);
  return srf_engine::param_value_from_message(got.values[0]);
}
}  // namespace

std::string param_text(const std::string& name, const ParamValue& value) {
  std::string upper = name;
  for (auto& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  static constexpr const char* kinds[] = {"Boolean value is: ", "Integer value is: ", "Double value is: ", "String value is: ", "Boolean values are: ", "Integer values are: ", "Double values are: ", "String values are: "};
  static_assert(std::variant_size_v<ParamValue> == std::size(kinds));
  std::string text = std::visit([](const auto& item) { return text_of(item); }, value);
  const bool holds_text = std::holds_alternative<std::string>(value) || std::holds_alternative<std::vector<std::string>>(value);
  for (const char* word : {"TOKEN", "KEY", "PASSWORD", "SECRET"})
    if (holds_text && upper.find(word) != std::string::npos) text = "<hidden>";
  return kinds[value.index()] + text;
}

ParamValue param_value(const std::string& text, const ParamValue& like) {
  Json parsed;
  if (std::holds_alternative<std::string>(like)) return text;  // 글은 그대로: "[]" · "1.0" 도 글이다
  try {
    parsed = srf_engine::yaml::parse(text);
    return std::visit([&](const auto& item) -> ParamValue {
      using T = std::decay_t<decltype(item)>;
      if constexpr (std::is_same_v<T, bool> || std::is_arithmetic_v<T> || std::is_same_v<T, std::string>) {
        return item_of<T>(parsed);
      } else {
        if (!parsed.is_array()) throw std::invalid_argument("");
        T out;
        for (const auto& one : parsed.as_array()) out.push_back(item_of<typename T::value_type>(one));
        return out;
      }
    }, like);
  } catch (const std::exception&) {
    const std::string now = param_text("", like);
    throw std::invalid_argument("'" + text + "' 는 이 파라미터의 종류가 아니다 (지금: " + now + ")");
  }
}

// srf param list [NODE] · get NODE NAME · set NODE NAME VALUE — ros2 param 과 같은 말투
int param(const srf_engine::Args& args, const std::string& command) {
  const auto words = args.positional();
  const std::size_t least = command == "list" ? 0 : command == "get" ? 2 : 3;
  if (words.size() < least || words.size() > std::max<std::size_t>(least, 1)) {
    std::fprintf(stderr, "usage: srf param list [NODE] | get NODE NAME | set NODE NAME VALUE   [--app APP] [--robot HOST:PORT]\n");
    return 2;
  }
  const std::string which = args.get("--app", std::string());
  const auto app = which.empty() ? srf_engine::net::AppFilter{} : srf_engine::net::parse_app(which);
  srf_engine::App cli(nullptr, peer_options(args, "srf_param"));
  auto& context = cli.context();
  if (!wait_connected(context, robot_address(args))) return 1;
  if (command == "list") {
    std::set<std::string> nodes(words.begin(), words.end());
    if (nodes.empty()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));  // 서비스 목록이 올 때까지
      const std::string service = "/list_parameters";
      for (const auto& name : context.peer_network()->remote_services())
        if (name.size() > service.size() && name.compare(name.size() - service.size(), service.size(), service) == 0) nodes.insert(name.substr(0, name.size() - service.size()));
    }
    for (const auto& node : nodes) {
      const auto names = ask<rcl::ListParametersRequest, rcl::ListParametersResponse>(context, node, "list_parameters", {}, app);
      if (words.empty()) std::printf("%s:\n", node.c_str());
      for (const auto& name : names.result) std::printf("  %s\n", name.c_str());
    }
    return 0;
  }
  const ParamValue now = current(context, words[0], words[1], app);
  if (command == "get") {
    std::printf("%s\n", param_text(words[1], now).c_str());
    return 0;
  }
  rcl::SetParametersRequest request;
  request.parameters.push_back({words[1], srf_engine::parameter_value_message(param_value(words[2], now))});
  const auto done = ask<rcl::SetParametersRequest, rcl::SetParametersResponse>(context, words[0], "set_parameters", request, app);
  if (done.results.size() == 1 && done.results[0].successful) {
    std::printf("Set parameter successful\n");
    return 0;
  }
  std::printf("Setting parameter failed: %s\n", done.results.empty() ? "no answer" : done.results[0].reason.c_str());
  return 1;
}

}  // namespace srf::cli
