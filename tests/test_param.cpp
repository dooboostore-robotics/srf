#include "../src/cli/common.hpp"
#include "../src/cli/param/param.hpp"

#include <stdexcept>

#include "srf_engine/net/keys.hpp"
#include "srf_engine/parameter/param_value.hpp"
#include "test_framework.hpp"

using srf::cli::param_text;
using srf::cli::param_value;
using srf_engine::ParamValue;

SRF_TEST(param_text_reads_like_ros2) {
  CHECK_EQ(std::string("Boolean value is: True"), param_text("enable_scan", true));
  CHECK_EQ(std::string("Integer value is: 5"), param_text("n", std::int64_t{5}));
  CHECK_EQ(std::string("Double value is: 0.25"), param_text("period", 0.25));
  CHECK_EQ(std::string("String values are: ['a', 'b']"), param_text("plugins", std::vector<std::string>{"a", "b"}));
  CHECK_EQ(std::string("Boolean values are: [True, False]"), param_text("flags", std::vector<bool>{true, false}));
  CHECK_EQ(std::string("String value is: <hidden>"), param_text("api_key", std::string("abc")));
  CHECK_EQ(std::string("Integer value is: 3"), param_text("keyframes", std::int64_t{3}));  // 수는 비밀이 아니다
}

SRF_TEST(param_value_takes_the_type_of_the_current_value) {
  CHECK(param_value("false", ParamValue(true)) == ParamValue(false));
  CHECK(param_value("2", ParamValue(0.5)) == ParamValue(2.0));
  CHECK(param_value("[1, 2.5]", ParamValue(std::vector<double>{})) == ParamValue(std::vector<double>{1.0, 2.5}));
  CHECK(param_value("[]", ParamValue(std::string("x"))) == ParamValue(std::string("[]")));
  CHECK_THROWS_AS(param_value("1.5", ParamValue(std::int64_t{1})), std::invalid_argument);
  CHECK_THROWS_AS(param_value("yes please", ParamValue(true)), std::invalid_argument);
}

SRF_TEST(app_server_refuses_a_secret_key_before_it_is_sent) {
  const std::string secret = srf_engine::net::new_secret_key();
  for (const char* what : {"add", "move"}) {
    std::string said;
    try {
      (void)srf::cli::app_server(srf_engine::Args({what, "pak", "127.0.0.1:1", secret, "--server", "127.0.0.1:1"}));
    } catch (const std::invalid_argument& error) {
      said = error.what();
    }
    CHECK(said.find("this is a secret key") != std::string::npos && said.find(secret.substr(secret.find(':') + 1, 12)) == std::string::npos);
  }
}

SRF_TEST(app_public_key_is_split_from_the_name_of_the_app) {
  const auto app = [](const std::string& entry) {
    srf_engine::net::PeerNetworkOptions network;
    (void)srf::cli::add_keys(srf_engine::Args({"--app-public-key", entry}), network);
    return network.apps.at(0).app + " " + network.apps.at(0).public_key;
  };
  const std::string secret = srf_engine::net::new_secret_key(), open = srf_engine::net::public_key_of(secret);
  CHECK_EQ("pak " + open, app("pak=" + open));  // 공개키는 = 으로 끝난다
  CHECK_EQ("/a=b/ " + open, app("/a=b/=" + open));
  for (const std::string& wrong : {open, std::string("pak"), std::string("pak=")}) CHECK_THROWS_AS(app(wrong), std::invalid_argument);
}
