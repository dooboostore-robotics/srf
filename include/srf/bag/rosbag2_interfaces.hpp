#pragma once

#include <mutex>
#include <string>
#include <string_view>
#include <type_traits>

#include "srf_engine/msgs.hpp"
#include "srf_engine/net/rpc_codec.hpp"

// 재생을 조작하는 서비스의 타입 (이름 · 필드는 ROS 2 rosbag2_interfaces/srv 그대로). 서비스 이름은 rosbag2_player/pause …
// header-only: 뷰어는 srf::bag 없이 이 헤더만 쓴다.
namespace srf::bag::rosbag2_interfaces {

struct PauseRequest {};
struct PauseResponse {};
struct ResumeRequest {};
struct ResumeResponse {};
struct TogglePausedRequest {};
struct TogglePausedResponse {};
struct IsPausedRequest {};
struct IsPausedResponse {
  bool paused = false;
};
struct GetRateRequest {};
struct GetRateResponse {
  double rate = 1.0;
};
struct SetRateRequest {
  double rate = 1.0;
};
struct SetRateResponse {
  bool success = false;
};
struct PlayNextRequest {};
struct PlayNextResponse {
  bool success = false;  // 멈춰 있지 않으면 false
};
struct PlayPreviousRequest {};  // ROS 2 에는 없다
struct PlayPreviousResponse {
  bool success = false;
};
struct SeekRequest {
  srf_engine::msgs::Time time = 0.0;  // 녹화된 시각 (초): 상태 토픽의 start ~ end
};
struct SeekResponse {
  bool success = false;  // 녹화 밖이면 false
};

namespace detail {
template <class T>
void add(std::string_view name) {
  using srf_engine::net::RpcReader;
  using srf_engine::net::RpcWriter;
  srf_engine::net::register_rpc_codec<T>(
      std::string(name),
      [](RpcWriter& w, const T& m) {
        if constexpr (requires { m.time; }) w.f64(m.time);
        if constexpr (requires { m.rate; }) w.f64(m.rate);
        if constexpr (requires { m.paused; }) w.u8(m.paused ? 1U : 0U);
        if constexpr (requires { m.success; }) w.u8(m.success ? 1U : 0U);
        if constexpr (std::is_empty_v<T>) w.u8(0);  // 빈 답은 오류로 읽힌다: ROS 2 도 빈 메시지에 한 바이트를 싣는다
      },
      [](RpcReader& r, T& m) {
        if constexpr (requires { m.time; }) m.time = r.f64();
        if constexpr (requires { m.rate; }) m.rate = r.f64();
        if constexpr (requires { m.paused; }) m.paused = r.u8() != 0;
        if constexpr (requires { m.success; }) m.success = r.u8() != 0;
        return true;
      });
}
}  // namespace detail

}  // namespace srf::bag::rosbag2_interfaces

#define SRF_BAG_SERVICE(X) \
  X(Pause) X(Resume) X(TogglePaused) X(IsPaused) X(GetRate) X(SetRate) X(PlayNext) X(PlayPrevious) X(Seek)
#define SRF_BAG_NAME(S)                                                                                         \
  SRF_MESSAGE_NAME(srf::bag::rosbag2_interfaces::S##Request, "rosbag2_interfaces/srv/" #S "_Request")   \
  SRF_MESSAGE_NAME(srf::bag::rosbag2_interfaces::S##Response, "rosbag2_interfaces/srv/" #S "_Response")
SRF_BAG_SERVICE(SRF_BAG_NAME)
#undef SRF_BAG_NAME

namespace srf::bag::rosbag2_interfaces {

// 여러 번 불러도 한 번만. 서비스를 여는 쪽 (Player) 과 다른 프로세스에서 부르는 쪽 모두 부른다
inline void register_codecs() {
  static std::once_flag once;
  std::call_once(once, [] {
#define SRF_BAG_ADD(S)                                                                  \
  detail::add<S##Request>(srf_engine::msgs::message_type_name<S##Request>()); \
  detail::add<S##Response>(srf_engine::msgs::message_type_name<S##Response>());
    SRF_BAG_SERVICE(SRF_BAG_ADD)
#undef SRF_BAG_ADD
  });
}

}  // namespace srf::bag::rosbag2_interfaces
#undef SRF_BAG_SERVICE
