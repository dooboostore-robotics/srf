// srf — SRF 명령줄 도구. 실행 파일은 하나이고, 하위 명령은 폴더별로 나뉜다.
//   bag/   srf bag record | play | info
//   app/   srf app list | info | graph | run
//   key/   srf key new | show
//   topic/ srf topic list | info | hz | echo | relay
// 로봇(SRF 앱)에 PeerNetwork 피어로 붙는다. 로봇 쪽 코드는 바꿀 필요가 없다.
#include <csignal>

#include "common.hpp"
#include "srf_engine/util/i18n/language.hpp"

namespace {

using namespace srf::cli;

struct Usage {
  const char* syntax;
  const char* what;  // 옮기는 글
};
using srf_engine::i18n::tr_later;
constexpr Usage kUsage[] = {
    {"bag record [-a | TOPIC...] -o|--output FILE [--duration 10m] [--compress] [--max-size 500M] [--max-duration 10m] [--app APP]...", tr_later("srf.main.record_the_topics_of_a")},
    {"bag play [PREFIX/=]FILE... [--rate R] [--loop] [--topics a,b] [--remap old:=new,...] [--delay SEC] [--start-paused] [--start-offset SEC] [--playback-duration SEC]", tr_later("srf.main.play_recordings_at_their_recorded")},
    {"bag play FILE... --port PORT [--host ADDRESS] [--security on|off]", tr_later("srf.main.apps_connect_to_the_player")},
    {"bag info [-v|--verbose] FILE...", tr_later("srf.main.length_topics_types_counts_and")},
    {"bag export FILE... --format jsonl|csv|foxglove -o|--output OUT [--topics a,b] [--start SEC] [--end SEC] [--every SEC]", tr_later("srf.main.export_for_other_tools")},
    {"bag report FILE... [--compare FILE] [-o|--output FILE.html]", tr_later("srf.main.what_is_in_it_and")},
    {"", ""},
    {"topic list", tr_later("srf.main.topics_and_their_types")},
    {"topic hz TOPIC [--app APP]...", tr_later("srf.main.rate_at_which_a_topic")},
    {"topic info [-v|--verbose] TOPIC", tr_later("srf.main.type_publishers_and_subscribers_v")},
    {"topic echo TOPIC [--once] [--field a.b] [--full-length] [-i|--include-message-info] [--app APP]...", tr_later("srf.main.contents_as_yaml_long_arrays")},
    {"topic relay INPUT OUTPUT [--app APP]...", tr_later("srf.main.publish_a_topic_again_under")},
    {"param list [NODE] | get NODE NAME | set NODE NAME VALUE", tr_later("srf.main.parameters_of_a_node_also")},
    {"service call NAME [TEXT]", tr_later("srf.main.call_a_service_whose_request")},
    {"", ""},
    {"app list [--seconds N]", tr_later("srf.main.apps_on_this_network_and")},
    {"app info APP...", tr_later("srf.main.nodes_topics_services_actions_links")},
    {"app graph [--services]", tr_later("srf.main.tree_of_the_apps_their")},
    {"app server add|move APP HOST:PORT PUBLIC_KEY [--name NAME] [--no-connect]", tr_later("srf.main.make_a_running_app_connect")},
    {"app server remove|connect|disconnect|return APP NAME|HOST:PORT", tr_later("srf.main.disconnect_it_from_a_server")},
    {"app fallback APP SERVER|--hand-out [OTHER]... [--silent SEC] [--slow-over SEC --slow-for SEC] [--next SEC] [--return SEC]", tr_later("srf.main.servers_to_use_when_one")},
    {"app relay APP on|off [--filter-app APP]... [--filter-server NAME|all]...", tr_later("srf.main.switch_the_relay_of_a")},
    {"app run router [--name N] [--port P] [--host H] [--config APP_YAML] [--secret-key-file FILE] [--security on|off] [--relay-filter APP]...", tr_later("srf.main.join_the_apps_that_connect")},
    {"key new FILE | key show FILE", tr_later("srf.main.make_the_key_pair_of")},
    {"", ""},
    {"APP", tr_later("srf.main.name_name_id_id_or")},
    {"--server HOST:PORT", tr_later("srf.main.app_to_connect_to_as")},
    {"--secret-key-file FILE", tr_later("srf.main.secret_key_of_this_command")},
    {"--server-public-key KEY", tr_later("srf.main.public_key_of_that_app")},
    {"--app-public-key APP=KEY", tr_later("srf.main.public_key_of_an_app")},
    {"--config APP_YAML", tr_later("srf.main.take_these_from_the_network")},
    {"--timeout SEC", tr_later("srf.main.how_long_to_wait_for")},
    {"--lang en|ko", tr_later("srf.main.language_of_these_texts_this")},
};

void print_usage(std::FILE* out) {
  std::fputs("usage: srf <command> ...\n\n", out);
  for (const auto& line : kUsage) {
    if (line.syntax[0] == '\0') std::fputs("\n", out);
    else if (std::char_traits<char>::length(line.syntax) < 32) std::fprintf(out, "  %-32s%s\n", line.syntax, tr(line.what));
    else std::fprintf(out, "  %s\n  %-32s%s\n", line.syntax, "", tr(line.what));
  }
}

// --lang 은 어느 자리에나: 명령마다 읽지 않게 여기서 빼낸다
std::string take_language(std::vector<std::string>& words) {
  std::string out;
  for (auto it = words.begin(); it != words.end();) {
    if (*it == "--lang" && it + 1 != words.end()) out = *(it + 1), it = words.erase(it, it + 2);
    else if (it->rfind("--lang=", 0) == 0) out = it->substr(7), it = words.erase(it);
    else ++it;
  }
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGINT, [](int) { g_stop = true; });
  std::signal(SIGTERM, [](int) { g_stop = true; });
  std::vector<std::string> words(argv + 1, argv + argc);
  try {
    srf_engine::i18n::set_language(srf_engine::i18n::choose_language(take_language(words)));
  } catch (const std::exception& error) {
    std::fprintf(stderr, "srf: %s\n", error.what());
    return 2;
  }
  if (words.size() < 2) {
    const bool help = !words.empty() && (words[0] == "-h" || words[0] == "--help");
    print_usage(help ? stdout : stderr);
    return help ? 0 : 2;
  }
  const std::string group = words[0];
  const std::string command = words[1];
  const srf_engine::Args args(std::vector<std::string>(words.begin() + 2, words.end()), kFlags, argv[0]);
  try {
    std::string usage;
    for (const auto& line : kUsage) usage += std::string(line.syntax) + "\n";
    if (const auto unknown = args.not_in(usage); !unknown.empty()) throw srf_engine::i18n::Error("srf.main.unknown_option", unknown.front().c_str());  // 보안을 켜는 옵션을 잘못 적은 채 붙지 않게
    if (group == "bag" && command == "record") {
      return bag_record(args);
    }
    if (group == "bag" && command == "play") {
      return bag_play(args);
    }
    if (group == "bag" && command == "info") {
      return bag_info(args);
    }
    if (group == "bag" && command == "export") {
      return bag_export(args);
    }
    if (group == "bag" && command == "report") {
      return bag_report(args);
    }
    if (group == "app" && command == "list") {
      return app_list(args);
    }
    if (group == "app" && command == "info") {
      return app_info(args);
    }
    if (group == "app" && command == "graph") {
      return app_graph(args);
    }
    if (group == "app" && command == "server") {
      return app_server(args);
    }
    if (group == "app" && command == "fallback") {
      return app_fallback(args);
    }
    if (group == "app" && command == "relay") {
      return app_relay(args);
    }
    if (group == "app" && command == "run") {
      const bool named = words.size() > 2 && words[2][0] != '-';
      return app_run(named ? words[2] : "", srf_engine::Args(std::vector<std::string>(words.begin() + (named ? 3 : 2), words.end()), kFlags, argv[0]));
    }
    if (group == "topic" && command == "list") {
      return topic_list(args);
    }
    if (group == "topic" && command == "hz") {
      return topic_hz(args);
    }
    if (group == "service" && command == "call") {
      return service_call(args);
    }
    if (group == "topic" && command == "echo") {
      return topic_echo(args);
    }
    if (group == "topic" && command == "info") {
      return topic_info(args);
    }
    if (group == "topic" && command == "relay") {
      return topic_relay(args);
    }
    if (group == "key" && (command == "new" || command == "show")) {
      return key(args, command);
    }
    if (group == "param" && (command == "list" || command == "get" || command == "set")) {
      return param(args, command);
    }
  } catch (const std::exception& error) {
    std::fprintf(stderr, "srf: %s\n", srf_engine::i18n::local_message(error).c_str());
    return 1;
  }
  print_usage(stderr);
  return 2;
}
