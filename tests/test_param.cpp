#include "../src/cli/common.hpp"
#include "../src/cli/param/param.hpp"

#include <stdexcept>

#include "test_framework.hpp"

using srf::cli::param_text;
using srf::cli::param_value;
using srf_engine::ParamValue;

SRF_TEST(relay_filter_commas_inside_a_regex_do_not_split) {
  using List = std::vector<std::string>;
  CHECK(srf::cli::split_apps("viz,/a{1,3}/,pak#e2a643") == (List{"viz", "/a{1,3}/", "pak#e2a643"}));
  CHECK(srf::cli::split_apps("/a/b,c/,/d/") == (List{"/a/b,c/", "/d/"}));
  CHECK(srf::cli::split_apps("//") == List{"//"});  // 엔진이 빈 regex 라고 거절한다
  CHECK(srf::cli::split_apps("/robot1,viz,,") == (List{"/robot1", "viz"}));
  CHECK(srf::cli::split_apps(",").empty());
}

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
