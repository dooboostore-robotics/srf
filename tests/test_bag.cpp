#include <sys/resource.h>
#include <unistd.h>

#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../src/cli/bag/summary.hpp"
#include "../src/cli/common.hpp"
#include "../src/cli/terminal.hpp"
#include "srf_engine/app.hpp"
#include "srf/bag/mcap.hpp"
#include "srf/bag/player.hpp"
#include "srf/bag/recorder.hpp"
#include "srf/bag/rosbag2_interfaces.hpp"
#include "srf_engine/time/time.hpp"
#include "srf_engine/net/topic_codec.hpp"
#include "test_framework.hpp"

namespace {

std::string temp_path(const std::string& name) {
  return (std::filesystem::temp_directory_path() / ("srf_bag_test_" + std::to_string(::getpid()) + "_" + name)).string();  // 앞 시험이 남긴 파일은 덮지 않는다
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

SRF_TEST(bag_records_only_the_chosen_node) {
  const auto recorded = [](const srf_engine::net::AppFilter& from) {
    srf::bag::RecorderOptions options;
    options.path = temp_path("from.mcap");
    std::filesystem::remove(options.path);
    options.from = from, options.quiet = true;
    srf_engine::Context::Options context_options;
    context_options.name = "pak";
    {
      srf_engine::App app(nullptr, context_options, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(options)));
      srf_engine::Node front(app.context(), "front"), rear(app.context(), "rear");
      front.publish("scan", srf_engine::msgs::String{"F"}), rear.publish("scan", srf_engine::msgs::String{"R"});
      app.shutdown();
    }
    std::string out;
    srf::bag::Reader reader(options.path);
    for (srf::bag::Message message; reader.next(message);)
      if (message.channel->topic == "scan") out += message.channel->metadata.at("srf.node") + " ";
    return out;
  };
  CHECK_EQ(std::string("front rear "), recorded({}));
  CHECK_EQ(std::string("front "), recorded({"pak:front"}));
  CHECK_EQ(std::string("rear "), recorded({":/r.*/"}));
  CHECK_EQ(std::string(""), recorded({"pa23:front"}));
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

namespace {

void put(srf::bag::Writer& writer, std::uint16_t channel, double time, const std::string& text) {
  const srf_engine::msgs::String message{text};
  srf_engine::net::RpcWriter out;
  srf_engine::net::find_topic_type(std::type_index(typeid(srf_engine::msgs::String)))->encode(out, &message);
  const auto ns = static_cast<std::uint64_t>(std::llround(time * 10.0)) * 100'000'000U;
  writer.write(channel, ns, ns, out.data.data(), out.data.size());
}

// 100 ~ 110 초: tick 이 1초마다 (0 ~ 10), map 은 101 (old) · 103 (new) · 107 (late), tf_static 은 App 둘이 하나씩
std::string write_ten_seconds(const std::string& name) {
  const std::string path = temp_path(name);
  srf::bag::Writer writer(path);
  const srf::bag::Metadata latched{{"srf.qos.depth", "1"}, {"srf.qos.durability", "transient_local"}};
  auto a = latched, b = latched;
  a["srf.app_id"] = "a";
  b["srf.app_id"] = "b";
  const auto tick = writer.add_channel("tick", "std_msgs/String", {{"srf.qos.depth", "keep_all"}});
  const auto map = writer.add_channel("map", "std_msgs/String", latched);
  const auto left = writer.add_channel("tf_static", "std_msgs/String", a);
  const auto right = writer.add_channel("tf_static", "std_msgs/String", b);
  for (int i = 0; i <= 10; ++i) {
    put(writer, tick, 100.0 + i, std::to_string(i));
    if (i == 0) put(writer, left, 100.1, "left");
    if (i == 0) put(writer, right, 100.2, "right");
    if (i == 1) put(writer, map, 101.0, "old");
    if (i == 3) put(writer, map, 103.0, "new");
    if (i == 7) put(writer, map, 107.0, "late");
  }
  return path;
}

// 재생하는 App 하나와 받은 것 ("토픽=값")
struct Playing {
  explicit Playing(srf::bag::PlayerOptions options, srf_engine::Context::Options context = {}) {
    options.quiet = true;
    auto owned = std::make_unique<srf::bag::Player>(options);
    player = owned.get();
    app = std::make_unique<srf_engine::App>(
        [this](srf_engine::Context& ctx) {
          std::vector<std::unique_ptr<srf_engine::Node>> nodes;
          auto node = std::make_unique<srf_engine::Node>(ctx, "listener");
          for (const char* topic : {"tick", "map", "tf_static"})
            node->subscribe<srf_engine::msgs::String>(topic, [this, topic](const srf_engine::msgs::String& m) {
              const std::lock_guard<std::mutex> lock(mutex);
              got.push_back(std::string(topic) + "=" + m.data);
            }, srf_engine::QOS_KEEP_ALL);
          nodes.push_back(std::move(node));
          return nodes;
        },
        context, srf_engine::extensions(std::move(owned)));
  }
  ~Playing() { app->shutdown(); }
  std::string all() {  // 받은 차례대로
    const std::lock_guard<std::mutex> lock(mutex);
    std::string out;
    for (const auto& item : got) out += (out.empty() ? "" : " ") + item;
    return out;
  }
  void clear() {
    const std::lock_guard<std::mutex> lock(mutex);
    got.clear();
  }
  std::mutex mutex;
  std::vector<std::string> got;
  srf::bag::Player* player = nullptr;
  std::unique_ptr<srf_engine::App> app;
};

bool eventually(const std::function<bool()>& condition) {
  for (int i = 0; i < 300; ++i) {
    if (condition()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return condition();
}

}  // namespace

SRF_TEST(bag_start_offset_publishes_the_last_latched_values_first) {
  srf::bag::PlayerOptions options;
  options.path = write_ten_seconds("offset.mcap");
  options.start_offset = 8.5;
  options.as_fast_as_possible = true;
  Playing playing(options);
  CHECK(playing.player->wait_finished(5.0));
  CHECK_EQ(std::string("tf_static=left tf_static=right map=late tick=9 tick=10"), playing.all());
  std::vector<std::string> late;  // 늦게 온 구독자도 App 마다의 tf_static 을 다 받는다
  playing.app->context().topics().subscribe<srf_engine::msgs::String>("tf_static", [&](const srf_engine::msgs::String& m) { late.push_back(m.data); },
                                                                     srf_engine::QoS{10, srf_engine::Durability::TransientLocal});
  CHECK(eventually([&] { return late.size() == 2; }));
  std::filesystem::remove(options.path);
}

SRF_TEST(bag_summary_knows_length_and_topics) {
  const std::string path = write_ten_seconds("summary.mcap");
  auto summary = srf::bag::summary_of(path);
  CHECK_EQ(std::uint64_t{16}, summary.messages);
  CHECK_EQ(std::size_t{4}, summary.channels.size());
  CHECK_NEAR(100.0, static_cast<double>(summary.start) * 1e-9, 1e-6);
  CHECK_NEAR(110.0, static_cast<double>(summary.end) * 1e-9, 1e-6);
  std::filesystem::resize_file(path, std::filesystem::file_size(path) - 40);  // 요약이 잘린 녹화
  summary = srf::bag::summary_of(path);
  CHECK_EQ(std::uint64_t{16}, summary.messages);
  CHECK_NEAR(110.0, static_cast<double>(summary.end) * 1e-9, 1e-6);
  std::filesystem::remove(path);
}

SRF_TEST(bag_play_paused_steps_seeks_and_stops_the_clock) {
  srf::bag::PlayerOptions options;
  options.path = write_ten_seconds("controls.mcap");
  options.start_paused = true;
  options.drive_clock = true;
  auto clock = std::make_shared<srf_engine::SimulatedTimeSource>(0.0);
  srf_engine::Context::Options context;
  context.time_source = clock;
  Playing playing(options, context);
  auto& player = *playing.player;
  CHECK(eventually([&] { return player.status().state == srf::bag::PlayerState::Paused; }));
  CHECK_EQ(std::string(), playing.all());
  CHECK(player.play_next());
  CHECK(eventually([&] { return playing.all() == "tick=0"; }));

  playing.clear();
  CHECK(player.seek(105.5));  // 앞으로
  CHECK(eventually([&] { return playing.all() == "tf_static=left tf_static=right map=new tick=5"; }));
  CHECK(eventually([&] { return std::abs(clock->now() - 105.5) < 1e-6; }));
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  CHECK_NEAR(105.5, clock->now(), 1e-6);  // 멈춘 동안 시계도 멈춘다
  CHECK_NEAR(105.5, player.status().time, 1e-6);
  CHECK(player.play_next());
  CHECK(eventually([&] { return playing.all() == "tf_static=left tf_static=right map=new tick=5 tick=6"; }));

  CHECK(!player.seek(102.5));  // 시뮬레이션 시계는 되돌릴 수 없다
  CHECK(!player.seek(111.0));
  std::filesystem::remove(options.path);
}

SRF_TEST(bag_play_seeks_back_and_goes_on) {
  srf::bag::PlayerOptions options;
  options.path = write_ten_seconds("back.mcap");
  options.start_paused = true;
  options.start_offset = 8.0;
  Playing playing(options);
  auto& player = *playing.player;
  CHECK(eventually([&] { return playing.all() == "tf_static=left tf_static=right map=late tick=7"; }));
  playing.clear();
  CHECK(player.seek(102.5));  // 뒤로: 그때의 map 은 old 다
  CHECK(eventually([&] { return playing.all() == "tf_static=left tf_static=right map=old tick=2"; }));
  CHECK_NEAR(102.5, player.status().time, 1e-6);
  CHECK(!player.seek(99.0));

  CHECK(player.set_rate(100.0));
  CHECK(!player.set_rate(0.0));
  playing.clear();
  player.resume();
  CHECK(!player.play_next());  // 멈춰 있을 때만
  CHECK(player.wait_finished(5.0));
  CHECK_EQ(std::string("tick=3 map=new tick=4 tick=5 tick=6 tick=7 map=late tick=8 tick=9 tick=10"), playing.all());
  CHECK(!player.seek(105.0));  // 끝났다
  std::filesystem::remove(options.path);
}

SRF_TEST(bag_command_topics) {
  for (const char* topic : {"cmd_vel", "cmd_vel_teleop", "pak/arm_joint_command", "goal_pose", "initialpose", "arm_servo/target", "trajectory_execution_event", "speed_limit", "system/terminal/in", "buzzer/play"})
    if (!srf::bag::is_command(topic, "std_msgs/String")) CHECK_EQ(std::string("command"), std::string(topic));
  for (const char* topic : {"joint_states", "map", "tf", "odom", "scan", "goal_status", "plan", "camera/color/image_raw", "commander", ""})
    if (srf::bag::is_command(topic, "std_msgs/String")) CHECK_EQ(std::string("not a command"), std::string(topic));
  CHECK(srf::bag::is_command("wheels", "geometry_msgs/Twist"));
}

// 멈춘 채 옮기면 토픽마다 그때의 마지막 값이 나온다. 명령은 나오지 않는다 (latched 여도, remap 으로 이름을 바꿔도)
SRF_TEST(bag_play_paused_seek_shows_the_moment_without_commands) {
  srf::bag::PlayerOptions options;
  options.path = temp_path("still.mcap");
  {
    srf::bag::Writer writer(options.path);
    const auto tick = writer.add_channel("tick", "std_msgs/String", {});
    const auto command = writer.add_channel("arm_joint_command", "std_msgs/String", {});
    const auto kept = writer.add_channel("goal_pose", "std_msgs/String", {{"srf.qos.depth", "1"}, {"srf.qos.durability", "transient_local"}});
    const auto tf = writer.add_channel("tf", "tf2_msgs/TFMessage", {});
    for (int i = 0; i <= 10; ++i) {
      put(writer, tick, 100.0 + i, std::to_string(i));
      put(writer, command, 100.0 + i, "go");
      put(writer, kept, 100.0 + i, "there");
      for (const char* child : {"base", "wheel"}) {  // 한 노드가 따로 낸다
        srf_engine::msgs::TFMessage message;
        message.transforms.resize(1);
        message.transforms[0].child_frame_id = child;
        srf_engine::net::RpcWriter out;
        srf_engine::net::find_topic_type("tf2_msgs/TFMessage")->encode(out, &message);
        writer.write(tf, static_cast<std::uint64_t>(100 + i) * 1'000'000'000U, 0, out.data.data(), out.data.size());
      }
    }
  }
  options.remap = {{"arm_joint_command", "map"}};  // 듣는 이름으로
  options.start_paused = true;
  Playing playing(options);
  std::atomic<int> goals{0};
  std::mutex mutex;
  std::string frames;
  auto& topics = playing.app->context().topics();
  const auto goal = topics.subscribe<srf_engine::msgs::String>("goal_pose", [&](const srf_engine::msgs::String&) { ++goals; }, srf_engine::QOS_KEEP_ALL);
  const auto tf = topics.subscribe<srf_engine::msgs::TFMessage>("tf", [&](const srf_engine::msgs::TFMessage& m) {
    const std::lock_guard<std::mutex> lock(mutex);
    frames += m.transforms.at(0).child_frame_id + " ";
  }, srf_engine::QOS_KEEP_ALL);
  CHECK(eventually([&] { return playing.player->status().state == srf::bag::PlayerState::Paused; }));
  CHECK(playing.player->seek(105.5));
  CHECK(eventually([&] { return playing.all() == "tick=5"; }));
  CHECK(playing.player->seek(102.5));
  CHECK(eventually([&] { return playing.all() == "tick=5 tick=2"; }));
  CHECK(eventually([&] { const std::lock_guard<std::mutex> lock(mutex); return frames == "base wheel base wheel "; }));
  CHECK_EQ(0, goals.load());
  std::filesystem::remove(options.path);
}

SRF_TEST(bag_play_recordings_side_by_side) {
  srf::bag::PlayerOptions options;
  const std::string real = temp_path("real.mcap"), sim = temp_path("sim.mcap");
  for (const auto& [path, start] : {std::pair{real, 5000.0}, std::pair{sim, 0.0}}) {  // 서로 다른 시계
    srf::bag::Writer writer(path);
    const auto tick = writer.add_channel("tick", "std_msgs/String", {{"srf.qos.depth", "keep_all"}});
    for (int i = 0; i < 3; ++i) put(writer, tick, start + i, std::to_string(i));
  }
  options.paths = {real, sim};
  options.prefixes = {{sim, "sim/"}};
  options.remap = {{"tick", "map"}};
  options.as_fast_as_possible = true;
  options.start_paused = true;
  Playing playing(options);
  std::mutex mutex;
  std::string other;
  const auto kept = playing.app->context().topics().subscribe<srf_engine::msgs::String>("sim/map", [&](const srf_engine::msgs::String& m) {
    const std::lock_guard<std::mutex> lock(mutex);
    other += m.data;
  }, srf_engine::QOS_KEEP_ALL);
  CHECK_NEAR(2.0, playing.player->status().end - playing.player->status().start, 1e-6);  // 나란히: 길이는 하나의 것
  playing.player->resume();
  CHECK(playing.player->wait_finished(5.0));
  CHECK_EQ(std::string("map=0 map=1 map=2"), playing.all());
  CHECK(eventually([&] { const std::lock_guard<std::mutex> lock(mutex); return other == "012"; }));
  std::filesystem::remove(real);
  std::filesystem::remove(sim);
}

SRF_TEST(bag_play_pause_and_rate_keep_the_timing) {
  srf::bag::PlayerOptions options;
  options.path = write_ten_seconds("timing.mcap");
  options.rate = 20.0;  // 10초 → 0.5초
  options.delay = 0.2;
  const auto start = std::chrono::steady_clock::now();
  const auto passed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
  Playing playing(options);
  CHECK(playing.player->status().state == srf::bag::PlayerState::Waiting);
  CHECK(eventually([&] { return playing.all().find("tick=3") != std::string::npos; }));
  playing.player->pause();
  const auto played = playing.player->played();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK(playing.player->played() <= played + 1);  // 이미 내던 것 하나까지
  playing.player->resume();
  CHECK(playing.player->wait_finished(5.0));
  CHECK(passed() > 0.95 && passed() < 2.0);  // 0.2 + 0.5 + 0.3
  std::filesystem::remove(options.path);
}

SRF_TEST(bag_play_duration_and_loop) {
  srf::bag::PlayerOptions options;
  options.path = write_ten_seconds("duration.mcap");
  options.start_offset = 4.0;
  options.playback_duration = 2.0;
  options.as_fast_as_possible = true;
  {
    Playing playing(options);
    CHECK(playing.player->wait_finished(5.0));
    CHECK_EQ(std::string("tf_static=left tf_static=right map=new tick=4 tick=5 tick=6"), playing.all());
  }
  options.loop = true;
  options.as_fast_as_possible = false;
  options.rate = 50.0;
  Playing playing(options);
  CHECK(eventually([&] { return playing.player->status().loops >= 2; }));
  CHECK(playing.all().rfind("tf_static=left tf_static=right map=new tick=4 tick=5 tick=6 tf_static=left tf_static=right map=new tick=4", 0) == 0);
  std::filesystem::remove(options.path);
}

// 문을 연 재생기에 나중에 붙은 App 이 서비스로 조작하고, 상태와 latched 를 받는다
SRF_TEST(bag_play_as_server_reaches_an_app_that_joins_late) {
  srf::bag::PlayerOptions options;
  options.path = write_ten_seconds("server.mcap");
  options.start_paused = true;
  options.start_offset = 5.0;
  srf_engine::Context::Options server;
  server.network.host = "127.0.0.1";
  server.network.security = false;
  server.network.announce = false;
  Playing playing(options, server);
  CHECK(eventually([&] { return playing.all() == "tf_static=left tf_static=right map=new tick=4"; }));  // 아무도 붙기 전에 다 냈다

  std::mutex mutex;
  std::set<std::string> got;
  std::string status;
  srf_engine::Context::Options client;
  client.network.security = false;
  client.network.add_server("127.0.0.1", playing.app->context().peer_network()->port());
  srf_engine::App viewer(nullptr, client);
  const srf_engine::QoS latched{10, srf_engine::Durability::TransientLocal};
  for (const char* topic : {"tick", "map", "tf_static"})
    viewer.context().topics().subscribe<srf_engine::msgs::String>(topic, [&, topic](const srf_engine::msgs::String& m) {
      const std::lock_guard<std::mutex> lock(mutex);
      got.insert(std::string(topic) + "=" + m.data);
    }, std::string(topic) == "tick" ? srf_engine::QOS_KEEP_ALL : latched);
  viewer.context().topics().subscribe<srf_engine::msgs::String>("rosbag2_player/status", [&](const srf_engine::msgs::String& m) {
    const std::lock_guard<std::mutex> lock(mutex);
    status = m.data;
  }, srf_engine::QOS_LATCHED);
  const auto has = [&](const std::string& item) { const std::lock_guard<std::mutex> lock(mutex); return got.count(item) != 0; };
  CHECK(eventually([&] { return has("map=new") && has("tf_static=left") && has("tf_static=right"); }));
  CHECK(eventually([&] { const std::lock_guard<std::mutex> lock(mutex); return status.find("\"state\":\"paused\"") != std::string::npos; }));

  namespace msgs = srf::bag::rosbag2_interfaces;
  auto& services = viewer.context().services();
  CHECK((services.call<msgs::IsPausedRequest, msgs::IsPausedResponse>("rosbag2_player/is_paused", {}).paused));
  CHECK((services.call<msgs::PlayNextRequest, msgs::PlayNextResponse>("rosbag2_player/play_next", {}).success));
  CHECK(eventually([&] { return has("tick=5"); }));
  CHECK((services.call<msgs::SeekRequest, msgs::SeekResponse>("rosbag2_player/seek", {101.5}).success));
  CHECK(eventually([&] { return has("map=old"); }));
  CHECK((services.call<msgs::SetRateRequest, msgs::SetRateResponse>("rosbag2_player/set_rate", {20.0}).success));
  CHECK_NEAR(20.0, (services.call<msgs::GetRateRequest, msgs::GetRateResponse>("rosbag2_player/get_rate", {}).rate), 1e-9);
  (void)services.call<msgs::TogglePausedRequest, msgs::TogglePausedResponse>("rosbag2_player/toggle_paused", {});
  CHECK(playing.player->wait_finished(5.0));
  CHECK(eventually([&] { return has("tick=10") && has("map=late"); }));
  viewer.shutdown();
  std::filesystem::remove(options.path);
}

// 붙은 로봇의 E-STOP 을 누르면 재생이 멈추고, 풀어도 저절로 이어지지 않는다. 녹화에 든 hardware/e_stop (자기가 낸 것) 에는 멈추지 않는다
SRF_TEST(bag_play_pauses_when_a_robot_e_stop_is_pressed) {
  srf::bag::PlayerOptions options;
  options.path = write_ten_seconds("e_stop.mcap");
  srf_engine::Context::Options server;
  server.network.host = "127.0.0.1";
  server.network.security = false;
  server.network.announce = false;
  Playing playing(options, server);
  playing.app->context().topics().publish("hardware/e_stop", srf_engine::msgs::Bool{true}, srf_engine::QOS_LATCHED);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  CHECK(!playing.player->is_paused());
  srf_engine::Context::Options client;
  client.name = "robot";
  client.network.security = false;
  client.network.add_server("127.0.0.1", playing.app->context().peer_network()->port());
  srf_engine::App robot(nullptr, client);
  robot.context().topics().publish("hardware/e_stop", srf_engine::msgs::Bool{false}, srf_engine::QOS_LATCHED);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK(!playing.player->is_paused());
  robot.context().topics().publish("hardware/e_stop", srf_engine::msgs::Bool{true}, srf_engine::QOS_LATCHED);
  CHECK(eventually([&] { return playing.player->is_paused(); }));
  robot.context().topics().publish("hardware/e_stop", srf_engine::msgs::Bool{false}, srf_engine::QOS_LATCHED);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK(playing.player->is_paused());
  playing.player->resume();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  CHECK(!playing.player->is_paused());
  robot.shutdown();
  std::filesystem::remove(options.path);
}

SRF_TEST(cli_status_line_text) {
  using namespace srf::cli;
  CHECK_EQ(std::string("00:42"), clock_text(42.9));
  CHECK_EQ(std::string("1:02:03"), clock_text(3723.0));
  CHECK_EQ(std::string("1,204"), grouped(1204));
  CHECK_EQ(std::string("999"), grouped(999));
  CHECK_EQ(std::string("[██░░]"), bar_text(0.5, 4));
  CHECK_EQ(6, text_width("한글ab"));
  CHECK_EQ(std::string("Playing  00:42"), fit_line({"Playing", "00:42", "", "| 2 apps: viz"}, 20));
}

// frames: 줄마다 메시지 하나, 영상은 줄 바로 뒤에 원래 바이트. 구간 · 간격은 색인이 있거나 없거나 같다
SRF_TEST(bag_export_frames_keeps_image_bytes_inside_the_asked_range) {
  const std::string path = temp_path("frames.mcap"), cut = temp_path("frames_cut.mcap"), out = temp_path("frames.out");
  {
    srf::bag::Writer writer(path);
    const auto color = writer.add_channel("camera/color", "sensor_msgs/Image", {});
    const auto text = writer.add_channel("note", "std_msgs/String", {});
    for (int i = 0; i < 100; ++i) {
      srf_engine::msgs::Image image;
      image.header.stamp = 99.9 + 0.1 * i;
      image.width = 2, image.height = 1, image.step = 6, image.encoding = "rgb8";
      image.data = {static_cast<std::uint8_t>(i), '\n', '{', 0, 255, '\n'};
      srf_engine::net::RpcWriter body;
      srf_engine::net::find_topic_type(std::type_index(typeid(image)))->encode(body, &image);
      const auto ns = static_cast<std::uint64_t>(1000 + i) * 100'000'000U;
      writer.write(color, ns, ns, body.data.data(), body.data.size());
      put(writer, text, 100.0 + 0.1 * i, std::to_string(i));
    }
  }
  std::filesystem::copy_file(path, cut);
  std::filesystem::resize_file(cut, std::filesystem::file_size(cut) - 200);  // 끊긴 녹화: 색인이 없다
  const auto images = [&](const std::string& file, std::vector<std::string> options) {
    options.insert(options.begin(), {file, "--format", "frames", "-o", out});
    CHECK_EQ(0, srf::cli::bag_export(srf_engine::Args(options)));
    std::ifstream in(out, std::ios::binary);
    std::string line, seen;
    while (std::getline(in, line)) {
      const auto at = line.find(",\"bytes\":");
      if (at == std::string::npos) continue;
      std::string bytes(std::stoul(line.substr(at + 9)), '\0');
      in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
      CHECK_EQ(std::size_t{6}, bytes.size());
      CHECK(bytes[1] == '\n' && bytes[2] == '{' && bytes[3] == '\0' && bytes[4] == '\xff' && bytes[5] == '\n');
      seen += std::to_string(static_cast<unsigned char>(bytes[0])) + " ";
    }
    return seen;
  };
  for (const auto& file : {path, cut}) {
    CHECK_EQ(std::string("51 52 53 "), images(file, {"--start", "105.05", "--end", "105.35"}));
    CHECK_EQ(std::string("0 25 50 75 "), images(file, {"--every", "2.45"}));
  }
  CHECK_EQ(2, srf::cli::bag_export(srf_engine::Args(std::vector<std::string>{path, "--format", "frames", "-o", out, "--start", "-1"})));

  // -o 에 녹화를 잘못 적어도 (다른 이름의 같은 파일이어도) 한 바이트도 안 바뀐다
  const auto bytes_of = [](const std::string& file) { std::ifstream in(file, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
  const std::string before = bytes_of(path);
  std::string other_name = temp_path("frames_link.mcap");
  std::filesystem::remove(other_name);
  std::filesystem::create_symlink(path, other_name);
  for (const auto& target : {path, other_name}) {
    for (const std::string format : {"jsonl", "csv", "foxglove", "frames"}) {
      bool refused = false;
      try { srf::cli::bag_export(srf_engine::Args(std::vector<std::string>{path, "--format", format, "-o", target})); } catch (const std::exception& error) { refused = std::string(error.what()).find("the recording itself") != std::string::npos; }
      CHECK(refused);
    }
  }
  // 읽는 녹화가 아니어도 이미 있는 .mcap 에는 쓰지 않는다 (cut = 남의 녹화)
  const std::string others = bytes_of(cut);
  std::filesystem::remove(other_name);
  other_name = temp_path("frames_link.html");
  std::filesystem::remove(other_name);
  std::filesystem::create_symlink(cut, other_name);
  for (const auto& target : {cut, other_name}) {
    for (const auto& run : {+[](const std::string& from, const std::string& to) { srf::cli::bag_export(srf_engine::Args(std::vector<std::string>{from, "--format", "foxglove", "-o", to})); },
                            +[](const std::string& from, const std::string& to) { srf::cli::bag_report(srf_engine::Args(std::vector<std::string>{from, "-o", to})); }}) {
      bool refused = false;
      try { run(path, target); } catch (const std::exception& error) { refused = std::string(error.what()).find("never written over") != std::string::npos; }
      CHECK(refused);
    }
  }
  CHECK(!others.empty() && bytes_of(cut) == others);
  CHECK(!before.empty() && bytes_of(path) == before);
  // 디스크가 차면 (리눅스의 /dev/full) 다 쓴 척 끝나지 않는다
  if (std::filesystem::exists("/dev/full")) {
    const std::string folder = temp_path("frames_csv");
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    std::filesystem::create_symlink("/dev/full", folder + "/note.csv");
    const auto fails = [](auto run, std::vector<std::string> args) {
      try { return run(srf_engine::Args(args)) != 0; } catch (const std::exception&) { return true; }
    };
    for (const std::string format : {"jsonl", "frames"}) CHECK(fails(srf::cli::bag_export, {path, "--format", format, "-o", "/dev/full"}));
    // .mcap 은 새 파일에만 쓴다: 장치 대신 파일 크기를 막는다
    struct rlimit before_limit{};
    ::getrlimit(RLIMIT_FSIZE, &before_limit);
    const auto handler = std::signal(SIGXFSZ, SIG_IGN);
    const std::string small = temp_path("frames_small.mcap");
    const struct rlimit limit{16, before_limit.rlim_max};
    ::setrlimit(RLIMIT_FSIZE, &limit);
    const bool failed = fails(srf::cli::bag_export, {path, "--format", "foxglove", "-o", small});
    ::setrlimit(RLIMIT_FSIZE, &before_limit);
    std::signal(SIGXFSZ, handler);
    CHECK(failed);
    std::filesystem::remove(small);
    CHECK(fails(srf::cli::bag_export, {path, "--format", "csv", "-o", folder}));
    CHECK(fails(srf::cli::bag_report, {path, "-o", "/dev/full"}));
    std::filesystem::remove_all(folder);
  }
  for (const auto& file : {path, cut, out, other_name}) std::filesystem::remove(file);
}

SRF_TEST(bag_never_writes_over_a_recording) {
  const auto bytes_of = [](const std::string& file) { std::ifstream in(file, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
  const auto refused = [](auto run) {
    try { run(); } catch (const std::exception& error) { return std::string(error.what()).find("not overwritten") != std::string::npos; }
    return false;
  };
  const std::string path = temp_path("keep.mcap"), later = temp_path("keep_3.mcap");
  std::ofstream(path) << "cut off";  // 끊긴 녹화도 녹화다
  const auto record = [&](double max_duration) {
    srf::bag::RecorderOptions options;
    options.path = path;
    options.max_duration = max_duration;
    options.quiet = true;
    srf_engine::App app(nullptr, {}, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(options)));
  };
  CHECK(refused([&] { srf::bag::Writer writer(path); }));
  CHECK(refused([&] { record(0.0); }));
  std::ofstream(later) << "cut off";  // 나누는 녹화가 나중에 닿을 이름
  CHECK(refused([&] { record(1.0); }));
  CHECK(!std::filesystem::exists(temp_path("keep_0.mcap")));
  CHECK_EQ(std::string("cut off"), bytes_of(path));
  CHECK_EQ(std::string("cut off"), bytes_of(later));
  std::filesystem::remove(later);
  record(1.0);
  CHECK(std::filesystem::exists(temp_path("keep_0.mcap")));
  for (const auto& file : {path, temp_path("keep_0.mcap")}) std::filesystem::remove(file);
}
