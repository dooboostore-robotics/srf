#include "../common.hpp"

#include "srf_engine/msgs.hpp"
#include "srf_engine/util/i18n/text.hpp"
#include "srf_engine/util/i18n/error.hpp"

namespace srf::cli {

// srf service call NAME [TEXT] — 문자열 요청 → 문자열 응답 서비스 (prompt/submit, vlm/query, llm/parse …)
int service_call(const srf_engine::Args& args) {
  const auto positional = args.positional();
  if (positional.empty()) {
    std::fprintf(stderr, "usage: srf service call NAME [TEXT] [--timeout SEC] [--server HOST:PORT]\n"
                         "%s", tr("srf.call.for_services_whose_request_and"));
    return 2;
  }
  const std::string robot = server_address(args);
  const std::string name = positional[0];
  std::string text;
  for (std::size_t i = 1; i < positional.size(); ++i) text += (i > 1 ? " " : "") + positional[i];
  srf_engine::App app(nullptr, peer_options(args, "srf_service"));
  if (!wait_connected(app.context(), robot)) {
    return 1;
  }
  try {
    const auto response = app.context().services().call<srf_engine::msgs::String, srf_engine::msgs::String>(
        name, srf_engine::msgs::String{text});
    std::printf("%s\n", response.data.c_str());
    return 0;
  } catch (const std::exception& error) {
    std::fputs(srf_engine::i18n::text("srf.call.calling_failed", name, srf_engine::i18n::local_message(error).c_str()).c_str(), stderr);
    return 1;
  }
}

}  // namespace srf::cli
