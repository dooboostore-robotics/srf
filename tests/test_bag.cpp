#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "../src/cli/bag/summary.hpp"
#include "srf_engine/app.hpp"
#include "srf/bag/mcap.hpp"
#include "srf/bag/player.hpp"
#include "srf/bag/recorder.hpp"
#include "srf_engine/time/time.hpp"
#include "test_framework.hpp"

namespace {

std::string temp_path(const std::string& name) {
  return (std::filesystem::temp_directory_path() / ("srf_bag_test_" + name)).string();
}

// 생성 중에 latched map을 내고, 타이머 대신 직접 scan을 10번 낸다.
struct SensorNode : srf_engine::Node {
  explicit SensorNode(srf_engine::Context& context) : Node(context, "sensor") {
    srf_engine::msgs::OccupancyGrid map;
    map.header = {0.5, "map"};
    map.info.width = 2;
    map.info.height = 1;
    map.data = {0, 100};
    publish("map", map, srf_engine::QOS_LATCHED);
  }
};

}  // namespace

SRF_TEST(bag_mcap_roundtrip) {
  const std::string path = temp_path("roundtrip.mcap");
  {
    srf::bag::Writer writer(path);
    const auto a = writer.add_channel("scan", "sensor_msgs/LaserScan", {{"k", "v"}});
    const auto b = writer.add_channel("odom", "nav_msgs/Odometry", {});
    const std::uint8_t one[] = {1, 2, 3};
    const std::uint8_t two[] = {9};
    writer.write(a, 100, 100, one, sizeof(one));
    writer.write(b, 200, 200, two, sizeof(two));
    writer.write(a, 300, 300, one, sizeof(one));
    CHECK_EQ(3u, writer.message_count());
  }
  srf::bag::Reader reader(path);
  srf::bag::Message message;
  std::vector<std::string> topics;
  std::vector<std::uint64_t> times;
  while (reader.next(message)) {
    topics.push_back(message.channel->topic);
    times.push_back(message.log_time);
  }
  CHECK_EQ(3u, topics.size());
  CHECK_EQ(std::string("scan"), topics[0]);
  CHECK_EQ(std::string("odom"), topics[1]);
  CHECK_EQ(300u, times[2]);
  CHECK_EQ(std::string("sensor_msgs/LaserScan"), reader.channels().at(0).type);
  CHECK_EQ(std::string("v"), reader.channels().at(0).metadata.at("k"));
  std::filesystem::remove(path);
}

SRF_TEST(bag_record_then_play_in_process) {
  const std::string path = temp_path("record_play.mcap");
  {
    srf::bag::RecorderOptions options;
    options.path = path;
    options.topics = {"scan", "map"};  // parameter_events 등은 빼고 센다
    options.quiet = true;
    auto recorder = std::make_unique<srf::bag::Recorder>(options);
    auto* recorder_ptr = recorder.get();
    srf_engine::App app(
        [](srf_engine::Context& context) {
          std::vector<std::unique_ptr<srf_engine::Node>> nodes;
          nodes.push_back(std::make_unique<SensorNode>(context));
          return nodes;
        },
        {}, srf_engine::extensions(std::move(recorder)));
    for (int i = 0; i < 10; ++i) {
      srf_engine::msgs::LaserScan scan;
      scan.header = {1.0 + i, "base_scan"};
      scan.ranges = {static_cast<float>(i)};
      srf_engine::QoS qos = srf_engine::QOS_SENSOR_DATA;
      qos.lifespan = 60.0;
      qos.deadline = 0.5;
      app.context().topics().publish("scan", scan, qos);
    }
    app.shutdown();
    CHECK_EQ(11u, recorder_ptr->stats().recorded);  // map + scan 10
    CHECK_EQ(0u, recorder_ptr->stats().dropped);
  }

  std::vector<float> ranges;
  std::vector<std::string> late_maps;
  srf::bag::PlayerOptions options;
  options.path = path;
  options.as_fast_as_possible = true;
  options.quiet = true;
  auto player = std::make_unique<srf::bag::Player>(options);
  auto* player_ptr = player.get();
  srf_engine::App app(
      [&](srf_engine::Context& context) {
        std::vector<std::unique_ptr<srf_engine::Node>> nodes;
        auto node = std::make_unique<srf_engine::Node>(context, "listener");
        srf_engine::QoS wanted = srf_engine::QOS_KEEP_ALL;
        wanted.deadline = 0.5;  // 녹화한 deadline 이 재생에도 실려야 이어진다
        node->subscribe<srf_engine::msgs::LaserScan>(
            "scan", [&](const srf_engine::msgs::LaserScan& scan) { ranges.push_back(scan.ranges.at(0)); }, wanted);
        nodes.push_back(std::move(node));
        return nodes;
      },
      {}, srf_engine::extensions(std::move(player)));
  CHECK(player_ptr->wait_finished(5.0));
  CHECK_EQ(10u, ranges.size());
  for (std::size_t i = 0; i < ranges.size(); ++i) {
    CHECK_NEAR(static_cast<double>(i), ranges[i], 1e-6);  // 순서 그대로
  }
  // 재생된 map은 원래 QoS(latched)로 발행되어, 재생이 끝난 뒤 구독해도 받는다.
  app.context().topics().subscribe<srf_engine::msgs::OccupancyGrid>(
      "map", [&](const srf_engine::msgs::OccupancyGrid& map) { late_maps.push_back(map.header.frame_id); }, srf_engine::QOS_LATCHED);
  CHECK_EQ(1u, late_maps.size());
  std::filesystem::remove(path);
}

