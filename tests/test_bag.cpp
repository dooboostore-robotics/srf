#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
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

#include "../src/cli/bag/report.hpp"
#include "../src/cli/bag/summary.hpp"
#include "../src/cli/common.hpp"
#include "../src/cli/terminal.hpp"
#include "srf_engine/action/action_client.hpp"
#include "srf_engine/action/action_server.hpp"
#include "srf_engine/time/simulated_time_source.hpp"
#include "srf_engine/app.hpp"
#include "srf/bag/bag_node.hpp"
#include "srf/bag/mcap.hpp"
#include "srf/bag/player.hpp"
#include "srf/bag/recorder.hpp"
#include "srf/bag/rosbag2_interfaces.hpp"
#include "srf_engine/net/rpc.hpp"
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
  CHECK(all.find("system/terminal/in") != std::string::npos);  // 뺐다는 것은 남는다 (srf.withheld)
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
  for (int i = 0; i < 1000; ++i) {  // 바쁜 PC 에서는 3 초로 모자란 적이 있다 (녹화기는 App 의 상황을 1 초마다 묻는다)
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
  CHECK_EQ(std::uint64_t{11}, summary.counts.at(summary.channels[0].id));
  CHECK(summary.complete);
  std::filesystem::resize_file(path, std::filesystem::file_size(path) - 40);  // 요약이 잘린 녹화
  summary = srf::bag::summary_of(path);
  CHECK_EQ(std::uint64_t{16}, summary.messages);
  CHECK_EQ(std::uint64_t{11}, summary.counts.at(summary.channels[0].id));
  CHECK(!summary.complete);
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

// 하나 뒤로 = 그 앞 메시지까지의 화면. 다시 하나 앞으로 가면 같은 메시지가 나온다
SRF_TEST(bag_play_steps_back) {
  srf::bag::PlayerOptions options;
  options.path = write_ten_seconds("step_back.mcap");
  options.start_paused = true;
  options.start_offset = 5.0;
  Playing playing(options);
  auto& player = *playing.player;
  CHECK(eventually([&] { return playing.all() == "tf_static=left tf_static=right map=new tick=4"; }));
  playing.clear();
  CHECK(player.play_next());
  CHECK(eventually([&] { return playing.all() == "tick=5"; }));
  playing.clear();
  CHECK(player.play_previous());
  CHECK(eventually([&] { return playing.all() == "tf_static=left tf_static=right map=new tick=4"; }));
  CHECK(eventually([&] { return std::abs(player.status().time - 104.0) < 1e-6; }));
  playing.clear();
  CHECK(player.play_next());
  CHECK(eventually([&] { return playing.all() == "tick=5"; }));
  // 끝에서도: 멈춰 있으면 끝나지 않고 뒤로 갈 수 있다
  playing.clear();
  CHECK(player.seek(110.0004));  // 상태 토픽의 시각은 ms 로 반올림돼 있다
  CHECK(eventually([&] { return playing.all() == "tf_static=left tf_static=right map=late tick=9"; }));
  playing.clear();
  CHECK(player.play_next());
  CHECK(eventually([&] { return playing.all() == "tick=10"; }));
  CHECK(!player.wait_finished(0.3));
  playing.clear();
  CHECK(player.play_previous());
  CHECK(eventually([&] { return playing.all() == "tf_static=left tf_static=right map=late tick=9"; }));
  for (int i = 0; i < 40; ++i) CHECK(player.play_previous());  // 처음보다 더 뒤로는 없다
  CHECK(eventually([&] { return std::abs(player.status().time - 100.0) < 1e-6; }));
  playing.clear();
  CHECK(player.play_next());
  CHECK(eventually([&] { return playing.all() == "tick=0"; }));
  player.resume();
  CHECK(!player.play_previous());  // 멈춰 있을 때만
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

// 녹화 속 로봇이 낸 E-STOP 은 그 로봇의 것으로 나가지만, 지금 누른 것이 아니니 재생은 끝까지 간다
SRF_TEST(bag_play_goes_on_through_a_recorded_e_stop) {
  srf::bag::PlayerOptions options;
  options.path = temp_path("recorded_e_stop.mcap");
  std::filesystem::remove(options.path);
  {
    srf::bag::Writer writer(options.path);
    const auto tick = writer.add_channel("tick", "std_msgs/String", {});
    const auto stop = writer.add_channel("hardware/e_stop", "std_msgs/Bool", {{"srf.app", "robot"}, {"srf.app_id", "00000000000000ab"}});
    const srf_engine::msgs::Bool on{true};
    srf_engine::net::RpcWriter out;
    srf_engine::net::find_topic_type("std_msgs/Bool")->encode(out, &on);
    put(writer, tick, 100.0, "first");
    writer.write(stop, 100'200'000'000ULL, 100'200'000'000ULL, out.data.data(), out.data.size());
    put(writer, tick, 101.0, "last");
  }
  Playing playing(options);
  std::atomic<int> heard{0};
  playing.app->context().topics().subscribe<srf_engine::msgs::Bool>("hardware/e_stop", [&](const srf_engine::msgs::Bool&) { ++heard; });
  CHECK(playing.player->wait_finished(5.0));
  CHECK(!playing.player->is_paused());
  CHECK_EQ(std::string("tick=first tick=last"), playing.all());
  CHECK_EQ(1, heard.load());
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

namespace {

template <class Message>
void put_as(srf::bag::Writer& writer, std::uint16_t channel, double time, const Message& message) {
  srf_engine::net::RpcWriter out;
  srf_engine::net::find_topic_type(std::type_index(typeid(Message)))->encode(out, &message);
  const auto ns = static_cast<std::uint64_t>(std::llround(time * 1e9));
  writer.write(channel, ns, ns, out.data.data(), out.data.size());
}

bool mentions(const srf::cli::Report& report, const std::string& text) {
  return std::any_of(report.findings.begin(), report.findings.end(), [&](const auto& finding) { return finding.find(text) != std::string::npos; });
}

}  // namespace

SRF_TEST(bag_report_tells_gaps_from_bursts) {
  const std::string path = temp_path("gaps.mcap");
  {
    srf::bag::Writer writer(path);
    const auto diagnostics = writer.add_channel("diagnostics", "diagnostic_msgs/DiagnosticArray", {});
    const auto imu = writer.add_channel("imu", "sensor_msgs/Imu", {});
    const auto command = writer.add_channel("cmd_vel", "geometry_msgs/Twist", {});
    for (int second = 0; second < 30; ++second) {
      for (int node = 0; node < 8; ++node) put_as(writer, diagnostics, 100.0 + second + 0.002 * node, srf_engine::msgs::DiagnosticArray{});  // 노드 여덟이 1초마다 한꺼번에
      for (int i = 0; i < 50; ++i) {
        const double time = 100.0 + second + 0.02 * i;
        if (second >= 10 && second < 13) continue;  // 진짜 끊김 3초
        srf_engine::msgs::Imu message;
        message.header.stamp = second == 20 && i == 0 ? time - 5.0 : time;  // 거꾸로 간 시각 한 번
        message.linear_acceleration.z = 9.81;
        put_as(writer, imu, time, message);
        if (second < 3 || second > 25) put_as(writer, command, time, srf_engine::msgs::Twist{});  // 명령은 필요할 때만
      }
    }
  }
  const auto summary = srf::cli::summarize({path});
  CHECK_EQ(0LL, summary.topics[0].long_gaps);
  CHECK_EQ(1LL, summary.topics[1].long_gaps);
  CHECK_NEAR(3.02, static_cast<double>(summary.topics[1].max_gap) * 1e-9, 1e-3);
  CHECK_EQ(1LL, summary.topics[1].stamp_backwards);
  const auto report = srf::cli::make_report(summary);
  CHECK(mentions(report, "imu: nothing for 3.02 s at 00:09"));
  CHECK(mentions(report, "imu: time goes back"));
  CHECK(!mentions(report, "diagnostics") && !mentions(report, "cmd_vel"));
  std::filesystem::remove(path);
}

SRF_TEST(bag_report_measures_movement_and_depth) {
  const std::string path = temp_path("measure.mcap");
  {
    srf::bag::Writer writer(path);
    const auto odom = writer.add_channel("odom", "nav_msgs/Odometry", {});
    const auto command = writer.add_channel("cmd_vel", "geometry_msgs/Twist", {});
    const auto depth = writer.add_channel("camera/depth", "sensor_msgs/Image", {});
    double x = 0.0;
    for (int i = 0; i < 400; ++i) {  // 20 Hz: 5초 서 있고, 10초 0.5 m/s, 5초 서 있는다. 실제는 명령보다 0.2초 늦다
      const double time = 100.0 + 0.05 * i;
      srf_engine::msgs::Twist twist;
      twist.linear.x = i >= 100 && i < 300 ? 0.5 : 0.0;
      put_as(writer, command, time, twist);
      srf_engine::msgs::Odometry message;
      message.header.stamp = time;
      message.twist.twist.linear.x = i >= 104 && i < 304 ? 0.5 : 0.0;
      x += 0.05 * message.twist.twist.linear.x;
      message.pose.pose.position.x = x + (i >= 350 ? 2.0 : 0.0);  // 한 번에 2 m 튄다
      put_as(writer, odom, time, message);
      if (i == 200) continue;  // 빠진 한 장
      srf_engine::msgs::Image image;
      image.header.stamp = time;
      image.width = 4, image.height = 1, image.step = 8, image.encoding = "16UC1";
      image.data = {0, 0, 0, 0, 1, 0, 0, 1};  // 넷 중 둘이 비었다 (256 mm 은 비지 않았다)
      put_as(writer, depth, time, image);
    }
  }
  const auto summary = srf::cli::summarize({path});
  CHECK_EQ(std::size_t{1}, summary.odoms.size());
  CHECK_NEAR(5.0, summary.odoms[0].distance, 0.05);
  CHECK_NEAR(0.5, summary.odoms[0].max_speed, 0.02);
  CHECK_EQ(1, summary.odoms[0].jumps);
  CHECK_NEAR(2.0, summary.odoms[0].max_jump, 0.01);
  CHECK(summary.odoms[0].stops >= 2);
  CHECK_EQ(std::size_t{1}, summary.follows.size());
  if (!summary.follows.empty()) CHECK_NEAR(0.2, summary.follows[0].delay, 0.05);
  CHECK_EQ(std::size_t{1}, summary.images.size());
  CHECK_EQ(std::uint64_t{1}, summary.images[0].missing);
  CHECK_NEAR(0.5, summary.images[0].empty.value_or(0.0), 1e-9);
  const auto report = srf::cli::make_report(summary);
  CHECK(mentions(report, "odom: jumps by up to 2.00 m"));
  CHECK(mentions(report, "50.0% of the depth is empty"));
  const auto page = srf::cli::report_html(summary, report);
  CHECK(page.find("x (m)") != std::string::npos && page.find("http://www.w3.org/2000/svg") != std::string::npos && page.find("src=") == std::string::npos);
  std::filesystem::remove(path);
}

SRF_TEST(bag_report_writes_a_page_only_when_asked) {
  const auto folder = std::filesystem::path(temp_path("report"));
  std::filesystem::create_directories(folder);
  const auto before = std::filesystem::current_path();
  const std::string path = write_ten_seconds("page.mcap");
  std::filesystem::current_path(folder);
  const auto run = [&](std::vector<std::string> words) { return srf::cli::bag_report(srf_engine::Args(words, srf::cli::kFlags, "srf")); };
  CHECK_EQ(0, run({path}));
  CHECK(std::filesystem::is_empty(folder));  // -o 가 없으면 아무 파일도 쓰지 않는다
  CHECK_EQ(0, run({path, "-o", "page.html"}));
  CHECK(std::filesystem::exists(folder / "page.html"));
  bool refused = false;  // 녹화를 -o 에 잘못 적어도 덮어쓰지 않는다
  const auto size = std::filesystem::file_size(path);
  try {
    run({path, "-o", path});
  } catch (const std::exception&) {
    refused = true;
  }
  CHECK(refused && std::filesystem::file_size(path) == size);
  std::string message;
  try {
    run({"no-such-file.mcap"});
  } catch (const std::exception& error) {
    message = error.what();
  }
  CHECK(message.find("cannot open the file") != std::string::npos);
  std::filesystem::current_path(before);
  std::filesystem::remove_all(folder);
  std::filesystem::remove(path);
}

SRF_TEST(bag_compare_shows_what_only_one_has) {
  const std::string a = write_ten_seconds("a.mcap"), b = temp_path("b.mcap");
  {
    srf::bag::Writer writer(b);
    put(writer, writer.add_channel("tick", "std_msgs/String", {}), 100.0, "x");
  }
  const auto table = srf::cli::compare(srf::cli::summarize({a}), srf::cli::summarize({b}));
  const auto row = [&](const std::string& name) {
    for (const auto& r : table.rows)
      if (r.cells[0] == name) return r.cells;
    return std::vector<std::string>(3);
  };
  CHECK_EQ(std::string("-"), row("map")[2]);
  CHECK(row("tick")[1] != "-" && row("tick")[2] != "-");
  std::filesystem::remove(a);
  std::filesystem::remove(b);
}

// 전원이 끊긴 것과 같다: 녹화하는 프로그램을 SIGKILL 로 죽인다. 토픽 하나가 0.05초마다 짧은 글을 낼 뿐이라 청크 (1 MB) 는 끝까지 안 찬다
SRF_TEST(bag_killed_while_recording_loses_only_the_last_second) {
  for (const bool compress : {false, true}) {
    if (compress && !srf::bag::zstd_available()) continue;
    const std::string path = temp_path("killed.mcap");
    int pipe_ends[2];
    CHECK_EQ(0, ::pipe(pipe_ends));
    const pid_t child = ::fork();
    if (child == 0) {
      srf::bag::RecorderOptions options;
      options.path = path;
      options.quiet = true;
      options.compress = compress;
      srf_engine::App app(nullptr, {}, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(options)));
      for (std::uint8_t i = 0;; ++i) {
        app.context().topics().publish("quiet", srf_engine::msgs::String{std::to_string(i)}, srf_engine::QOS_DEFAULT);
        if (::write(pipe_ends[1], &i, 1) != 1) _exit(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
    }
    std::uint8_t sent = 0;
    while (sent < 70 && ::read(pipe_ends[0], &sent, 1) == 1) {
    }
    ::kill(child, SIGKILL);
    ::waitpid(child, nullptr, 0);
    ::close(pipe_ends[0]);
    ::close(pipe_ends[1]);
    const auto summary = srf::bag::summary_of(path);
    CHECK(!summary.complete && summary.synced);
    CHECK(summary.messages >= 70 - 30);  // 1초 = 20개, 느린 PC 의 몫으로 10개 더
    CHECK(mentions(srf::cli::make_report(srf::cli::summarize({path})), "about the last second is missing"));
    std::filesystem::remove(path);
  }
}

// 아무 데서나 잘려도 읽힌다: 읽은 것은 모두 원래의 앞부분이고, 많이 남을수록 많이 읽힌다
SRF_TEST(bag_cut_anywhere_reads_up_to_the_cut) {
  for (const auto compression : {srf::bag::Compression::None, srf::bag::Compression::Zstd}) {
    if (compression == srf::bag::Compression::Zstd && !srf::bag::zstd_available()) continue;
    const std::string path = temp_path("whole.mcap"), cut = temp_path("cut.mcap");
    {
      srf::bag::Writer writer(path, compression);
      const auto channel = writer.add_channel("tick", "std_msgs/String", {});
      for (int i = 0; i < 200; ++i) {
        put(writer, channel, 100.0 + 0.1 * i, std::to_string(i));
        if (i % 10 == 9) writer.sync();
      }
    }
    std::ifstream in(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});
    std::uint64_t before = 0;
    for (std::size_t size = 0; size < bytes.size(); size += 7) {
      std::ofstream(cut, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(size));
      std::uint64_t count = 0;
      try {
        srf::bag::Reader reader(cut);
        for (srf::bag::Message message; reader.next(message); ++count) CHECK_EQ(1000 + count, message.log_time / 100'000'000U);
        const auto summary = srf::bag::summary_of(cut);
        CHECK_EQ(count, summary.messages);
        CHECK(!summary.complete);
      } catch (const std::exception&) {
        CHECK(size < 8);  // 첫 8 바이트도 없으면 MCAP 이 아니다
      }
      CHECK(count >= before);
      before = count;
    }
    CHECK_EQ(std::uint64_t{200}, before);
    std::filesystem::remove(path);
    std::filesystem::remove(cut);
  }
}

namespace {
std::string bytes_of(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}
srf_engine::msgs::ServiceEvent event_of(const srf::bag::Message& message) {
  return *static_cast<const srf_engine::msgs::ServiceEvent*>(srf_engine::net::find_topic_type("srf_msgs/ServiceEvent")->decode(message.data.data(), message.data.size()).get());
}
using Text = srf_engine::msgs::String;
void register_count_action() {
  const auto encode = [](const std::any& value) { const auto& s = std::any_cast<const Text&>(value).data; return std::vector<std::uint8_t>(s.begin(), s.end()); };
  const auto decode = [](const std::uint8_t* data, std::size_t size) { return std::any(Text{std::string(data, data + size)}); };
  for (const char* name : {"count", "sign_in"}) srf_engine::net::register_action_codec({name, encode, decode, encode, decode, encode, decode});
}
// 비밀이 오가는 로봇: 로그인 서비스, 비밀 파라미터, 액션 하나
struct SecretNode : srf_engine::Node {
  explicit SecretNode(srf_engine::Context& context)
      : Node(context, "secret_node"), count_(*this, "count", [](srf_engine::ServerGoalHandle<Text, Text>& handle) {
          handle.publish_feedback(Text{"feedback-1"});
          return Text{"result-" + handle.goal().data};
        }),
        sign_in_(*this, "sign_in", [](srf_engine::ServerGoalHandle<Text, Text>& handle) {
          handle.publish_feedback(Text{"checking " + handle.goal().data});
          return Text{"welcome " + handle.goal().data};
        }, {}, 1, srf_engine::ServiceIntrospection::Metadata) {
    declare_parameter<std::string>("api_token", "param-7731");
    declare_parameter<double>("speed", 0.25);
    create_service<Text, Text>("login", [](const Text& request) { return Text{"welcome " + request.data}; }, srf_engine::ServiceIntrospection::Metadata);
    create_service<Text, Text>("mode", [this](const Text& request) -> Text {
      ++called;
      if (request.data == "bad") throw std::runtime_error("no such mode");
      return {"mode is " + request.data};
    });
  }
  std::atomic<int> called{0};

 private:
  srf_engine::ActionServer<Text, Text, Text> count_, sign_in_;
};
}  // namespace

// 재생이 서면 (멈춤 · 끝 · 닫힘) 로봇도 서게 속도 0 을 낸다. 이번에 속도를 내지 않았으면 아무것도 내지 않는다
SRF_TEST(bag_play_stops_the_robot_when_it_stops) {
  const auto write = [](const std::string& name, const std::vector<double>& speeds) {
    const std::string path = temp_path(name);
    srf::bag::Writer writer(path);
    const auto cmd = writer.add_channel("cmd_vel", "geometry_msgs/Twist", {});
    const auto tick = writer.add_channel("tick", "std_msgs/String", {});
    for (std::size_t i = 0; i < speeds.size(); ++i) {
      srf_engine::msgs::Twist twist;
      twist.linear.x = speeds[i];
      srf_engine::net::RpcWriter out;
      srf_engine::net::find_topic_type("geometry_msgs/Twist")->encode(out, &twist);
      const auto at = 100'000'000'000ULL + i * 10'000'000ULL;
      writer.write(cmd, at, at, out.data.data(), out.data.size());
    }
    put(writer, tick, 130.0, "end");
    return path;
  };
  const auto play = [](const std::string& path, std::vector<std::string> topics, const std::function<void(srf::bag::Player&, const std::function<std::string()>&)>& act) {
    std::mutex mutex;
    std::string got;
    srf::bag::PlayerOptions options;
    options.path = path;
    options.topics = std::move(topics);
    options.quiet = true;
    auto owned = std::make_unique<srf::bag::Player>(options);
    auto& player = *owned;
    std::shared_ptr<void> keep;
    {
      srf_engine::App app([&](srf_engine::Context& context) {
        keep = context.topics().subscribe<srf_engine::msgs::Twist>("cmd_vel", [&](const srf_engine::msgs::Twist& t) {
          const std::lock_guard<std::mutex> lock(mutex);
          got += t.linear.x == 0.0 ? "0 " : "go ";
        }, srf_engine::QOS_KEEP_ALL).base();
        return std::vector<std::unique_ptr<srf_engine::Node>>{};
      }, {}, srf_engine::extensions(std::move(owned)));
      act(player, [&] { const std::lock_guard<std::mutex> lock(mutex); return got; });
    }
    return got;
  };
  const std::string going = write("going.mcap", {0.2, 0.2}), stopped = write("stopped.mcap", {0.2, 0.0});
  CHECK_EQ(std::string("go go 0 "), play(going, {}, [](auto& player, const auto& got) {  // 멈춤
    CHECK(eventually([&] { return got() == "go go "; }));
    player.pause();
    CHECK(eventually([&] { return got() == "go go 0 "; }));
  }));
  CHECK_EQ(std::string("go go 0 "), play(going, {"cmd_vel"}, [](auto& player, const auto&) { CHECK(player.wait_finished(5.0)); }));  // 끝
  CHECK_EQ(std::string("go 0 "), play(stopped, {"cmd_vel"}, [](auto& player, const auto&) { CHECK(player.wait_finished(5.0)); }));  // 녹화가 이미 세웠다
  CHECK_EQ(std::string(), play(going, {"tick"}, [](auto& player, const auto&) { player.pause(); }));  // 속도를 내지 않았다
  std::filesystem::remove(going);
  std::filesystem::remove(stopped);
}

// 서비스 · 액션 · 파라미터 · App 까지 다 담는다. 비밀이라고 선언한 것은 불렸다는 것만
SRF_TEST(bag_records_calls_goals_and_the_situation_without_secrets) {
  register_count_action();
  const std::string path = temp_path("calls.mcap");
  {
    srf::bag::RecorderOptions options;
    options.path = path;
    options.quiet = true;
    srf_engine::Context::Options app_options;
    app_options.name = "robot";
    srf_engine::App app([](srf_engine::Context& context) {
      std::vector<std::unique_ptr<srf_engine::Node>> nodes;
      nodes.push_back(std::make_unique<SecretNode>(context));
      return nodes;
    }, app_options, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(options)));
    auto& context = app.context();
    CHECK_EQ(std::string("welcome hunter2-5519"), (context.services().call<Text, Text>("login", {"hunter2-5519"}).data));
    (void)context.services().call<Text, Text>("mode", {"slow"});
    try { (void)context.services().call<Text, Text>("mode", {"bad"}); } catch (const std::runtime_error&) {}
    context.parameters().set("secret_node", "api_token", std::string("param-9942"));
    context.parameters().set("secret_node", "speed", 0.5);
    srf_engine::ActionClient<Text, Text, Text> client(context, "count");
    CHECK(client.send_goal(Text{"ten"})->result(5.0).status == srf_engine::GoalStatus::Succeeded);
    srf_engine::ActionClient<Text, Text, Text> sign_in(context, "sign_in");
    CHECK(sign_in.send_goal(Text{"goal-4471"})->result(5.0).status == srf_engine::GoalStatus::Succeeded);
    CHECK(eventually([&] { return bytes_of(path).find("srf.node/") != std::string::npos && bytes_of(path).find("param.speed") != std::string::npos; }));  // 끝맺기 전에 이미 디스크에 있다
  }
  const std::string bytes = bytes_of(path);
  for (const char* secret : {"hunter2-5519", "param-7731", "param-9942", "goal-4471"}) CHECK(bytes.find(secret) == std::string::npos);

  std::map<std::string, std::vector<srf_engine::msgs::ServiceEvent>> events;
  std::map<std::string, int> counts;
  srf::bag::Reader reader(path);
  srf::bag::Message message;
  while (reader.next(message)) {
    ++counts[message.channel->topic];
    if (message.channel->type == "srf_msgs/ServiceEvent") events[message.channel->topic].push_back(event_of(message));
  }
  using Event = srf_engine::msgs::ServiceEvent;
  CHECK_EQ(4u, events["mode/_service_event"].size());
  CHECK(events["mode/_service_event"][0].contents == Event::INCLUDED && !events["mode/_service_event"][0].data.empty());
  CHECK_EQ(std::string("no such mode"), events["mode/_service_event"][3].error);
  CHECK_EQ(2u, events["login/_service_event"].size());
  CHECK(events["login/_service_event"][0].contents == Event::WITHHELD && events["login/_service_event"][0].data.empty());
  CHECK_EQ(2u, events["count/send_goal/_service_event"].size());
  CHECK(counts["count/_action/event"] >= 2);  // feedback · 결과
  CHECK_EQ(2, counts["sign_in/_action/event"]);  // 있었다는 것은 남는다
  CHECK(counts["secret_node/list_parameters/_service_event"] == 0);  // 녹화기가 물은 것은 담지 않는다
  const auto summary = srf::bag::summary_of(path);
  bool app = false, node = false;
  for (const auto& [name, values] : summary.metadata) {
    if (name.starts_with("srf.app/")) app = values.at("name") == "robot";
    if (name.starts_with("srf.node/") && name.ends_with("/secret_node")) node = values.at("param.speed").starts_with("0.") && values.at("param.api_token") == srf_engine::kHiddenParam;
  }
  CHECK(app && node);
  srf::cli::Missing missing;
  missing.add(summary.metadata);  // srf bag info · report 가 이 글을 보인다
  const auto lines = missing.lines();
  CHECK(std::ranges::any_of(lines, [](const auto& line) { return line.find("login, ") != std::string::npos && line.find("sign_in, sign_in/send_goal") != std::string::npos; }));

  const auto report = srf::cli::summarize({path});
  CHECK_EQ(2u, report.calls.at("mode").calls);
  CHECK_EQ(1u, report.calls.at("mode").failed);
  CHECK(report.calls.at("login").withheld);
  CHECK_EQ(1u, report.apps.size());
  CHECK_EQ(1u, report.apps.begin()->second.nodes);

  // 재생: 이벤트로 보일 뿐 아무도 다시 불리지 않는다
  srf::bag::PlayerOptions play;
  play.path = path;
  play.as_fast_as_possible = true;
  play.quiet = true;
  auto owned = std::make_unique<srf::bag::Player>(play);
  auto& player = *owned;
  std::atomic<int> shown{0}, results{0};
  SecretNode* robot = nullptr;
  std::vector<std::shared_ptr<void>> keep;
  srf_engine::App app_again([&](srf_engine::Context& context) {
    std::vector<std::unique_ptr<srf_engine::Node>> nodes;
    auto secret = std::make_unique<SecretNode>(context);
    robot = secret.get();
    nodes.push_back(std::move(secret));
    keep.push_back(context.topics().subscribe<Event>("mode/_service_event", [&](const Event&) { ++shown; }, srf_engine::QOS_KEEP_ALL).base());
    keep.push_back(context.topics().subscribe<srf_engine::ActionEvent>("count/_action/event", [&](const srf_engine::ActionEvent& e) {
      if (e.has_result && std::any_cast<const Text&>(e.result).data == "result-ten") ++results;
    }, srf_engine::QOS_KEEP_ALL).base());
    return nodes;
  }, {}, srf_engine::extensions(std::move(owned)));
  CHECK(player.wait_finished(10.0));
  CHECK(eventually([&] { return shown.load() == 4 && results.load() == 1; }));
  CHECK_EQ(0, robot->called.load());
  app_again.shutdown();
  std::filesystem::remove(path);
}

// 노드가 뜨는 데 오래 걸려도 (녹화기가 먼저 물어도) 나중에 선언한 파라미터가 담기고, 비밀은 빠진다
struct SlowNode : srf_engine::Node {
  explicit SlowNode(srf_engine::Context& context) : Node(context, "slow_node") {
    std::this_thread::sleep_for(std::chrono::milliseconds(2500));
    declare_parameter<std::string>("api_token", "param-7731");
    declare_parameter<double>("speed", 0.25);
  }
};
SRF_TEST(bag_a_node_that_starts_slowly_is_recorded_whole) {
  const std::string path = temp_path("slow.mcap");
  {
    srf::bag::RecorderOptions options;
    options.path = path;
    options.quiet = true;
    srf_engine::App app([](srf_engine::Context& context) {
      std::vector<std::unique_ptr<srf_engine::Node>> nodes;
      nodes.push_back(std::make_unique<SlowNode>(context));
      return nodes;
    }, {}, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(options)));
    CHECK(eventually([&] { return bytes_of(path).find("param.speed") != std::string::npos; }));
  }
  srf::bag::Reader reader(path);
  srf::bag::Message message;
  while (reader.next(message))
    if (std::string(message.data.begin(), message.data.end()).find("param-7731") != std::string::npos) srftest::fail(__FILE__, __LINE__, "a secret in " + message.channel->topic);
  for (const auto& [name, values] : srf::bag::summary_of(path).metadata)
    for (const auto& [key, value] : values) if (value.find("param-7731") != std::string::npos) srftest::fail(__FILE__, __LINE__, "a secret in " + name + " " + key);
  std::filesystem::remove(path);
}

// 보안을 켠 로봇: 목록에 있는 녹화기는 서비스 이벤트까지 내용째 담고, 목록에 없는 녹화기에는 아무것도 없다
SRF_TEST(bag_records_calls_of_a_secured_robot_only_when_listed) {
  namespace net = srf_engine::net;
  const std::string robot_key = net::new_secret_key(), listed_key = net::new_secret_key(), other_key = net::new_secret_key();
  srf_engine::Context::Options options;
  options.name = "robot";
  options.network.host = "127.0.0.1";
  options.network.announce = false;
  options.network.security = true;
  options.network.secret_key = robot_key;
  options.network.clients = {{{"/.*/"}, {net::public_key_of(listed_key)}}};
  srf_engine::Context robot(options);
  auto echo = robot.services().create_service<Text, Text>("echo", [](const Text& text) { return text; });
  const std::string listed = temp_path("listed.mcap"), other = temp_path("other.mcap");
  {
    std::vector<std::unique_ptr<srf_engine::App>> recorders;
    std::vector<srf::bag::Recorder*> follow;
    for (const auto& [path, key] : {std::pair{listed, listed_key}, std::pair{other, other_key}}) {
      srf_engine::Context::Options there;
      there.name = "recorder";
      there.network.announce = false;
      there.network.security = true;
      there.network.secret_key = key;
      there.network.trust_known_apps = true;  // srf bag record 와 같게
      there.network.add_server("127.0.0.1", robot.peer_network()->port(), net::public_key_of(robot_key));
      srf::bag::RecorderOptions record;
      record.path = path;
      record.quiet = true;
      auto recorder = std::make_unique<srf::bag::Recorder>(record);
      follow.push_back(recorder.get());
      recorders.push_back(std::make_unique<srf_engine::App>(nullptr, there, srf_engine::extensions(std::move(recorder))));
    }
    CHECK(eventually([&] { for (auto* recorder : follow) recorder->follow(); return robot.topics().subscription_count("echo/_service_event") == 1; }));
    for (int i = 0; i < 3; ++i) (void)robot.services().call<Text, Text>("echo", {"inside-5519"});
    CHECK(eventually([&] { return bytes_of(listed).find("inside-5519") != std::string::npos; }));
  }
  std::size_t events = 0;
  srf::bag::Reader reader(listed);
  srf::bag::Message message;
  while (reader.next(message)) if (message.channel->topic == "echo/_service_event") events += event_of(message).contents == srf_engine::msgs::ServiceEvent::INCLUDED ? 1 : 0;
  CHECK_EQ(6u, events);
  const std::string nothing = bytes_of(other);
  CHECK(nothing.find("inside-5519") == std::string::npos && nothing.find("echo") == std::string::npos);
  for (const auto& path : {listed, other}) std::filesystem::remove(path);
}

// 화면이 부르는 서비스로 녹화하고, 고르고, 연다. 정한 폴더 밖은 어떤 길로도 못 연다
SRF_TEST(bag_node_records_lists_and_opens_only_its_folder) {
  using srf_engine::Json;
  const std::filesystem::path root = temp_path("node"), folder = root / "bags";
  std::filesystem::create_directories(folder);
  { srf::bag::Writer outside((root / "outside.mcap").string()); }
  std::filesystem::create_symlink(root / "outside.mcap", folder / "link.mcap");
  {
    srf::bag::Writer writer((folder / "drive.mcap").string());
    std::uint64_t at = 100'000'000'000ULL;
    for (const auto& [topic, type] : {std::pair{"cmd_vel", "geometry_msgs/Twist"}, std::pair{"goal_pose", "geometry_msgs/PoseStamped"}, std::pair{"arm_joint_command", "sensor_msgs/JointState"}, std::pair{"odom", "nav_msgs/Odometry"}, std::pair{"mystery", "my_msgs/Unknown"}}) {
      const auto channel = writer.add_channel(topic, type, {});
      const std::uint8_t byte = 0;
      writer.write(channel, at, at, &byte, 1);
      at += 1'000'000'000ULL;
    }
  }
  srf_engine::Context context;
  srf::bag::BagNode node(context, {folder.string()});
  const auto call = [&](const std::string& service, const std::string& request = "{}") { return *Json::parse(context.services().call<Text, Text>(service, {request}).data); };

  const auto files = call("bag/list")["files"].as_array();
  CHECK_EQ(1u, files.size());  // 밖을 가리키는 링크는 안 보인다
  CHECK_EQ(std::string("drive.mcap"), files[0]["name"].as_string());
  CHECK_NEAR(4.0, files[0]["duration"].as_double(), 1e-6);
  for (const char* file : {"../outside.mcap", "link.mcap", "", "nothing.mcap", "/etc/passwd"}) {
    Json request = Json::object();
    request["file"] = file;
    CHECK(!call("bag/open", request.dump())["ok"].as_bool(true));
    CHECK(!call("bag/inspect", request.dump())["ok"].as_bool(true));
  }
  const auto drive = call("bag/inspect", R"({"file":"drive.mcap"})");
  CHECK_EQ(std::string("cmd_vel"), drive["wheels"].as_array().at(0).as_string());
  CHECK_EQ(std::string("goal_pose"), drive["goals"].as_array().at(0).as_string());
  CHECK_EQ(std::string("arm_joint_command"), drive["arm"].as_array().at(0).as_string());
  CHECK_EQ(5u, drive["topics"].as_array().size());

  const auto first = call("bag/record");
  CHECK(first["ok"].as_bool());
  CHECK(!call("bag/record")["ok"].as_bool(true));  // 하나만
  context.topics().publish("tick", Text{"recorded"});
  const std::string made = call("bag/stop_record")["file"].as_string();
  CHECK_EQ(first["file"].as_string(), made);
  CHECK(!call("bag/stop_record")["ok"].as_bool(true));
  CHECK(bytes_of((folder / made).string()).find("recorded") != std::string::npos);

  std::atomic<int> ticks{0};
  const auto heard = context.topics().subscribe<Text>("tick", [&](const Text&) { ++ticks; }, srf_engine::QOS_KEEP_ALL);
  Json open = Json::object();
  open["file"] = made;
  open["only_here"] = true;
  CHECK(call("bag/open", open.dump())["ok"].as_bool());
  CHECK(eventually([&] { return ticks.load() == 1; }));
  CHECK(context.services().has_service("rosbag2_player/seek"));
  CHECK(call("bag/close")["ok"].as_bool());
  CHECK(!context.services().has_service("rosbag2_player/seek"));
  std::filesystem::remove_all(root);
}

// 다른 App 의 서비스와 액션도: srf bag record 가 하는 것
SRF_TEST(bag_records_the_calls_of_another_app) {
  register_count_action();
  const std::string path = temp_path("remote_calls.mcap");
  srf_engine::Context::Options robot_options;
  robot_options.name = "robot";
  robot_options.network.host = "127.0.0.1";
  robot_options.network.security = robot_options.network.announce = false;
  srf_engine::App robot([](srf_engine::Context& context) {
    std::vector<std::unique_ptr<srf_engine::Node>> nodes;
    nodes.push_back(std::make_unique<SecretNode>(context));
    return nodes;
  }, robot_options);
  auto& context = robot.context();
  {
    srf::bag::RecorderOptions options;
    options.path = path;
    options.quiet = true;
    auto owned = std::make_unique<srf::bag::Recorder>(options);
    auto& recorder = *owned;
    srf_engine::Context::Options pc;
    pc.name = "pc";
    pc.network.security = false;
    pc.network.add_server("127.0.0.1", context.peer_network()->port());
    srf_engine::App app(nullptr, pc, srf_engine::extensions(std::move(owned)));
    CHECK(eventually([&] {
      recorder.follow();
      return context.topics().subscription_count("mode/_service_event") == 1 && context.topics().subscription_count("login/_service_event") == 1 && context.topics().subscription_count("count/_action/event") == 1;
    }));
    (void)context.services().call<Text, Text>("mode", {"fast"});
    (void)context.services().call<Text, Text>("login", {"hunter2-5519"});
    srf_engine::ActionClient<Text, Text, Text> client(context, "count");
    (void)client.send_goal(Text{"ten"})->result(5.0);
    CHECK(eventually([&] { const auto now = bytes_of(path); return now.find("result-ten") != std::string::npos && now.find("welcome") == std::string::npos && now.find("param.speed") != std::string::npos; }));
  }
  robot.shutdown();
  const auto report = srf::cli::summarize({path});
  CHECK_EQ(1u, report.calls.at("mode").calls);
  CHECK(report.calls.at("mode").callers.count("robot") == 1);
  CHECK(report.calls.at("login").withheld);
  CHECK(bytes_of(path).find("hunter2-5519") == std::string::npos);
  CHECK_EQ(2u, report.apps.size());
  std::filesystem::remove(path);
}

// to 에 자기만 적으면 붙은 App 이 구독해도 가지 않는다 (화면에서만 보기: 진짜 로봇이 녹화의 명령으로 움직이지 않는다)
SRF_TEST(bag_play_only_here_sends_nothing_to_connected_apps) {
  const std::string path = write_ten_seconds("only_here.mcap");
  for (const bool only_here : {false, true}) {
    srf_engine::Context::Options here;
    here.name = "viz";
    here.network.host = "127.0.0.1";
    here.network.security = here.network.announce = false;
    srf_engine::App viz(nullptr, here);
    srf_engine::Context::Options there;
    there.name = "robot";
    there.network.security = false;
    there.network.add_server("127.0.0.1", viz.context().peer_network()->port());
    srf_engine::App robot(nullptr, there);
    std::atomic<int> local{0}, remote{0}, marks{0};
    const auto a = viz.context().topics().subscribe<Text>("tick", [&](const Text&) { ++local; }, srf_engine::QOS_KEEP_ALL);
    const auto b = robot.context().topics().subscribe<Text>("tick", [&](const Text&) { ++remote; }, srf_engine::QOS_KEEP_ALL);
    const auto c = robot.context().topics().subscribe<Text>("mark", [&](const Text&) { ++marks; }, srf_engine::QOS_KEEP_ALL);
    CHECK(eventually([&] { return viz.context().topics().subscription_count("tick") == 2 && viz.context().topics().subscription_count("mark") == 1; }));
    srf::bag::PlayerOptions options;
    options.path = path;
    options.as_fast_as_possible = options.quiet = true;
    if (only_here) options.to = srf_engine::net::app_id(viz.context().id());
    srf::bag::Player player(options);
    player.start(viz.context());
    player.ready();
    CHECK(player.wait_finished(5.0));
    viz.context().topics().publish("mark", Text{"x"}, srf_engine::QOS_KEEP_ALL);  // 뒤에 낸 것이 왔으면 앞의 것도 다 왔다
    CHECK(eventually([&] { return marks.load() == 1 && local.load() == 11; }));
    CHECK_EQ(only_here ? 0 : 11, remote.load());
    player.shutdown();
    robot.shutdown();
    viz.shutdown();
  }
  std::filesystem::remove(path);
}

// 색인으로 바로 간 것과 처음부터 읽은 것이 같다 (요약을 잘라 색인을 없앤 같은 녹화와 견준다)
SRF_TEST(bag_seek_by_index_shows_the_same_moment) {
  const std::string indexed = temp_path("indexed.mcap"), plain = temp_path("plain.mcap");
  {
    srf::bag::Writer writer(indexed);
    const auto tick = writer.add_channel("tick", "std_msgs/String", {});
    const auto map = writer.add_channel("map", "std_msgs/String", {{"srf.qos.depth", "1"}, {"srf.qos.durability", "transient_local"}});
    const auto late = writer.add_channel("late", "std_msgs/String", {});
    for (int i = 0; i < 300; ++i) {
      put(writer, tick, 100.0 + 0.1 * i, std::to_string(i));
      if (i % 90 == 20) put(writer, map, 100.0 + 0.1 * i, "map" + std::to_string(i));
      if (i == 250) put(writer, late, 100.0 + 0.1 * i, "seen");  // 125 초에 처음 나온다: 뒤로 가면 없어야 한다
      if (i % 7 == 6) writer.sync();  // 청크 43 개
    }
  }
  std::filesystem::copy_file(indexed, plain);
  std::filesystem::resize_file(plain, std::filesystem::file_size(plain) - 40);
  {
    srf::bag::Reader reader(indexed), cut(plain);
    std::vector<std::string> before;
    const auto inside = reader.seek(120'050'000'000U, [](const srf::bag::Channel&) { return 1U; }, [&](const srf::bag::Message& m) { before.push_back(m.channel->topic); });
    CHECK(inside && *inside);
    CHECK_EQ(std::size_t{2}, before.size());
    srf::bag::Message message;
    CHECK(reader.next(message) && message.log_time > 119'000'000'000U);  // 앞을 읽지 않고 바로 왔다
    CHECK(!cut.seek(120'050'000'000U, [](const srf::bag::Channel&) { return 1U; }, [](const srf::bag::Message&) {}));
  }
  std::string shown[2];
  for (const auto& path : {indexed, plain}) {
    srf::bag::PlayerOptions options;
    options.path = path;
    options.start_paused = true;
    Playing playing(options);
    CHECK(eventually([&] { return playing.player->status().state == srf::bag::PlayerState::Paused; }));
    std::string& out = shown[path == indexed ? 0 : 1];
    for (const double time : {120.05, 101.0, 128.95, 102.0, 111.05}) {
      playing.clear();
      CHECK(playing.player->seek(time));
      CHECK(eventually([&] { return playing.all().find("tick=") != std::string::npos; }));
      CHECK(playing.player->play_next());
      CHECK(eventually([&] { const auto all = playing.all(); return all.find("tick=") != all.rfind("tick=") || all.find("map=", all.find("tick=")) != std::string::npos; }));
      out += playing.all() + " | ";
    }
  }
  CHECK_EQ(shown[1], shown[0]);
  CHECK(shown[0].find("map=map200 tick=200 tick=201") != std::string::npos);
  std::filesystem::remove(indexed);
  std::filesystem::remove(plain);
}

// 디스크가 못 따라간다: 쓰는 것보다 빨리 낸다. 버린 수가 화면 (stats) 에도 파일에도 남는다
SRF_TEST(bag_slow_disk_leaves_the_dropped_count_in_the_file) {
  const std::string path = temp_path("slow.mcap");
  std::uint64_t dropped = 0;
  {
    srf::bag::RecorderOptions options;
    options.path = path;
    options.quiet = true;
    options.max_queue_bytes = 5 << 20;  // 개수가 아니라 크기로 막힌다
    auto owned = std::make_unique<srf::bag::Recorder>(options);
    auto* recorder = owned.get();
    srf_engine::App app(nullptr, {}, srf_engine::extensions(std::move(owned)));
    const srf_engine::msgs::String big{std::string(1 << 20, 'x')};
    CHECK(eventually([&] {
      for (int i = 0; i < 100; ++i) app.context().topics().publish("big", big);
      return recorder->stats().dropped > 0;
    }));
    app.shutdown();
    dropped = recorder->stats().dropped;
  }
  const auto summary = srf::bag::summary_of(path);
  CHECK(summary.complete);
  const auto noted = summary.metadata.find("srf.dropped");
  CHECK(noted != summary.metadata.end() && noted->second.at("big") == std::to_string(dropped));
  CHECK(mentions(srf::cli::make_report(srf::cli::summarize({path})), "big: " + std::to_string(dropped) + " messages were dropped while recording"));
  std::filesystem::remove(path);
}

// 나눈 녹화: 앞 파일에만 있는 latched 값도 뒤 파일로 옮기면 나온다
SRF_TEST(bag_seek_in_split_files_keeps_what_an_earlier_file_said) {
  srf::bag::PlayerOptions options;
  for (int part = 0; part < 3; ++part) {
    options.paths.push_back(temp_path("part" + std::to_string(part) + ".mcap"));
    srf::bag::Writer writer(options.paths.back());
    const auto tick = writer.add_channel("tick", "std_msgs/String", {});
    const auto map = writer.add_channel("map", "std_msgs/String", {{"srf.qos.depth", "1"}, {"srf.qos.durability", "transient_local"}});
    if (part == 0) put(writer, map, 100.0, "first");
    for (int i = part * 10; i < part * 10 + 10; ++i) {
      put(writer, tick, 100.0 + i, std::to_string(i));
      writer.sync();
    }
  }
  options.start_paused = true;
  Playing playing(options);
  CHECK(eventually([&] { return playing.player->status().state == srf::bag::PlayerState::Paused; }));
  const std::pair<double, const char*> moves[] = {{115.5, "15"}, {103.5, "3"}, {129.0, "28"}, {120.0, "19"}, {110.5, "10"}};  // 둘째 파일 안 · 뒤로 · 맨 끝 · 파일 사이 · 둘째의 처음
  for (const auto& [time, tick] : moves) {
    playing.clear();
    CHECK(playing.player->seek(time));
    CHECK(eventually([&] { return !playing.all().empty() && playing.all().find("tick=") != std::string::npos; }));
    CHECK_EQ(std::string("map=first tick=") + tick, playing.all());
  }
  playing.clear();
  playing.player->resume();
  CHECK(eventually([&] { return playing.all().rfind("tick=11", 0) == 0; }));  // 옮긴 자리 다음부터 이어진다
  for (const auto& path : options.paths) std::filesystem::remove(path);
}

// 화면 안의 녹화기처럼 녹화를 누르기 전에 이미 받아 둔 latched 값: 다시 나오지 않으니 파일 첫머리에 담는다. App 마다, 마지막 것만
SRF_TEST(bag_begins_with_the_latched_values_that_came_before_it) {
  using Text = srf_engine::msgs::String;
  srf_engine::Context::Options network;
  network.name = "viewer";
  network.network.host = "127.0.0.1";
  network.network.security = false;
  network.network.announce = false;
  srf_engine::Context viewer(network);
  network.network.servers = {"127.0.0.1:" + std::to_string(viewer.peer_network()->port())};
  network.name = "robot1";
  srf_engine::Context robot1(network);
  network.name = "robot2";
  srf_engine::Context robot2(network);
  const std::vector<std::string> topics{"map", "map_name", "robot_description"};
  std::atomic<int> heard{0};
  std::vector<srf_engine::Subscription<Text>> screens;
  for (const auto& topic : topics) screens.push_back(viewer.topics().subscribe<Text>(topic, [&](const Text&) { ++heard; }, srf_engine::QOS_LATCHED));
  robot1.topics().publish("map", Text{"old"}, srf_engine::QOS_LATCHED);
  CHECK(eventually([&] { return heard == 1; }));
  for (const auto& topic : topics) {
    robot1.topics().publish(topic, Text{"one"}, srf_engine::QOS_LATCHED);
    robot2.topics().publish(topic, Text{"two"}, srf_engine::QOS_LATCHED);
  }
  viewer.topics().publish("tick", Text{"before, not latched"});
  CHECK(eventually([&] { return heard == 7; }));

  const std::filesystem::path folder = temp_path("before");
  std::filesystem::create_directories(folder);
  srf::bag::RecorderOptions options;
  options.path = (folder / "before.mcap").string();
  options.topics = topics;
  options.topics.push_back("tick"), options.topics.push_back("odom");
  options.quiet = true;
  srf::bag::Recorder recorder(options);
  recorder.start(viewer);
  viewer.topics().publish("tick", Text{"live"});
  viewer.topics().publish("odom", srf_engine::msgs::Odometry{});
  recorder.shutdown();

  std::multiset<std::string> first;
  std::vector<std::string> rest;
  srf::bag::Reader reader(options.path);
  srf::bag::Message message;
  while (reader.next(message)) {
    const auto& channel = *message.channel;
    if (first.size() < 6) {
      CHECK_EQ(std::string("transient_local"), channel.metadata.at("srf.qos.durability"));
      first.insert(channel.topic + "=" + static_cast<const Text*>(srf_engine::net::find_topic_type(channel.type)->decode(message.data.data(), message.data.size()).get())->data);
    } else {
      rest.push_back(channel.topic);
    }
  }
  CHECK((first == std::multiset<std::string>{"map=one", "map=two", "map_name=one", "map_name=two", "robot_description=one", "robot_description=two"}));
  CHECK((rest == std::vector<std::string>{"tick", "odom"}));

  // 이것을 재생하면 robot1 이 지금 내는 odom 과 섞인다. 지도는 섞이지만 SLAM 의 재료가 아니다
  robot1.topics().publish("odom", srf_engine::msgs::Odometry{});
  srf::bag::BagNode node(viewer, {folder.string()});
  const auto slam = [&] { return srf_engine::Json::parse(viewer.services().call<Text, Text>("bag/inspect", Text{R"({"file":"before.mcap"})"}).data)->operator[]("slam_inputs").dump(); };
  CHECK(eventually([&] { return slam() == "[\"odom\"]"; }));
  std::filesystem::remove_all(folder);
}

// 화면의 App 고르개 하나로: 로봇 셋에서 둘을 고르면 녹화에는 그 둘이 낸 것만, 재생은 그 둘에게만. 바이트 · 낸 App 은 그대로
SRF_TEST(bag_records_and_replays_only_the_chosen_apps) {
  using srf_engine::Json;
  const std::filesystem::path folder = temp_path("chosen");
  const auto bytes = [](const auto& message) {
    srf_engine::net::RpcWriter writer;
    srf_engine::net::find_topic_type(typeid(message))->encode(writer, &message);
    return std::string(writer.data.begin(), writer.data.end());
  };
  srf_engine::Context::Options here;
  here.name = "viz";
  here.network.host = "127.0.0.1";
  here.network.security = here.network.announce = here.network.relay.enabled = false;
  srf_engine::App viz(nullptr, here);
  auto& topics = viz.context().topics();
  std::vector<std::unique_ptr<srf_engine::App>> robots;
  for (const char* name : {"robot1", "robot2", "robot3"}) {
    srf_engine::Context::Options there;
    there.name = name;
    there.network.security = there.network.announce = false;
    there.network.add_server("127.0.0.1", viz.context().peer_network()->port());
    robots.push_back(std::make_unique<srf_engine::App>(nullptr, there));
    robots.back()->context().topics().publish("map", Text{std::string("map of ") + name}, srf_engine::QOS_LATCHED);
  }
  std::vector<srf_engine::ServiceServer> services;
  for (auto& robot : robots) services.push_back(robot->context().services().create_service<Text, Text>("mode_" + robot->context().name(), [](const Text& mode) { return mode; }));
  srf::bag::BagNode node(viz.context(), {folder.string()});
  const auto id = [&](std::size_t i) { return robots[i]->context().id(); };

  const Text kWarm{"warm-up"};
  node.choose_apps({"robot1", "robot2"});
  const std::string file = node.record();
  CHECK(eventually([&] {  // 녹화의 구독이 셋 모두에게 닿았다
    return std::all_of(robots.begin(), robots.end(), [&](const auto& robot) {
      robot->context().topics().publish("tick", kWarm, srf_engine::QOS_KEEP_ALL);  // 처음 보는 토픽은 1 초 안에 구독한다: 그 앞의 것은 놓친다
      robot->context().topics().publish("cmd_vel", srf_engine::msgs::Twist{});
      return robot->context().topics().subscription_count("tick") == 1 && robot->context().topics().subscription_count("cmd_vel") == 1 && robot->context().topics().subscription_count("map") == 1 && robot->context().topics().subscription_count("mode_" + robot->context().name() + "/_service_event") == 1;
    });
  }));
  node.choose_apps({"robot3"});  // 도중에 바꿔도 이 녹화는 그대로
  std::map<std::uint64_t, std::vector<std::string>> sent;
  for (int i = 0; i < 20; ++i)
    for (auto& robot : robots) {
      const Text message{robot->context().name() + " · " + std::to_string(i)};
      sent[robot->context().id()].push_back(bytes(message));
      robot->context().topics().publish("tick", message, srf_engine::QOS_KEEP_ALL);
    }
  srf_engine::msgs::Twist drive;
  drive.linear.x = 0.125;
  robots[0]->context().topics().publish("cmd_vel", drive);
  topics.publish("from_viewer", Text{"not a chosen app"}, srf_engine::QOS_KEEP_ALL);
  for (auto& robot : robots) (void)viz.context().services().call<Text, Text>("mode_" + robot->context().name(), {"fast"});
  const std::string path = (folder / file).string();
  CHECK(eventually([&] {
    const auto now = bytes_of(path);
    return now.find("robot1 · 19") != std::string::npos && now.find("robot2 · 19") != std::string::npos && now.find("mode_robot1/_service_event") != std::string::npos && now.find("mode_robot2/_service_event") != std::string::npos && now.find("geometry_msgs/Twist") != std::string::npos;
  }));
  CHECK_EQ(file, node.stop_record());

  std::map<std::uint64_t, std::vector<std::string>> kept;
  std::set<std::uint64_t> from;
  std::set<std::string> maps;
  srf::bag::Reader reader(path);
  srf::bag::Message message;
  while (reader.next(message)) {
    const std::uint64_t app = std::strtoull(message.channel->metadata.at("srf.app_id").c_str(), nullptr, 16);
    from.insert(app);
    if (message.channel->topic == "tick" && std::string(message.data.begin(), message.data.end()) != bytes(kWarm)) kept[app].emplace_back(message.data.begin(), message.data.end());
    if (message.channel->topic == "map") maps.insert(message.channel->metadata.at("srf.app"));
  }
  CHECK(from == (std::set{id(0), id(1)}));
  CHECK(maps == (std::set<std::string>{"robot1", "robot2"}));
  CHECK(kept[id(0)] == sent[id(0)] && kept[id(1)] == sent[id(1)]);
  CHECK_EQ(std::string("robot1 · robot2"), reader.metadata().at(srf::bag::kRecordedApps).at("apps"));
  for (const auto& [name, values] : reader.metadata()) CHECK(values.count("name") == 0 || values.at("name") != "robot3");

  // 재생: 고른 둘에게만. 화면은 낸 App 마다 가른다
  std::vector<std::vector<std::string>> heard(3);
  std::vector<std::vector<double>> speeds(3);
  std::map<std::string, int> shown;
  std::mutex mutex;
  std::vector<std::shared_ptr<void>> keep;
  const auto hold = [&](auto subscription) { keep.push_back(std::make_shared<decltype(subscription)>(std::move(subscription))); };
  for (std::size_t i = 0; i < 3; ++i) {
    hold(robots[i]->context().topics().subscribe<Text>("tick", [&, i](const Text& text) { std::lock_guard<std::mutex> lock(mutex); if (text.data != kWarm.data) heard[i].push_back(bytes(text)); }, srf_engine::QOS_KEEP_ALL));
    hold(robots[i]->context().topics().subscribe<srf_engine::msgs::Twist>("cmd_vel", [&, i](const srf_engine::msgs::Twist& twist) { std::lock_guard<std::mutex> lock(mutex); speeds[i].push_back(twist.linear.x); }, srf_engine::QOS_KEEP_ALL));
    hold(robots[i]->context().topics().subscribe<Text>("mark", [&, i](const Text& text) { std::lock_guard<std::mutex> lock(mutex); heard[i].push_back(text.data); }, srf_engine::QOS_KEEP_ALL));
  }
  CHECK(eventually([&] { return topics.subscription_count("tick") == 3 && topics.subscription_count("cmd_vel") == 3 && topics.subscription_count("mark") == 3; }));
  hold(topics.subscribe<Text>("tick", [&](const Text& text) { std::lock_guard<std::mutex> lock(mutex); if (text.data != kWarm.data) ++shown[srf_engine::net::message_origin().name]; }, srf_engine::QOS_KEEP_ALL));
  node.choose_apps({"robot1", "robot2"});
  Json open = Json::object();
  open["file"] = file;
  node.open(open);
  const auto count = [&](std::size_t i) { std::lock_guard<std::mutex> lock(mutex); return heard[i].size(); };
  CHECK(eventually([&] { return count(0) == 40 && count(1) == 40; }));
  topics.publish("mark", Text{"end"}, srf_engine::QOS_KEEP_ALL);  // 뒤에 낸 것이 왔으면 앞의 것도 다 왔다
  CHECK(eventually([&] { return count(2) >= 1 && count(0) == 41; }));
  {
    std::lock_guard<std::mutex> lock(mutex);
    CHECK_EQ(1u, heard[2].size());  // 고르지 않은 셋째는 0
    CHECK(speeds[2].empty());
    std::multiset<std::string> want(sent[id(0)].begin(), sent[id(0)].end());
    want.insert(sent[id(1)].begin(), sent[id(1)].end());
    want.insert("end");
    CHECK(std::multiset<std::string>(heard[0].begin(), heard[0].end()) == want);
    CHECK(shown == (std::map<std::string, int>{{"robot1", 20}, {"robot2", 20}}));
  }
  node.close();
  std::filesystem::remove_all(folder);
}

// 도는 재생은 고르개를 따라간다: 빠진 로봇은 그 자리에서 서고 (속도 0), 그 뒤로 아무것도 안 받는다
SRF_TEST(bag_play_follows_the_chosen_apps_and_stops_a_dropped_robot) {
  const std::filesystem::path folder = temp_path("follow");
  std::filesystem::create_directories(folder);
  {
    srf::bag::Writer writer((folder / "drive.mcap").string());
    const auto wheels = writer.add_channel("cmd_vel", "geometry_msgs/Twist", {}), tick = writer.add_channel("tick", "std_msgs/String", {});
    const auto put = [&](std::uint16_t channel, double at, const auto& message) {
      srf_engine::net::RpcWriter bytes;
      srf_engine::net::find_topic_type(typeid(message))->encode(bytes, &message);
      writer.write(channel, static_cast<std::uint64_t>(at * 1e9), static_cast<std::uint64_t>(at * 1e9), bytes.data.data(), bytes.data.size());
    };
    srf_engine::msgs::Twist twist;
    twist.linear.x = 0.2;
    put(wheels, 100.0, twist);
    put(tick, 160.0, Text{"later"});  // 한참 뒤: 바꾸는 순간 재생은 기다리는 중이다
  }
  srf_engine::Context::Options here;
  here.name = "viz";
  here.network.host = "127.0.0.1";
  here.network.security = here.network.announce = here.network.relay.enabled = false;
  srf_engine::App viz(nullptr, here);
  std::vector<std::unique_ptr<srf_engine::App>> robots;
  std::vector<std::vector<double>> speeds(2);
  std::atomic<int> ticks[2] = {0, 0};
  std::mutex mutex;
  std::vector<std::shared_ptr<void>> keep;
  const auto hold = [&](auto subscription) { keep.push_back(std::make_shared<decltype(subscription)>(std::move(subscription))); };
  for (std::size_t i = 0; i < 2; ++i) {
    srf_engine::Context::Options there;
    there.name = "robot" + std::to_string(i + 1);
    there.network.security = there.network.announce = false;
    there.network.add_server("127.0.0.1", viz.context().peer_network()->port());
    robots.push_back(std::make_unique<srf_engine::App>(nullptr, there));
    hold(robots[i]->context().topics().subscribe<srf_engine::msgs::Twist>("cmd_vel", [&, i](const srf_engine::msgs::Twist& twist) { std::lock_guard<std::mutex> lock(mutex); speeds[i].push_back(twist.linear.x); }, srf_engine::QOS_KEEP_ALL));
    hold(robots[i]->context().topics().subscribe<Text>("tick", [&, i](const Text&) { ++ticks[i]; }, srf_engine::QOS_KEEP_ALL));
  }
  CHECK(eventually([&] { return viz.context().topics().subscription_count("cmd_vel") == 2 && viz.context().topics().subscription_count("tick") == 2; }));
  srf::bag::BagNode node(viz.context(), {folder.string()});
  auto open = srf_engine::Json::object();
  open["file"] = "drive.mcap";
  node.open(open);  // 고른 것이 없으면 모두
  const auto got = [&](std::size_t i) { std::lock_guard<std::mutex> lock(mutex); return speeds[i]; };
  CHECK(eventually([&] { return got(0).size() == 1 && got(1).size() == 1; }));
  node.choose_apps({"robot1"});
  CHECK(eventually([&] { return got(1) == std::vector<double>{0.2, 0.0}; }));
  CHECK(got(0) == std::vector<double>{0.2});  // 남은 로봇은 멈칫하지 않는다
  (void)viz.context().services().call<srf::bag::rosbag2_interfaces::SetRateRequest, srf::bag::rosbag2_interfaces::SetRateResponse>("rosbag2_player/set_rate", {1000.0});
  CHECK(eventually([&] { return ticks[0].load() == 1 && got(0).size() == 2; }));  // 끝: 남은 로봇도 0 을 받는다
  CHECK_EQ(0, ticks[1].load());
  CHECK(got(1) == (std::vector<double>{0.2, 0.0}));
  // 다른 App 이 불러도 답이 온다
  namespace rosbag2 = srf::bag::rosbag2_interfaces;
  (void)robots[0]->context().services().call<rosbag2::PauseRequest, rosbag2::PauseResponse>("rosbag2_player/pause", {});
  node.close();
  std::filesystem::remove_all(folder);
}

// 재생은 열 때 붙어 있던 App 에게만 간다: 도는 중에 붙은 로봇이 녹화의 명령을 받아 움직이면 안 된다 (고른 것이 없어도 = 모두)
SRF_TEST(bag_play_never_reaches_a_robot_that_joins_later) {
  const std::filesystem::path folder = temp_path("join");
  std::filesystem::create_directories(folder);
  {
    srf::bag::Writer writer((folder / "drive.mcap").string());
    const auto wheels = writer.add_channel("cmd_vel", "geometry_msgs/Twist", {});
    srf_engine::msgs::Twist twist;
    twist.linear.x = 0.2;
    srf_engine::net::RpcWriter bytes;
    srf_engine::net::find_topic_type(typeid(twist))->encode(bytes, &twist);
    for (const double at : {100.0, 160.0}) writer.write(wheels, static_cast<std::uint64_t>(at * 1e9), static_cast<std::uint64_t>(at * 1e9), bytes.data.data(), bytes.data.size());
  }
  srf_engine::Context::Options here;
  here.name = "viz";
  here.network.host = "127.0.0.1";
  here.network.security = here.network.announce = here.network.relay.enabled = false;
  srf_engine::App viz(nullptr, here);
  auto& topics = viz.context().topics();
  std::mutex mutex;
  std::vector<std::vector<double>> speeds(2);
  std::vector<std::unique_ptr<srf_engine::App>> robots;
  std::vector<srf_engine::Subscription<srf_engine::msgs::Twist>> keep;
  const auto join = [&](std::size_t i) {
    srf_engine::Context::Options there;
    there.name = "robot" + std::to_string(i + 1);
    there.network.security = there.network.announce = false;
    there.network.add_server("127.0.0.1", viz.context().peer_network()->port());
    robots.push_back(std::make_unique<srf_engine::App>(nullptr, there));
    keep.push_back(robots.back()->context().topics().subscribe<srf_engine::msgs::Twist>("cmd_vel", [&, i](const srf_engine::msgs::Twist& twist) { std::lock_guard<std::mutex> lock(mutex); speeds[i].push_back(twist.linear.x); }, srf_engine::QOS_KEEP_ALL));
    CHECK(eventually([&] { return topics.subscription_count("cmd_vel") == i + 1; }));
  };
  const auto got = [&](std::size_t i) { std::lock_guard<std::mutex> lock(mutex); return speeds[i]; };
  srf::bag::BagNode node(viz.context(), {folder.string()});
  srf_engine::Json status;
  const auto listen = topics.subscribe<Text>("bag/status", [&](const Text& text) { std::lock_guard<std::mutex> lock(mutex); status = *srf_engine::Json::parse(text.data); }, srf_engine::QOS_LATCHED);
  const auto playing_to = [&] { std::lock_guard<std::mutex> lock(mutex); return status["playing"]["apps"].dump(); };
  auto open = srf_engine::Json::object();
  open["file"] = "drive.mcap";
  join(0);
  const auto id = node.open(open)["id"].as_int();
  CHECK(eventually([&] { return got(0) == std::vector<double>{0.2}; }));
  CHECK(eventually([&] { return playing_to() == R"(["robot1"])"; }));  // 화면이 보이는 이름은 진짜 받는 곳
  node.choose_apps({"robot2"}, id - 1);  // 다른 화면이 앞서 연 재생의 고르개: 지금 도는 것은 그대로
  CHECK(eventually([&] { return playing_to() == R"(["robot1"])"; }));
  node.choose_apps({}, id);
  CHECK(got(0) == std::vector<double>{0.2});  // 빠졌다면 속도 0 을 받았다
  join(1);
  namespace rosbag2 = srf::bag::rosbag2_interfaces;
  (void)viz.context().services().call<rosbag2::SetRateRequest, rosbag2::SetRateResponse>("rosbag2_player/set_rate", {1000.0});
  CHECK(eventually([&] { return got(0) == (std::vector<double>{0.2, 0.2, 0.0}); }));
  srf_engine::msgs::Twist end;
  end.linear.x = 9.0;
  topics.publish("cmd_vel", end, srf_engine::QOS_KEEP_ALL);  // 뒤에 낸 것이 왔으면 앞의 것도 다 왔다
  CHECK(eventually([&] { return !got(1).empty(); }));
  CHECK(got(1) == std::vector<double>{9.0});
  node.close();
  // 아무도 안 붙은 화면에서 튼 재생도 나중에 붙은 로봇에게 안 간다
  keep.clear();
  robots.clear();
  CHECK(eventually([&] { return viz.context().peer_network()->peers().empty() && topics.subscription_count("cmd_vel") == 0; }));
  { std::lock_guard<std::mutex> lock(mutex); speeds.assign(2, {}); }
  node.open(open);
  CHECK(eventually([&] { return playing_to() == "[]"; }));
  join(0);
  (void)viz.context().services().call<rosbag2::SetRateRequest, rosbag2::SetRateResponse>("rosbag2_player/set_rate", {1000.0});
  srf_engine::Json player;
  const auto follow = topics.subscribe<Text>("rosbag2_player/status", [&](const Text& text) { std::lock_guard<std::mutex> lock(mutex); player = *srf_engine::Json::parse(text.data); }, srf_engine::QOS_LATCHED);
  CHECK(eventually([&] { std::lock_guard<std::mutex> lock(mutex); return player["state"].as_string() == "finished"; }));
  topics.publish("cmd_vel", end, srf_engine::QOS_KEEP_ALL);
  CHECK(eventually([&] { return !got(0).empty(); }));
  CHECK(got(0) == std::vector<double>{9.0});
  node.close();
  std::filesystem::remove_all(folder);
}

// 디스크가 차서 녹화가 죽으면 상태가 말한다: "녹화 중" 으로 남아 있으면 그 뒤를 모두 잃은 것을 아무도 모른다
SRF_TEST(bag_a_recording_that_died_says_so) {
  const std::filesystem::path folder = temp_path("full");
  std::filesystem::create_directories(folder);
  srf_engine::App app(nullptr, srf_engine::Context::Options{});
  auto& topics = app.context().topics();
  srf::bag::BagNode node(app.context(), {folder.string()});
  std::mutex mutex;
  srf_engine::Json status;
  const auto listen = topics.subscribe<Text>("bag/status", [&](const Text& text) { std::lock_guard<std::mutex> lock(mutex); status = *srf_engine::Json::parse(text.data); }, srf_engine::QOS_LATCHED);
  const auto recording = [&] { std::lock_guard<std::mutex> lock(mutex); return status["recording"]; };
  rlimit before{};
  CHECK_EQ(0, getrlimit(RLIMIT_FSIZE, &before));
  const auto signal_before = ::signal(SIGXFSZ, SIG_IGN);
  const rlimit small{200000, before.rlim_max};
  CHECK_EQ(0, setrlimit(RLIMIT_FSIZE, &small));  // 찬 디스크처럼: 이보다 커지면 쓰기가 실패한다
  node.record();
  const bool told = eventually([&] {
    topics.publish("big", Text{std::string(50000, 'x')});
    return recording()["error"].is_string();
  });
  CHECK(told);
  const double at = recording()["seconds"].as_double();
  bool refused = false;
  try {
    (void)node.stop_record();
  } catch (const std::exception&) {
    refused = true;  // 온전하지 않은 녹화를 "됐다" 고 하지 않는다
  }
  CHECK_EQ(0, setrlimit(RLIMIT_FSIZE, &before));
  ::signal(SIGXFSZ, signal_before);
  CHECK(refused);
  CHECK(at > 0.0);
  CHECK(eventually([&] { return recording().is_null(); }));  // 끝낸 뒤에는 다시 녹화할 수 있다
  const auto again = node.record();
  CHECK_EQ(again, node.stop_record());
  std::filesystem::remove_all(folder);
}

// 보내는 App 이 버린 것도 센다: 그 App 이 알리는 srf/apps 의 연결 칸으로
SRF_TEST(bag_counts_what_never_reached_the_recorder) {
  const std::string path = temp_path("undelivered.mcap");
  srf_engine::Context context;
  srf::bag::RecorderOptions options;
  options.path = path;
  options.quiet = true;
  srf::bag::Recorder recorder(options);
  recorder.start(context);
  srf_engine::net::detail::remember_app(0xabc, "robot1");
  const auto tell = [&](std::uint64_t to, int dropped, int sent, int events = 0) {
    char text[200];
    std::snprintf(text, sizeof(text), R"({"links":[{"id":"%016llx","dropped":%d,"tx_bytes":%d,"events_lost":%d}]})", static_cast<unsigned long long>(to), dropped, sent, events);
    srf_engine::net::detail::receiving_origin() = 0xabc;
    context.topics().publish("srf/apps", Text{text});
    srf_engine::net::detail::receiving_origin() = 0;
  };
  tell(context.id(), 5, 100);  // 녹화 전에 버린 것은 세지 않는다
  tell(context.id(), 8, 200, 2);
  tell(0x123, 90, 300);        // 남에게 가는 연결
  CHECK_EQ(3u, recorder.stats().undelivered);
  tell(context.id(), 2, 10, 1);   // 끊겼다 다시 붙었다
  CHECK_EQ(5u, recorder.stats().undelivered);
  recorder.shutdown();
  const auto summary = srf::bag::summary_of(path);
  const auto link = std::find_if(summary.metadata.begin(), summary.metadata.end(), [](const auto& entry) { return entry.first.starts_with("srf.link/robot1"); });
  CHECK(link != summary.metadata.end());
  CHECK_EQ(std::string("5"), link->second.at("undelivered"));
  CHECK_EQ(std::string("3"), link->second.at("events"));
  CHECK_EQ(3u, recorder.stats().undelivered_events);
  CHECK_EQ(std::string("1"), link->second.at("breaks"));
  std::filesystem::remove(path);
}

// 붙은 로봇이 새로 내기 시작한 토픽: 녹화가 구독하기 전에 나간 처음 것은 못 담는다. 그 사이가 얼마인지 잰다
SRF_TEST(bag_a_new_topic_is_recorded_almost_from_its_start) {
  const auto folder = std::filesystem::path(temp_path("new-topics"));
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder);
  srf_engine::Context::Options here;
  here.name = "viz";
  here.network.host = "127.0.0.1";
  here.network.security = here.network.announce = false;
  srf_engine::App viz(nullptr, here);
  srf_engine::Context::Options there;
  there.name = "robot1";
  there.network.security = there.network.announce = false;
  there.network.add_server("127.0.0.1", viz.context().peer_network()->port());
  srf_engine::App robot(nullptr, there);
  auto& topics = robot.context().topics();
  topics.publish("ready", Text{"0"}, srf_engine::QOS_LATCHED);
  srf::bag::BagNode node(viz.context(), {folder.string()});
  std::atomic<bool> done{false};
  auto last = viz.context().topics().subscribe<Text>("ready", [&](const Text& text) { done = text.data == "1"; }, srf_engine::QOS_LATCHED);
  const std::string file = node.record();
  CHECK(eventually([&] { return topics.subscription_count("ready") == 1; }));
  auto early = topics.create_publisher<Text>("early", srf_engine::QOS_KEEP_ALL);  // 노드가 흔히 하는 꼴: 먼저 만들고 나중에 낸다
  CHECK(eventually([&] { return topics.subscription_count("early") == 1; }));
  early.publish(Text{"0"});
  constexpr int kTopics = 8;
  constexpr auto kEvery = std::chrono::milliseconds(5);
  for (int n = 0; n < kTopics; ++n) {
    const std::string topic = "new_" + std::to_string(n);
    int i = 0;
    for (; i < 1000 && (i == 0 || topics.subscription_count(topic) == 0); ++i) {
      topics.publish(topic, Text{std::to_string(i)}, srf_engine::QOS_KEEP_ALL);
      std::this_thread::sleep_for(kEvery);
    }
    topics.publish(topic, Text{std::to_string(i)}, srf_engine::QOS_KEEP_ALL);
    std::this_thread::sleep_for(std::chrono::milliseconds(130 * n % 700));  // 1 초마다 도는 것과 박자가 맞지 않게
  }
  topics.publish("ready", Text{"1"}, srf_engine::QOS_LATCHED);
  std::map<std::string, int> first;  // 토픽마다 처음 담긴 번호 = 못 담은 수
  CHECK(eventually([&] { return done.load(); }));
  node.stop_record();
  srf::bag::Reader reader((folder / file).string());
  srf::bag::Message message;
  while (reader.next(message)) {
    if (message.channel->topic != "early" && !message.channel->topic.starts_with("new_")) continue;
    std::string number(message.data.begin(), message.data.end());
    std::erase_if(number, [](unsigned char c) { return std::isdigit(c) == 0; });  // 길이 칸을 빼면 번호만 남는다
    first.try_emplace(message.channel->topic, std::stoi(number));
  }
  CHECK_EQ(std::size_t(kTopics + 1), first.size());
  CHECK_EQ(0, first["early"]);
  int most = 0, sum = 0;
  for (const auto& [topic, missing] : first) most = std::max(most, missing), sum += missing;
  std::printf("    a new topic is missing its first %d ms on average, %d ms at most\n", sum * 5 / kTopics, most * 5);
  CHECK(most * 5 < 500);  // 한가한 PC 에서 60 ms 쯤. 1 초마다만 보면 2 초까지 빠진다
  std::filesystem::remove_all(folder);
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
