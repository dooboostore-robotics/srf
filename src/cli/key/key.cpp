#include "../common.hpp"
#include "srf_engine/net/keys.hpp"

namespace srf::cli {

// srf key new FILE — 이 기계의 열쇠를 만든다. srf key show FILE — 그 공개키를 다시 본다. 표준 출력에는 공개키 한 줄뿐이다 (비밀키는 어디에도 찍지 않는다)
int key(const srf_engine::Args& args, const std::string& command) {
  const auto files = args.positional();
  if (files.size() != 1 || !args.unknown().empty()) {
    std::fprintf(stderr, "usage: srf key %s FILE\n", command.c_str());
    return 2;
  }
  const std::string open = command == "new" ? srf_engine::net::create_key_file(files[0]) : srf_engine::net::public_key_of(srf_engine::net::read_key_file(files[0]));
  std::printf("%s\n", open.c_str());
  if (command == "new") std::fprintf(stderr, tr("Secret key: %s. Keep it on this machine. Write the public key above in network.clients, servers or apps of the other app.\n"), files[0].c_str());
  return 0;
}

}  // namespace srf::cli
