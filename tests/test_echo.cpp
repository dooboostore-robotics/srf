#include "../src/cli/common.hpp"
#include "srf_engine/util/yaml.hpp"
#include "test_framework.hpp"

namespace {

// srf topic echo 가 이 메시지에 찍는 글
template <class T>
std::string echo(const T& message, const std::string& field = {}, bool full_length = false) {
  return srf::cli::echo_text(*srf_engine::net::find_topic_type(std::type_index(typeid(T))), &message, field, full_length);
}

bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

}  // namespace

SRF_TEST(echo_shows_values) {
  srf_engine::msgs::Imu imu;
  imu.header = {12.5, "imu_link"};
  imu.linear_acceleration.z = 9.81;
  const auto read = srf_engine::yaml::parse(echo(imu));
  CHECK_EQ(std::string("imu_link"), read["header"]["frame_id"].as_string());
  CHECK_EQ(9.81, read["linear_acceleration"]["z"].as_double());

  srf_engine::msgs::NavSatFix fix;
  fix.latitude = 37.5665;
  fix.longitude = 126.978;
  CHECK(has(echo(fix), "latitude: 37.5665\n"));
  CHECK(has(echo(fix), "longitude: 126.978\n"));

  srf_engine::msgs::String text;
  text.data = "{\"state\":\"ok\"}";
  CHECK_EQ(text.data + "\n", echo(text));  // 따옴표 없이 그대로
}

SRF_TEST(echo_message_info_names_the_sender) {
  const auto known = srf_engine::yaml::parse(srf::cli::origin_text({0xa270e4aabbccddeeULL, "pak", "lidar", "lds03_srf::nodes::Lds03Node"}));
  CHECK(known["app"].as_string().rfind("pak#a270e4", 0) == 0);
  CHECK_EQ(std::string("lidar"), known["node"].as_string());
  CHECK_EQ(std::string("lds03_srf::nodes::Lds03Node"), known["node_class"].as_string());
  CHECK_EQ(std::string("?"), srf_engine::yaml::parse(srf::cli::origin_text({1, "", "", ""}))["node"].as_string());
}

SRF_TEST(echo_truncates_long_arrays) {
  srf_engine::msgs::LaserScan scan;
  scan.ranges.assign(360, 1.5F);
  const auto ranges = srf_engine::yaml::parse(echo(scan))["ranges"];
  CHECK_EQ(129u, ranges.as_array().size());
  CHECK_EQ(std::string("... (360 total)"), ranges.as_array().back().as_string());
  CHECK_EQ(360u, srf_engine::yaml::parse(echo(scan, "", true))["ranges"].as_array().size());
  scan.ranges.resize(128);  // 딱 맞으면 줄이지 않는다
  CHECK_EQ(128u, srf_engine::yaml::parse(echo(scan))["ranges"].as_array().size());
}

SRF_TEST(echo_shows_byte_arrays_as_size) {  // 엔진의 to_json 이 "<N bytes>" 로 준다
  srf_engine::msgs::Image image;
  image.width = 640;
  image.height = 480;
  image.encoding = "rgb8";
  image.data.assign(640 * 480 * 3, 7);
  CHECK(has(echo(image), "width: 640\n"));
  CHECK(has(echo(image), "\ndata: \"<921600 bytes>\"\n"));
  CHECK_EQ(std::string("<921600 bytes>\n"), echo(image, "data"));

  srf_engine::msgs::PointCloud2 cloud;
  cloud.data.assign(33, 7);
  CHECK_EQ(std::string("<33 bytes>\n"), echo(cloud, "data"));
}

SRF_TEST(echo_field) {
  srf_engine::msgs::Odometry odom;
  odom.pose.pose.position.x = 1.25;
  CHECK_EQ(std::string("1.25\n"), echo(odom, "pose.pose.position.x"));
  CHECK_EQ(std::string("x: 1.25\ny: 0\nz: 0\n"), echo(odom, "pose.pose.position"));
  CHECK_THROWS_AS(echo(odom, "pose.nope"), std::runtime_error);
}