SRF_TEST(bag_play_drives_simulated_clock) {
  const std::string path = temp_path("clock.mcap");
  {
    auto clock = std::make_shared<srf_engine::SimulatedTimeSource>(100.0);
    srf_engine::Context::Options context_options;
    context_options.time_source = clock;
    srf::bag::RecorderOptions options;
    options.path = path;
    options.quiet = true;
    srf_engine::App app(nullptr, context_options, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(options)));
    for (int i = 0; i < 3; ++i) {
      clock->set(100.0 + i);
      app.context().topics().publish("tick", srf_engine::msgs::String{std::to_string(i)});
    }
  }
  auto clock = std::make_shared<srf_engine::SimulatedTimeSource>(0.0);
  srf_engine::Context::Options context_options;
  context_options.time_source = clock;
  std::vector<double> seen;
  srf::bag::PlayerOptions options;
  options.path = path;
  options.as_fast_as_possible = true;
  options.drive_clock = true;
  options.quiet = true;
  auto player = std::make_unique<srf::bag::Player>(options);
  auto* player_ptr = player.get();
  srf_engine::App app(
      [&](srf_engine::Context& context) {
        std::vector<std::unique_ptr<srf_engine::Node>> nodes;
        auto node = std::make_unique<srf_engine::Node>(context, "clock_listener");
        node->subscribe<srf_engine::msgs::String>("tick", [&, raw = node.get()](const srf_engine::msgs::String&) { seen.push_back(raw->now()); },
                                           srf_engine::QOS_KEEP_ALL);
        nodes.push_back(std::move(node));
        return nodes;
      },
      context_options, srf_engine::extensions(std::move(player)));
  CHECK(player_ptr->wait_finished(5.0));
  CHECK_EQ(3u, seen.size());
  CHECK_NEAR(100.0, seen[0], 1e-6);  // 노드의 now()가 기록된 시각을 따른다
  CHECK_NEAR(102.0, seen[2], 1e-6);
  std::filesystem::remove(path);
}

SRF_TEST(bag_reader_survives_truncated_file) {
  // 녹화 중 전원이 꺼져 Summary/Footer가 없는 파일도 읽은 데까지는 읽는다.
  const std::string path = temp_path("truncated.mcap");
  {
    srf::bag::Writer writer(path);
    const auto channel = writer.add_channel("scan", "sensor_msgs/LaserScan", {});
    const std::uint8_t data[] = {1, 2, 3, 4};
    for (int i = 0; i < 5; ++i) {
      writer.write(channel, static_cast<std::uint64_t>(i), static_cast<std::uint64_t>(i), data, sizeof(data));
    }
  }
  const auto size = std::filesystem::file_size(path);
  std::filesystem::resize_file(path, size - 120);  // Summary/Footer와 마지막 메시지 일부를 잘라 낸다
  srf::bag::Reader reader(path);
  srf::bag::Message message;
  int count = 0;
  while (reader.next(message)) {
    ++count;
  }
  CHECK(count >= 3);
  std::filesystem::remove(path);
}

