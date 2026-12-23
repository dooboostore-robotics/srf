#pragma once

// srf 명령 공용: 인자 해석, --robot, 피어 연결, 원격 토픽 목록.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "srf_engine/app.hpp"
#include "srf_engine/net/topic_codec.hpp"
#include "srf_engine/util/args.hpp"
#include "srf_engine/util/json.hpp"

namespace srf::cli {

using Clock = std::chrono::steady_clock;
extern std::atomic<bool> g_stop;  // Ctrl+C


// 값 없는 플래그 (나머지 "-x 값" 은 옵션)
inline const std::set<std::string> kFlags = {"-a", "--loop", "--compress", "--services", "--once", "--full-length", "-i", "--include-message-info", "-v", "--verbose", "-h", "--help"};
std::string robot_address(const srf_engine::Args& args);  // --robot (auto = 자동 발견), 없으면 SRF_ROBOT, 없으면 127.0.0.1:9000
std::vector<std::string> split_commas(const std::string& text);
std::vector<std::string> split_apps(const std::string& text);  // split_commas 와 같되 /regex/ 안의 쉼표에서는 나누지 않는다 (--relay-filter)
// 로봇에 붙는 Context 설정. --token-file 은 그 로봇의 토큰.
srf_engine::Context::Options peer_options(const srf_engine::Args& args, const std::string& name);
// --app-token-file App=파일,...: 바로 붙지 않는 (다른 App 을 거쳐 닿는) App 들의 토큰
void add_app_tokens(const srf_engine::Args& args, srf_engine::net::PeerNetworkOptions& network);
bool wait_connected(srf_engine::Context& context, const std::string& robot, double seconds = 5.0);
std::map<std::string, std::string> remote_topics(srf_engine::Context& context);  // 토픽 → 타입 (최신으로 다시 요청)
const srf_engine::net::TopicType* resolve(srf_engine::Context& context, const std::string& topic);  // 원격 토픽의 코덱
std::vector<std::string> app_services(srf_engine::Context& context);  // 닿는 App 마다의 srf/apps/<id>. 광고가 중계로 다 퍼질 때까지 기다린다 (최대 3 초)
std::string human_bytes(double bytes);
std::string short_bytes(double bytes);  // "1.2K" (표 한 칸)
std::string link_stats(const srf_engine::Json& link);  // srf/apps/<id> 의 연결 하나: 왕복 지연 · 속도 (그 App 에서 본 것: ↑ 보냄 ↓ 받음)
std::uint64_t parse_size(const std::string& text);    // "500M", "1G", "64K", "1000" → 바이트
double parse_duration(const std::string& text);       // "30", "10m", "1h", "90s" → 초

// 하위 명령 (각 파일: bag/*.cpp, topic/*.cpp)
int bag_record(const srf_engine::Args& args);
int bag_play(const srf_engine::Args& args);
int bag_info(const srf_engine::Args& args);
int bag_export(const srf_engine::Args& args);
int bag_report(const srf_engine::Args& args);
int topic_list(const srf_engine::Args& args);
int topic_hz(const srf_engine::Args& args);
int topic_echo(const srf_engine::Args& args);
// topic echo 가 찍는 메시지 하나 (YAML). field: "a.b" 면 그것만, 없는 필드면 std::runtime_error. type.to_json 이 있어야 한다
std::string origin_text(const srf_engine::net::MessageOrigin& origin);  // srf topic echo -i 가 메시지 앞에 찍는 app · node · node_class (모르면 "?")
std::string echo_text(const srf_engine::net::TopicType& type, const void* message, std::string field = {}, bool full_length = false);
int topic_relay(const srf_engine::Args& args);
int param(const srf_engine::Args& args, const std::string& command);  // list · get · set
int topic_info(const srf_engine::Args& args);
int app_list(const srf_engine::Args& args);
int app_info(const srf_engine::Args& args);
int app_graph(const srf_engine::Args& args);
int app_run(const std::string& name, const srf_engine::Args& args);  // args: 이름 뒤의 것
int service_call(const srf_engine::Args& args);

}  // namespace srf::cli
