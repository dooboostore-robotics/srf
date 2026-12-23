// srf — SRF 명령줄 도구. 실행 파일은 하나이고, 하위 명령은 폴더별로 나뉜다.
//   bag/   srf bag record | play | info
//   app/   srf app list | info | graph | run
//   topic/ srf topic list | info | hz | echo | relay
// 로봇(SRF 앱)에 PeerNetwork 피어로 붙는다. 로봇 쪽 코드는 바꿀 필요가 없다.
#include <csignal>

#include "common.hpp"

namespace {

using namespace srf::cli;

const char* kUsage =
    "usage: srf <command> ...\n"
    "\n"
    "  bag record [-a | TOPIC...] -o FILE                  로봇의 토픽을 MCAP 파일에 녹화\n"
    "        [--duration 10m] [--compress] [--max-size 500M] [--max-duration 10m]\n"
    "  bag play FILE... [--rate R] [--loop] [--topics a,b] [--start-offset SEC]\n"
    "        [--remap old:=new,...]\n"
    "                                                      원래 시각 간격·QoS로 로봇에 재생 (여러 파일은 이어서)\n"
    "  bag info [-v] FILE...                               토픽·타입·개수·Hz·크기·끊긴 구간·로그 수 (-v: 보낸 App · 노드 · 클래스마다)\n"
    "  bag export FILE... --format jsonl|csv|foxglove -o OUT [--topics a,b]\n"
    "                                                      분석 도구로 내보내기\n"
    "  bag report FILE... [-o report.html]                 요약 보고서 (HTML 한 장)\n"
    "  topic list                                             로봇의 토픽과 타입\n"
    "  topic hz TOPIC                                         수신 주기\n"
    "  topic info [-v] TOPIC                                  타입 · 발행자 · 구독자 (-v: 노드 · 클래스 · App · QoS · 받음 · 버림)\n"
    "  topic echo TOPIC [--once] [--field a.b] [--full-length] [-i]\n"
    "                                                      메시지 내용 (YAML, 배열은 앞 128개, 영상 · 점구름 바이트는 크기만. rosout은 로그 형식)\n"
    "                                                      -i · --include-message-info: 메시지마다 보낸 App · 노드 · 클래스를 앞에\n"
    "  topic relay INPUT OUTPUT                               받은 토픽을 다른 이름으로 다시 낸다 (타입 · QoS 그대로)\n"
    "  param list [NODE]                                   노드의 파라미터 (토픽 스위치 enable_<토픽> 도 여기)\n"
    "  param get NODE NAME | param set NODE NAME VALUE     값 보기 · 바꾸기 (예: param set lds03 enable_scan false). --app APP: 같은 이름의 노드가 여러 App 에 있을 때\n"
    "  service call NAME [TEXT]                               String 요청·응답 서비스 호출 (예: prompt/submit)\n"
    "\n"
    "  app list [--seconds N]                              같은 네트워크의 App 과 그 너머의 App (주소 · 규격 · 토큰 · 거쳐 온 App)\n"
    "  app info APP                                        App 하나: 노드 · 토픽 (QoS) · 서비스 · 액션 · 연결 · 시계 차이\n"
    "  app graph [--services]                              App 들의 트리 · 연결 (바이트 · 큐 · 버림) · 토픽별 내는 App · 서비스 주인\n"
    "        app list · info · graph 는 --robot 이 없으면 네트워크에서 찾은 App 모두에 붙는다\n"
    "  app run router [--name N] [--port P] [--host H] [--token-file FILE] [--relay-filter APP,...]\n"
    "                                                      붙은 App 들을 이어 주는 중계 App (app run 만 치면 띄울 수 있는 것)\n"
    "                                                      --relay-filter 에는 regex 도: '/robot.*/' (이름 전체에 맞아야 한다. 따옴표로 감싼다)\n"
    "\n"
    "APP: 이름 (그 이름 모두) · 이름#id · '#id' (앞 6 자리 이상. '#' 으로 시작하면 셸이 주석으로 읽으니 따옴표로 감싼다)\n"
    "공통: --robot HOST:PORT  (auto = 자동 발견, 기본: 환경 변수 SRF_ROBOT, 없으면 127.0.0.1:9000)\n"
    "      --token-file FILE  붙을 로봇의 토큰이 든 파일 (app run router 에서는 이 router 의 토큰)\n"
    "      --app-token-file APP=FILE,...  다른 App 을 거쳐 닿는, 토큰 있는 App 의 토큰 파일\n"
    "      --timeout SEC      서비스 응답 기다리는 시간 (기본 5초, LLM 처럼 느린 서비스는 늘린다)\n";

}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGINT, [](int) { g_stop = true; });
  std::signal(SIGTERM, [](int) { g_stop = true; });
  if (argc < 3) {
    const bool help = argc >= 2 && (std::string(argv[1]) == "-h" || std::string(argv[1]) == "--help");
    std::fputs(kUsage, help ? stdout : stderr);
    return help ? 0 : 2;
  }
  const std::string group = argv[1];
  const std::string command = argv[2];
  const srf_engine::Args args(std::vector<std::string>(argv + 3, argv + argc), kFlags, argv[0]);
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
    if (group == "app" && command == "run") {
      const bool named = argc > 3 && argv[3][0] != '-';
      return app_run(named ? argv[3] : "", srf_engine::Args(std::vector<std::string>(argv + (named ? 4 : 3), argv + argc), kFlags, argv[0]));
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
    if (group == "param" && (command == "list" || command == "get" || command == "set")) {
      return param(args, command);
    }
  } catch (const std::exception& error) {
    std::fprintf(stderr, "srf: %s\n", error.what());
    return 1;
  }
  std::fputs(kUsage, stderr);
  return 2;
}