SRF_TEST(bag_split_files_repeat_latched_and_compress) {
  const std::string base = temp_path("split.mcap");
  srf::bag::RecorderOptions options;
  options.path = base;
  options.max_duration = 1.0;  // 기록 시각 1초마다 새 파일
  options.compress = srf::bag::zstd_available();
  options.quiet = true;
  auto clock = std::make_shared<srf_engine::SimulatedTimeSource>(0.0);
  srf_engine::Context::Options context_options;
  context_options.time_source = clock;
  std::vector<std::string> files;
  {
    auto recorder = std::make_unique<srf::bag::Recorder>(options);
    auto* recorder_ptr = recorder.get();
    srf_engine::App app(nullptr, context_options, srf_engine::extensions(std::move(recorder)));
    srf_engine::msgs::OccupancyGrid map;
    map.info.width = 1;
    map.info.height = 1;
    map.data = {100};
    app.context().topics().publish("map", map, srf_engine::QOS_LATCHED);
    for (int i = 0; i < 30; ++i) {  // 0.0 ~ 2.9초
      clock->set(0.1 * i);
      app.context().topics().publish("scan", srf_engine::msgs::LaserScan{});
    }
    app.shutdown();
    files = recorder_ptr->files();
  }
  CHECK_EQ(3u, files.size());  // run_0, run_1, run_2
  CHECK(files[1].find("split_1.mcap") != std::string::npos);
  // 나중 파일에도 map(latched)이 맨 앞에 다시 들어 있다.
  for (const auto& file : files) {
    srf::bag::Reader reader(file);
    srf::bag::Message message;
    CHECK(reader.next(message));
    CHECK_EQ(std::string("map"), message.channel->topic);
    CHECK(!reader.skipped_chunks());
  }
  // 여러 파일을 한 시간축으로 재생한다.
  int scans = 0;
  int maps = 0;
  srf::bag::PlayerOptions play;
  play.paths = files;
  play.as_fast_as_possible = true;
  play.quiet = true;
  auto player = std::make_unique<srf::bag::Player>(play);
  auto* player_ptr = player.get();
  srf_engine::App app(
      [&](srf_engine::Context& context) {
        std::vector<std::unique_ptr<srf_engine::Node>> nodes;
        auto node = std::make_unique<srf_engine::Node>(context, "split_listener");
        node->subscribe<srf_engine::msgs::LaserScan>("scan", [&](const srf_engine::msgs::LaserScan&) { ++scans; }, srf_engine::QOS_KEEP_ALL);
        node->subscribe<srf_engine::msgs::OccupancyGrid>("map", [&](const srf_engine::msgs::OccupancyGrid&) { ++maps; }, srf_engine::QOS_KEEP_ALL);
        nodes.push_back(std::move(node));
        return nodes;
      },
      {}, srf_engine::extensions(std::move(player)));
  CHECK(player_ptr->wait_finished(5.0));
  CHECK_EQ(30, scans);
  CHECK_EQ(3, maps);  // 파일마다 하나씩
  for (const auto& file : files) {
    std::filesystem::remove(file);
  }
}

SRF_TEST(bag_leaves_terminal_topics_out_unless_named) {  // 터미널에 친 비밀번호가 "전부 녹화" 에 남지 않는다
  const std::string path = temp_path("terminal.mcap");
  const auto recorded = [&](std::vector<std::string> topics) {
    srf::bag::RecorderOptions options;
    options.path = path;
    options.topics = std::move(topics);
    options.quiet = true;
    {
      srf_engine::App app(nullptr, {}, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(options)));
      app.context().topics().publish("system/terminal/in", srf_engine::msgs::String{"s3cret-typed"});
      app.context().topics().publish("system/terminal/out", srf_engine::msgs::String{"s3cret-shown"});
      app.context().topics().publish("system/state", srf_engine::msgs::String{"ok"});
    }
    std::ifstream in(path, std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(in), {}};
    std::filesystem::remove(path);
    return bytes;
  };
  const std::string all = recorded({});
  CHECK(all.find("system/state") != std::string::npos);
  CHECK(all.find("s3cret") == std::string::npos);
  CHECK(all.find("system/terminal") == std::string::npos);
  CHECK(recorded({"system/terminal/out"}).find("s3cret-shown") != std::string::npos);
}

