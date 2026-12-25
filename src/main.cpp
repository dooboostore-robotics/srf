// srf — SRF 명령줄 도구. 실행 파일은 하나이고, 하위 명령은 폴더별로 나뉜다.
//   bag/   srf bag record | play | info
//   app/   srf app list | info | graph | run
//   key/   srf key new | show
//   topic/ srf topic list | info | hz | echo | relay
// 로봇(SRF 앱)에 PeerNetwork 피어로 붙는다. 로봇 쪽 코드는 바꿀 필요가 없다.
#include <csignal>

#include "common.hpp"

namespace {

using namespace srf::cli;

struct Usage {
  const char* syntax;
  const char* what;  // 옮기는 글
};
using srf_engine::i18n::tr_later;
constexpr Usage kUsage[] = {
    {"bag record [-a | TOPIC...] -o FILE [--duration 10m] [--compress] [--max-size 500M] [--max-duration 10m]", tr_later("Record the topics of a robot in an MCAP file")},
    {"bag play [PREFIX/=]FILE... [--rate R] [--loop] [--topics a,b] [--remap old:=new,...] [--delay SEC] [--start-paused] [--start-offset SEC] [--playback-duration SEC]", tr_later("Play recordings at their recorded times and QoS; split files one after the other")},
    {"bag play FILE... --port PORT [--host ADDRESS] [--security on|off]", tr_later("Apps connect to the player, as to a robot")},
    {"bag info [-v] FILE...", tr_later("Topics, types, counts, Hz, sizes, gaps and logs (-v: per app, node and class)")},
    {"bag export FILE... --format jsonl|csv|foxglove -o OUT [--topics a,b]", tr_later("Export for other tools")},
    {"bag report FILE... [-o report.html]", tr_later("Summary report, one HTML page")},
    {"", ""},
    {"topic list", tr_later("Topics and their types")},
    {"topic hz TOPIC", tr_later("Rate at which a topic arrives")},
    {"topic info [-v] TOPIC", tr_later("Type, publishers and subscribers (-v: node, class, app, QoS, received, dropped)")},
    {"topic echo TOPIC [--once] [--field a.b] [--full-length] [-i]", tr_later("Contents as YAML; long arrays are cut to 128 (-i: app, node and class of each message)")},
    {"topic relay INPUT OUTPUT", tr_later("Publish a topic again under another name")},
    {"param list [NODE] | get NODE NAME | set NODE NAME VALUE", tr_later("Parameters of a node, also the topic switches enable_TOPIC (--app APP: when several apps have the node)")},
    {"service call NAME [TEXT]", tr_later("Call a service whose request and answer are String")},
    {"", ""},
    {"app list [--seconds N]", tr_later("Apps on this network and behind them")},
    {"app info APP...", tr_later("Nodes, topics, services, actions, links and clocks of an app")},
    {"app graph [--services]", tr_later("Tree of the apps, their links, who publishes and who serves what")},
    {"app server add|move APP HOST:PORT PUBLIC_KEY", tr_later("Make a running app connect to one more server, or to another one")},
    {"app server remove APP HOST:PORT", tr_later("Disconnect it from a server, until it restarts")},
    {"app run router [--name N] [--port P] [--host H] [--config APP_YAML] [--key-file FILE] [--security on|off] [--relay-filter APP]...", tr_later("Join the apps that connect. With --security on, only those listed in network.clients of --config can")},
    {"key new FILE | key show FILE", tr_later("Make the key pair of this machine, or show its public key")},
    {"", ""},
    {"APP", tr_later("name, name#id, '#id' or '/regex/', in quotes. Repeat the option for several: --app pak --app '/pa2.*/'")},
    {"--server HOST:PORT", tr_later("App to connect to (as in pak.local:9000; auto finds it). Without it: SRF_SERVER, else 127.0.0.1:9000. app list, info and graph then look at the whole network")},
    {"--key-file FILE", tr_later("Secret key of this command, for an app whose security is on")},
    {"--server-key KEY", tr_later("Public key of that app (srf-key:…)")},
    {"--app-key APP=KEY", tr_later("Public key of an app behind another one")},
    {"--config APP_YAML", tr_later("Take these from the network section of a file")},
    {"--timeout SEC", tr_later("How long to wait for the answer of a service (5)")},
    {"--lang en|ko", tr_later("Language of these texts: this, else that of the system")},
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
