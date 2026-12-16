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

namespace srf::cli {

using Clock = std::chrono::steady_clock;
extern std::atomic<bool> g_stop;  // Ctrl+C


// 값 없는 플래그 (나머지 "-x 값" 은 옵션)
inline const std::set<std::string> kFlags = {"-a", "--loop", "--compress", "--services", "-h", "--help"};
std::string robot_address(const srf_engine::Args& args);  // --robot (auto = 자동 발견), 없으면 SRF_ROBOT, 없으면 127.0.0.1:9000
std::vector<std::string> split_commas(const std::string& text);
// 로봇에 붙는 Context 설정. --token(없으면 SRF_TOKEN)이 있으면 토큰 인증을 건다.
srf_engine::Context::Options peer_options(const srf_engine::Args& args, const std::string& name);
bool wait_connected(srf_engine::Context& context, const std::string& robot, double seconds = 5.0);
std::map<std::string, std::string> remote_topics(srf_engine::Context& context);  // 토픽 → 타입 (최신으로 다시 요청)
const srf_engine::net::TopicType* resolve(srf_engine::Context& context, const std::string& topic);  // 원격 토픽의 코덱
std::string human_bytes(double bytes);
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
int discover_command(const srf_engine::Args& args);
int graph_command(const srf_engine::Args& args);
int service_call(const srf_engine::Args& args);

}  // namespace srf::cli