SRF_TEST(bag_keeps_who_sent_each_message) {
  // 두 노드가 같은 토픽을 낸다: 채널이 갈리고, 이름은 채널 메타데이터에 한 번만
  const std::string path = temp_path("origin.mcap");
  srf::bag::RecorderOptions options;
  options.path = path;
  options.max_duration = 1.0;
  options.quiet = true;
  auto clock = std::make_shared<srf_engine::SimulatedTimeSource>(0.0);
  srf_engine::Context::Options context_options;
  context_options.name = "origin_bag";
  context_options.time_source = clock;
  std::vector<std::string> files;
  std::uint64_t id = 0;
  {
    auto recorder = std::make_unique<srf::bag::Recorder>(options);
    auto* recorder_ptr = recorder.get();
    srf_engine::App app(nullptr, context_options, srf_engine::extensions(std::move(recorder)));
    id = app.context().id();
    srf_engine::Node b(app.context(), "b"), a(app.context(), "a");
    const auto say = [&](double time, srf_engine::Node& node, const char* text) {
      clock->set(time);
      node.publish("state", srf_engine::msgs::String{text}, srf_engine::QOS_LATCHED);
    };
    // 새 파일에 다시 쓰는 차례가 어느 채널이 먼저인지와 상관없도록 두 쪽 다 마지막이 되어 본다
    say(0.1, a, "a1"), say(0.2, b, "b1");
    app.context().topics().publish("plain", srf_engine::msgs::String{"x"});
    say(1.5, a, "a2");  // → 다음 파일: b1, a2
    say(2.6, a, "a3"), say(3.7, b, "b2");  // → 다음 파일: a3, b2
    app.shutdown();
    files = recorder_ptr->files();
  }
  CHECK_EQ(3u, files.size());
  const auto states = [](const std::string& file) {
    std::string out;
    srf::bag::Reader reader(file);
    for (srf::bag::Message message; reader.next(message);) {
      if (message.channel->topic != "state") continue;
      const auto& meta = message.channel->metadata;
      out += meta.at("srf.app") + "/" + meta.at("srf.node") + "/" + meta.at("srf.node_class") + "@" + std::to_string(message.log_time / 100000000ULL) + " ";
    }
    return out;
  };
  const std::string by_a = "origin_bag/a/srf_engine::Node@", by_b = "origin_bag/b/srf_engine::Node@";
  if (files.size() == 3) {
    CHECK_EQ(by_a + "1 " + by_b + "2 " + by_a + "15 ", states(files[0]));
    CHECK_EQ(by_b + "2 " + by_a + "15 " + by_a + "26 " + by_b + "37 ", states(files[1]));
    CHECK_EQ(by_a + "26 " + by_b + "37 ", states(files[2]));
  }
  const auto summary = srf::cli::summarize(files);  // srf bag info -v: 나눈 파일의 같은 발행자는 하나로
  for (const auto& topic : summary.topics) {
    if (topic.topic == "state") {
      CHECK_EQ(2u, topic.origins.size());
      CHECK_EQ(srf_engine::net::app_tag("origin_bag", id), topic.origins[0].app);
      CHECK_EQ(std::string("a"), topic.origins[0].node);
      CHECK_EQ(std::uint64_t{9}, topic.origins[0].count + topic.origins[1].count);
    }
    if (topic.topic == "plain") {  // 노드 없이 낸 것: App 만 안다
      CHECK_EQ(1u, topic.origins.size());
      CHECK_EQ(std::string(), topic.origins[0].node);
      CHECK(!topic.origins[0].app.empty());
    }
  }
  for (const auto& file : files) std::filesystem::remove(file);
}

SRF_TEST(bag_without_origin_metadata_still_reads) {  // 이 칸이 없던 때의 녹화
  const std::string path = temp_path("old.mcap");
  {
    srf::bag::Writer writer(path);
    const auto channel = writer.add_channel("scan", "sensor_msgs/LaserScan", {{"srf.qos.depth", "10"}, {"srf.qos.durability", "volatile"}});
    const std::uint8_t data[1] = {0};
    writer.write(channel, 5, 5, data, 1);
  }
  const auto summary = srf::cli::summarize({path});
  CHECK_EQ(1u, summary.topics.size());
  CHECK_EQ(std::uint64_t{1}, summary.total);
  CHECK(summary.topics[0].origins.size() == 1 && summary.topics[0].origins[0].app.empty());
  std::filesystem::remove(path);
}
