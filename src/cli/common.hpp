#pragma once

// srf 명령 공용: 인자 해석, --server, 피어 연결, 원격 토픽 목록.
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
#include "srf_engine/util/i18n.hpp"
#include "srf_engine/util/json.hpp"

namespace srf::cli {

// 옮기는 것은 사람에게 하는 말 (도움말 · 알림 · 오류 · 상태 줄 · 보고서) 이다. usage 의 꼴, 표의 머리와 값, ros2 와 같은 출력은 어느 언어에서나 영어다
using srf_engine::i18n::text;
using srf_engine::i18n::tr;

using Clock = std::chrono::steady_clock;
extern std::atomic<bool> g_stop;  // Ctrl+C


// 값 없는 플래그 (나머지 "-x 값" 은 옵션)
inline const std::set<std::string> kFlags = {"-a", "--loop", "--compress", "--services", "--once", "--full-length", "-i", "--include-message-info", "-v", "--verbose", "-h", "--help", "--start-paused", "--no-connect", "--hand-out"};
std::string server_address(const srf_engine::Args& args);  // --server (auto = 자동 발견), 없으면 SRF_SERVER, 없으면 127.0.0.1:9000
std::vector<std::string> split_commas(const std::string& text);
// 로봇에 붙는 Context 설정 (열쇠까지).
srf_engine::Context::Options peer_options(const srf_engine::Args& args, const std::string& name);
// 이 명령의 비밀키 (--secret-key-file) 와 다른 App 을 거쳐 닿는 App 들의 공개키 (--app-public-key App=공개키, 여럿이면 되풀이). --config app.yaml 의 network 절이 나머지를 채운다 (encrypt 도).
//   돌려주는 것: 그 절에 적힌 서버들 (붙지는 않는다 — server_public_key 가 주소로 공개키를 찾는 데)
//   opens: 자기 문도 여는 명령 (srf bag play --port): 붙어도 되는 App 은 그 파일의 network.clients, 보안은 --security · 그 파일 · 끔 차례 (srf app run router 와 같다)
std::vector<srf_engine::net::PeerServer> add_keys(const srf_engine::Args& args, srf_engine::net::PeerNetworkOptions& network, bool opens = false);
std::string server_public_key(const srf_engine::Args& args, const std::vector<srf_engine::net::PeerServer>& known, const std::string& address);  // --server-public-key, 없으면 known, 모르면 ""
bool wait_connected(srf_engine::Context& context, const std::string& robot, double seconds = 5.0);
std::map<std::string, std::string> remote_topics(srf_engine::Context& context);  // 토픽 → 타입 (최신으로 다시 요청)
const srf_engine::net::TopicType* resolve(srf_engine::Context& context, const std::string& topic);  // 원격 토픽의 코덱
std::vector<std::string> app_services(srf_engine::Context& context);  // 닿는 App 마다의 srf/apps/<id>. 광고가 중계로 다 퍼질 때까지 기다린다 (최대 3 초)
std::string human_bytes(double bytes);
std::string cut_text(bool synced);  // 끝을 맺지 못한 녹화를 사람에게
void refuse_recording(const std::string& output, const std::vector<std::string>& recordings);  // 쓸 파일이 읽는 녹화이거나 이미 있는 .mcap 이면 던진다: 녹화는 다시 못 찍는다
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
int app_server(const srf_engine::Args& args);
int app_fallback(const srf_engine::Args& args);
int app_relay(const srf_engine::Args& args);
int app_run(const std::string& name, const srf_engine::Args& args);  // args: 이름 뒤의 것
int service_call(const srf_engine::Args& args);
int key(const srf_engine::Args& args, const std::string& command);  // new · show

}  // namespace srf::cli
