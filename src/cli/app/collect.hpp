#pragma once

// srf app list · info · graph 가 같이 쓰는 App 모으기.
#include <memory>

#include "../common.hpp"
#include "srf_engine/util/json.hpp"
#include "srf_engine/net/message_origin.hpp"

namespace srf::cli {

struct FoundApp {
  std::string name;
  std::uint64_t id = 0;     // 0 = 붙지 못해 모른다 (--server 로 준 주소)
  std::string address;      // 붙을 수 있는 주소 "host:port", 모르면 ""
  int protocol = 0;         // 0 = 모른다
  bool listed_only = false;  // 목록 (network.clients) 의 App 만 받는다
  bool direct = false;      // 여기서 바로 붙었다. 아니면 via 를 거친다
  std::string via;          // 거쳐 온 App "이름#id"
  std::string problem;      // 붙지 못했거나 답이 없는 까닭 (비면 info 가 있다)
  srf_engine::Json info;    // 그 App 의 srf/apps/<id> 답
  [[nodiscard]] std::string tag() const { return srf_engine::net::app_tag(name.empty() ? "?" : name, id); }
};

struct AppCollection {
  std::unique_ptr<srf_engine::App> app;  // 모으려고 붙은 이 명령 자신 (목록에는 없다)
  std::vector<FoundApp> apps;            // 이름 · id 차례
};

// --server 가 있으면 거기에만, 없으면 (auto 도) 같은 네트워크에서 찾은 App 모두에 붙어 그 너머까지 모은다. 한 App 은 id 로 한 번만.
//   한 App 에 못 붙어도 (키 · 규격이 다름) 나머지는 모으고, 그 App 은 까닭과 함께 남긴다
AppCollection collect_apps(const srf_engine::Args& args, const std::string& name);

}  // namespace srf::cli
