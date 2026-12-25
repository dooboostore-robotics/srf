English · [한국어](bag_KO.md)

# srf bag — Record · Replay · Analyze

Capture the topics flowing on a robot to a file, play them back, and inspect them. Files use the open **MCAP** standard, so tools like the `mcap` CLI or Foxglove can open them too.

```bash
srf bag record -a -o run1.mcap --server 192.168.0.10:9000   # record (stop with Ctrl+C)
srf bag info run1.mcap                                      # what's inside
srf bag play run1.mcap --server 127.0.0.1:9000 --rate 2      # replay
```

No changes to robot code are needed. The robot app only has to listen with PeerNetwork (`--port 9000`).

> The other `srf` subcommands (`topic`, `param`, `service`, `app`) and the common options are in [srf-cli.md](srf-cli.md). Threads and the course of a recording: [architecture](architecture.md).

```mermaid
flowchart LR
  R["Robot SRF app"] -- "PeerNetwork" --> REC["srf bag record"]
  REC --> F[("run1.mcap<br/>(MCAP standard)")]
  F --> INFO["srf bag info / report"]
  F --> EXP["srf bag export<br/>jsonl · csv · foxglove · frames"]
  F --> PLAY["srf bag play"]
  PLAY -- "Original timing and QoS" --> R2["Robot / simulator / algorithm"]
  EXP --> FG["Foxglove · pandas …"]
```

## Installing the `srf` command

`srf` is a single executable, and `bag` and `topic` are its subcommands (same shape as `ros2 bag`, `ros2 topic`). It is built along with srf (the build needs [srf-engine](https://github.com/dooboostore-robotics/srf-engine) next to srf, or `-DSRF_ENGINE_DIR=`).

```bash
cmake -S srf -B srf/build -DCMAKE_BUILD_TYPE=Release
cmake --build srf/build --target srf_cli -j 4          # → srf/build/srf
cmake --install srf/build --prefix ~/.local          # → ~/.local/bin/srf (just `srf` if ~/.local/bin is on your PATH)
```

- If it is not on your PATH, call it by full path: `./srf/build/srf bag info run1.mcap`
- In default-ws, `./build.sh tools` builds it and prints the path.
- To disable: `-DSRF_BUILD_TOOLS=OFF` (drops only the command; the `srf::bag` library stays).

## Layout

```
include/srf/bag/  src/bag/   srf::bag library — MCAP, Recorder, Player (apps link it to record/replay in-process)
src/cli/bag/                 `srf bag` subcommands — record play info export report (summary.*: what report measures)
tests/test_bag.cpp
```

## Commands

| Command | What it does |
|---|---|
| `srf bag record -a -o FILE` | Record everything that happens on the robot: all topics, service calls, actions, and the parameters, nodes and Apps ([what it holds](#what-a-recording-holds)). What appears later is picked up too. The first messages of a topic that a robot has never sent before can be missing, about the first 0.1 s; a topic whose publisher was created 2 seconds earlier misses nothing |
| `srf bag record scan odom tf -o FILE` | Only the selected topics |
| `srf bag record -a --app pak:lidar_front -o FILE` | Only what [these Apps or nodes](srf-cli.md#choosing-apps) publish |
| `--duration 10m` | Record for a fixed time (`30` · `90s` · `10m` · `1h`) |
| `srf bag play FILE` | Replay with the original timing and original QoS (late joiners still receive latched `map` and `tf_static`) |
| `--rate R`, `--loop`, `--topics a,b`, `--start-offset SEC` | Playback speed, loop, topic selection, skip the beginning (the last latched value of each publisher in the skipped part, such as `map` and `tf_static`, is published first) |
| `--playback-duration SEC`, `--delay SEC`, `--start-paused` | Play only this much of the recording, wait before starting, start paused |
| `srf bag play FILE --port 9000` | Open a port instead of attaching to an app: [Play as a server](#play-as-a-server) |
| `--app APP` (repeat for several) | `record`: only what these Apps send. `play`: only to these Apps. The same as the App chooser of the viewers |
| `--remap old:=new,old2:=new2` | Publish recorded topics under other names (`--topics` still takes the names in the file) |
| `--compress` | Compress with zstd chunks (when this build has libzstd) |
| `--max-size 500M`, `--max-duration 10m` | Split files: `run1_0.mcap`, `run1_1.mcap` … The most recent latched messages (`map`, `tf_static`) are rewritten at the start of each new file, so any single file can be replayed on its own |
| `srf bag play run1_*.mcap` | Replay split files back to back on a single timeline |
| `srf bag info [-v] FILE...` | Length, topics, types, counts, average Hz. Reads only the end of the file, so it is instant for any size; with `-v` the App, node and class that sent each topic, with counts (for split files, latched messages are counted once more per file) |
| `srf bag export FILE... --format jsonl -o out.jsonl` | One message per line (JSON) |
| `srf bag export FILE... --format csv -o out/` | One CSV per topic (nested fields `a.b`, short numeric arrays `a[0]`, long arrays `a.len`) |
| `srf bag export FILE... --format foxglove -o fg.mcap` | MCAP with JSON messages — for plotting in Foxglove |
| `srf bag export FILE... --format frames -o - [--start S] [--end S] [--every S]` | For another program: the JSONL lines, and after the line of an image (`"bytes":N`) its N bytes. `-` is standard output. `--start`, `--end` (recorded time, as in `time`) and `--every` (images of a topic at most once per S seconds) work with every format |
| `srf bag report FILE... [--compare FILE] [-o FILE.html]` | Reads the whole recording and says what looks wrong in it, see [below](#report). `-o` also writes one web page with charts |

A name that exists is refused before anything is recorded, also when that recording was cut off or, with split files, when any `run1_N.mcap` is there. `srf bag record` and the `Recorder` inside an app do the same, so a script that records again needs a new name, for example `-o "run-$(date +%Y%m%d-%H%M%S).mcap"`.

Common options: `--server HOST:PORT` (default: env var `SRF_SERVER`, else `127.0.0.1:9000`; `auto` = auto-discovery), `--secret-key-file FILE` and `--server-public-key KEY` (for an App that lists its clients). The recording file can be given with `--output` instead of `-o`. `export` and `report` also accept both `-o` and `--output`.

## What a recording holds

| What | How |
|---|---|
| Topics | Every topic, also latched ones published before the recording started |
| Services | Each call, request and answer, as ROS 2 does it: messages of the topic `<service>/_service_event` (`srf_msgs/ServiceEvent`). A failed call and one without an answer are in it too |
| Actions | Goal, feedback, status, result and cancel, one topic per action |
| Parameters, nodes, Apps | As they are when the recording starts, again when they change, and when an App leaves (metadata `srf.app/<id>` and `srf.node/<id>/<node>`) |
| What is missing | Messages dropped, of an unknown type, or left out on purpose, per topic (`srf.dropped`, `srf.unsupported`, `srf.withheld`), and the services and actions whose contents were left out (`srf.withheld_contents`). `srf bag info` and `srf bag report` list them |

- **Secrets are not recorded.** The robot terminal (`system/terminal/*`) is left out: typed passwords would end up in the file (name the topics to record them). Parameters whose name says so (`…token`, `…password`, `…secret`, `…key`) hold `<hidden>`. A service that takes a secret says so where it is made (`create_service(…, ServiceIntrospection::Metadata)`), and then only who called it and when is recorded. The parameter services do so; the new values are in `parameter_events`.
- While a recording runs, the requests and answers of services also go to the App that records. Any App that may subscribe to topics can subscribe to them; see [peer networking](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md).
- A replay publishes the topics again, commands too. Service calls and actions are published as events, to look at: nothing is called a second time.
- While a recording is replayed, the Apps that were there when it was recorded are in the list of Apps too (`srf/apps` is replayed like every topic).
- A viewer records what the Apps chosen at the top send (`srf.recorded_apps`), to one file on the computer it runs on. Commands sent *to* a chosen robot by the viewer or by another App are not in it; choose all Apps to have them. The choice is fixed when the recording starts. To record on the robot itself, run `srf bag record` there.
- Messages that the sender had to drop on the way to the recorder are counted per App (`srf.link/<app>`), how many of them were service and action events, and how often the connection was cut. A robot never waits for a slow recorder to tell that a service was called. The sender tells its count every 2 seconds, so what it dropped in the last 2 seconds before the recording ended may be missing from it. What was sent while the connection was cut cannot be counted.
- A recording starts with the last latched values (map, robot model) of every App, also when they came before it.

## Report

```bash
srf bag report run1.mcap                          # what looks wrong, then tables
srf bag report run1.mcap --compare run2.mcap      # two recordings side by side
srf bag report run1.mcap -o run1.html             # also a web page: path, commands against results, messages per second
```

The first lines say what to look at; no line means nothing was found. The tables below them hold the numbers.

| Table | What is measured |
|---|---|
| Topics | Usual interval, gaps (over 3× the usual one), record time minus `header.stamp`, time going backwards, share of the size |
| Images | Frames missing by `header.stamp`, blur (raw images only, against the frames around each one), empty depth pixels, time between depth and color |
| IMU, lidar | Usual and largest values, spikes, values that are not numbers |
| Movement | Distance, top speed, stops and jumps of each `nav_msgs/Odometry` |
| Services and actions | Calls, failures, the longest one and who called |
| Apps | Nodes and parameters of each App, and when it left |
| Command and result | `cmd_vel` against `odom`, joint commands against `joint_states`: delay and what is left after it |

- Latched topics have no gaps. Commands have them (they are sent only when needed), so those are counted but not reported as wrong.
- Topics that several nodes share, such as `diagnostics`, are judged by their own slower tenth of intervals.
- A file that was not closed is read as far as it goes, and the report says so.
- Measured: a 4.0 GB recording (132 s, 30,025 messages) takes 13.6 s when it is already in the disk cache, 32 s when it is not, with 16 MB of memory.

## Replaying

**Replay in a viewer with no robot connected.** Then nothing mixes, and the screen shows what the viewer showed while recording: open the Bag panel of the Qt or terminal viewer, choose the file, press Play. From the command line, `srf bag play run1.mcap --port 9000` opens a door and viewers connect to it as they would to the robot.

- **Replaying to a robot that is running breaks its map**: the recorded `scan`, `odom`, `tf` and `imu` mix with the live ones, and the map does not come back by itself. The viewers and `srf bag play` say so before it starts. If it has to be that robot, restart SLAM afterwards, or replay only the commands (`--topics`, "Commands only").
- Everything is replayed as it was recorded, commands too: a robot that is connected moves.
- In a viewer the App chooser at the top decides, as for every other command: the replay goes to those of the chosen Apps (all, when all are chosen) that are connected when it is opened. A robot that connects later gets nothing until the chooser is changed, and the time line shows where the replay goes. Only Apps connected directly to this one receive it: a robot behind a relaying App gets nothing. Changing the chooser changes a running replay too (in the web viewer, in the browser that started it); a robot that is taken out is sent speed 0 (a stop, not recorded data). The viewer itself always gets everything, and shows each recorded App as itself.
- Over the network the messages come from the App that replays, not from the recorded one: a viewer that connects to `srf bag play --port` shows the recorded robots as one App. To see several robots apart, open the file in the viewer.
- Contents, times and names are not changed, in the recording or in the replay.

## Controlling the replay

In a terminal the two lines at the bottom show where the replay is; logs scroll above them. Piped into a file, the state is printed as a normal line when it changes and every 10 seconds.

```text
20261223-134922-G.mcap: 00:26, 11 topics
Listening on 127.0.0.1:9561, security off: any app can connect
▶ Playing  00:06 / 00:26  [███░░░░░░░░░] 25%  1.2x  | 1 app: srf_topic  | 209 msg/s
Space pause · ←→ one message · Shift+←→ 5 s · ↑↓ rate · Ctrl+C quit
```

| Key | Service (`rosbag2_interfaces/srv/…`) | What it does |
|---|---|---|
| Space | `rosbag2_player/pause`, `resume`, `toggle_paused`, `is_paused` | Pause and go on |
| → | `rosbag2_player/play_next` | While paused, publish one message (while playing, the key pauses) |
| ← | `rosbag2_player/play_previous` | While paused, back to before the last message: the last value of every topic up to there, without commands. Not in ROS 2, added here |
| Shift+← → | | 5 seconds back or forward (a seek) |
| ↑ ↓ | `rosbag2_player/set_rate`, `get_rate` | Rate ±0.1 |
| | `rosbag2_player/seek` | Go to a recorded time (seconds). The last latched values up to that time are published first; while paused, also the last value of every other topic, so the screen shows that moment |

- When a person presses the E-STOP of a connected robot (`hardware/e_stop` turns true), the player pauses. It stays paused after the reset: press Space to go on.
- The names are those of ROS 2's `rosbag2_player`. The types are in `srf/bag/rosbag2_interfaces.hpp` (header only; a caller in another process calls `register_codecs()` once).
- The state is the latched topic `rosbag2_player/status` (a String with JSON: `state`, `time`, `start`, `end`, `rate`, `delay_left`, `loop`, `loops`, `played`), on every change and once a second. ROS 2 has no such topic.
- **Commands are not published by a seek or by `--start-offset`**, so moving in the recording never moves a robot. A topic counts as a command when its type is Twist, or when a word of its name (split at `/` and `_`) is `cmd`, `command`, `goal`, `target`, `setpoint`, `trajectory`, `teleop`, `jog`, `limit`, `initialpose`, `play` or `terminal`, unless the name ends in `status` (`srf::bag::is_command`). Playing on and → do publish them.
- Pausing, seeking, the end and closing publish a zero on the velocity topics this replay has published, so the robot stops at once. An arm stays at the last command.
- Going back less than 10 seconds: the Qt and terminal viewers keep the newer TF until the replay reaches that time again, so the robot stands at the later place meanwhile.
- A seek goes straight to its place with the index of the file. Older recordings and recordings that were cut off have no index: they are read up to that time, which takes several seconds for a few GB.

## In the viewers and inside a running App

The Qt and terminal viewers of [srf-viz](https://github.com/dooboostore-robotics/srf-viz#readme) have a Bag panel: record, choose a file, replay, move in time. Behind it is a node any App can run, for example the robot, so that it records to its own disk:

```cpp
#include "srf/bag/bag_node.hpp"

srf::bag::BagNode bag(context, {.folder = "/data/bags"});
```

| Service (String with JSON, the answer has `ok` and `error`) | What it does |
|---|---|
| `bag/list` | Recordings in the folder, newest first, and the free disk space |
| `bag/inspect` `{file}` | Topics and counts, which of them move wheels or an arm, which have the name of a live topic |
| `bag/open` `{file, only_here, topics, start_offset, paused}`, `bag/close` | Replays; then `rosbag2_player/*` as above |
| `bag/record`, `bag/stop_record` | Records to a new file `run-YYYYMMDD-HHMMSS.mcap` |

- The latched topic `bag/status` says what is recorded and replayed.
- Only files in `folder` can be opened (also not through `..` or a symbolic link), and no service deletes one.
- Any App that may call services can record, and can replay to the Apps set with `BagNode::choose_apps` (all when none is set) that are connected at that moment.

## Recordings side by side

Several files are normally one recording that was split. A name in front (`PREFIX/=FILE`) makes them separate recordings that play at the same time, each with its topics under that name:

```bash
srf bag play real/=run1.mcap sim/=run2.mcap --port 9000 --config player.yaml   # real/joint_states, sim/joint_states …
```

- Recordings of the same time keep their times. One whose time does not overlap the first (another day, or a simulation that starts at 0) is moved so that both start together; the time inside its messages (`header.stamp`) stays as recorded.
- `--topics` and `--remap` take the names in the files; the prefix comes in front of the result.
- ROS 2 plays several bags with `-i` but has no name per bag.

## Play as a server

`--port` makes `srf bag play` the app that others attach to, like a robot. It starts when the first app attaches.

```bash
srf bag play run1.mcap --port 9000 --config player.yaml     # network.clients in player.yaml: who may attach
srf bag play run1.mcap --port 9000                          # anyone on the network may attach (a network you trust)
```

- `--host` · `--config` · `--secret-key-file` · `--security` are the same as for `srf app run router`. Security is off by default: any app on the network can attach, and the command says so. With `--security on` only the apps in `network.clients` attach; with none listed, nobody.
- With `--port` it attaches nowhere, not even to `SRF_SERVER`. Give `--server` as well to do both.
- **Recorded commands are played too** (`cmd_vel`, `arm_joint_command` …), and a real robot that receives them moves. `srf bag play` prints a warning when the recording has them; where a real robot is attached, choose with `--topics`.

## Using it with ROS 2 — `srf_bag_to_ros2`

An srf bag is MCAP, but the messages are SRF-encoded, so `ros2 bag play` cannot read it directly. `srf_bag_to_ros2`, from the [ROS 2 bridge](https://github.com/dooboostore-robotics/ros2-bridge-srf#readme) (`srf_ros2_bridge` package) built in a ROS environment, does two things:

```bash
# 1) Saved file → ROS 2 bag (rosbag2, mcap, cdr). Then use ros2 bag play / info as usual
srf_bag_to_ros2 run1.mcap [run1_1.mcap ...] -o run1_ros2 [--topics imu,odom]
ros2 bag play run1_ros2

# 2) Replay straight onto ROS 2 topics without converting (original timing ÷ rate, published while reading the file)
srf_bag_to_ros2 run1.mcap --play [--rate 2] [--loop] [--topics imu,odom]
```

- Only types the bridge supports are converted: TFMessage · LaserScan · Odometry · Imu · JointState · OccupancyGrid · Twist · Path · PoseStamped · PoseWithCovarianceStamped · String · Bool. Everything else (Image · DiagnosticArray · Log · MapMarkers, etc.) is skipped and the counts are reported.
- Topic names are `/` + the SRF topic name (no namespace). Latched topics such as `map` and `tf_static` are published as `transient_local`.
- Timestamps are the file's log time. If the output folder already exists, rosbag2 refuses (it does not overwrite).
- Build: after sourcing ROS, in a ros2-bridge-srf checkout, `cmake -S . -B build && cmake --build build --target srf_bag_to_ros2` (built only when `rosbag2_cpp` is available).
- Verified: an 8 s recording (5,482 messages, 49 topics) → converted to 5,401 messages, 35 topics; `ros2 bag info` is clean; on both paths `/imu` runs at 50.0 Hz (same as the original). Skipped: Image 53 · DiagnosticArray 18 · Log 6 · MapMarkers 4.
- The reverse direction (ROS bag → srf bag) is not supported.

To watch live, use the same tool's `topic` command:

```bash
srf topic list            # topics and types
srf topic hz scan         # rate
srf topic echo rosout     # live log (including file:line)
```

## Two ways to record

| | Remote (`srf bag record --server`) | Inside the robot process (`Recorder`) |
|---|---|---|
| Code changes | None | One line (or `srf_default_ws_real --record PATH` in default-ws) |
| Data path | Robot → PeerNetwork (TCP) → file on the PC | Publish → tap → writer thread → robot disk |
| Load on the robot | Network transfer of subscribed topics | Pushing one pointer per message onto a queue (~150 ns, see below) |
| If WiFi drops | Nothing is captured meanwhile | Captures everything |

### Recording inside an app

```cpp
#include "srf/bag/recorder.hpp"

srf::bag::RecorderOptions bag;
bag.path = "/data/run1.mcap";
bag.topics = {"scan", "odom", "tf", "rosout"};   // empty = everything but secrets

srf_engine::App app(create_nodes, options, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(bag)));
```

```cmake
target_link_libraries(my_robot PRIVATE srf_engine::srf_engine srf::bag)
```

- Other options: `compress`, `max_bytes` and `max_duration` (seconds) to split files, `max_queue` (100000 messages) and `max_queue_bytes` (a quarter of the memory) for what waits when the disk is slow, `quiet`.
- It starts before the nodes, so `map`, `tf_static` and `robot_description` published while nodes are being created are captured too.
- The publishing thread only pushes the message pointer (`shared_ptr<const T>`) onto a queue. Copying, encoding and file writes happen on the writer thread.
- If writing fails (disk full, etc.), only recording stops: an error is logged and the robot app keeps running. `Recorder::stats().error` and `bag/status` (`recording.error`) say why, the viewers show it, `bag/stop_record` answers with an error, and `srf bag record` ends with exit code 1. What was written until then can be read. Failures while closing the file are told the same way, not thrown.
- If the writer thread falls behind, it warns once it is 3 s behind, and drops messages **without blocking the robot** when the queue is full. The counts per topic are written into the file, and `srf bag report` shows them. On close it reports in one line: `closed run1.mcap: 3060 messages, 1.3 MB, 1 file(s), dropped 0, unsupported 360, never arrived 0 (service and action events: 0)` (`unsupported` = messages that could not be captured because their type has no codec).

### Replaying inside an app — reproducing algorithms, regression tests

```cpp
#include "srf/bag/player.hpp"

srf::bag::PlayerOptions play;
play.path = "run1.mcap";
play.topics = {"scan", "odom", "tf"};
play.as_fast_as_possible = true;   // don't wait out the time gaps
play.drive_clock = true;           // if the Context uses SimulatedTimeSource, now() and timers follow the recorded time

auto player = std::make_unique<srf::bag::Player>(play);
auto* p = player.get();
srf_engine::App app(make_slam_nodes, sim_time_options, srf_engine::extensions(std::move(player)));
p->wait_finished();
```

Other options: `prefixes` (file → name in front of its topics), `rate`, `delay`, `start_offset`, `playback_duration`, `start_paused`, `loop`, `remap`, `paths` (split files on one timeline), `start_when` (wait until this returns true), `quiet`. `to` limits who receives it (the App itself only: `srf_engine::net::app_id(context.id())`). `pause`, `resume`, `set_rate`, `play_next`, `seek` and `status` can be called from any thread. With `drive_clock` the clock stops while paused, and because simulated time does not go back, `seek` only goes forward and `loop` is refused.

Node code stays the same; it receives recorded data instead of live sensors. With the inline executor and simulated time, every run executes in the same order with the same result, faster than real time.

## File format

- MCAP. Records: Header, Schema, Channel, Message, Chunk (about 1 MB; zstd with `--compress`), Message Index, Chunk Index, Metadata (what is missing, Apps, nodes: [above](#what-a-recording-holds)), DataEnd, Statistics (summary), Footer.
- Every second the file is flushed to the disk (`fdatasync`), also when only quiet topics are recorded. After a power cut about the last second is missing and the rest reads as before; `info`, `play` and `report` say that the recording was cut off.
- Message bodies are SRF binary (`topic_codec`, the same bytes sent over the network) with `message_encoding = "srf"`; the schema name is the SRF type name (`sensor_msgs/LaserScan`, etc.).
- Channel metadata stores `srf.kind`, `srf.qos.depth`, `srf.qos.durability` and, when set, `srf.qos.lifespan` and `srf.qos.deadline`, so replay publishes with the original QoS.
- Each sender of a topic has its own channel, with `srf.app`, `srf.app_id`, `srf.node` and `srf.node_class` in the metadata (left out when not known), so it costs nothing per message. Read by topic name, not by channel. Replay does not restore the sender: the messages come from the App that plays them. Older recordings have no such keys and read as before.
- Verified that the official MCAP reader (Python `mcap`) reads the summary, channels and messages of uncompressed files, zstd-compressed files and Foxglove export files.

## Recording your own message types

Recording, replay and networking only handle types in the topic codec table (built in: sensors, TF, odom, maps, paths, logs, parameter events, etc.). Register your own type once:

```cpp
#include <string>

#include "srf_engine/net/topic_codec.hpp"

struct BatteryState { double voltage = 0; double percent = 0; };
SRF_MESSAGE_NAME(BatteryState, "my_robot/BatteryState")   // global scope
```

and inside a function, for example at the start of `main()`:

```cpp
srf_engine::net::register_topic_type<BatteryState>(
    64,  // transport ID: one of 64–255 (must match across peers; 1–63 are reserved by SRF)
    [](srf_engine::net::RpcWriter& w, const BatteryState& m) { w.f64(m.voltage); w.f64(m.percent); },
    [](srf_engine::net::RpcReader& r, BatteryState& m) { m.voltage = r.f64(); m.percent = r.f64(); return true; },
    [](std::string& json, const BatteryState& m) {   // optional: for srf bag export
      json += "{\"voltage\":" + std::to_string(m.voltage) + ",\"percent\":" + std::to_string(m.percent) + "}";
    });
```

Unregistered types are not recorded; their count is reported as `unsupported` on close.

## Cost

measured with `intra.publish_deliver_recording` in srf-engine's `srf_perf` (that benchmark has since been removed from srf-engine; the figures are kept as recorded): with recording on, publish→deliver grows by about 120–150 ns per message (Mac, worst case of publishing the same message object 1 million times), and while recording about 4 million messages per second, nothing was dropped. At robot topic rates (tens to hundreds of Hz) this is negligible.

The flush each second runs on the writer thread, so it never blocks a publisher. Measured on a PC with an NVMe disk: about 10 ms for 30 KB to 1.6 MB, 34 ms (at most 174 ms) for 37 MB of raw images. Not measured on an SD card; there it takes about as long as the card needs to write that second of data, and a recording that is faster than the card falls behind and drops messages.

## Caveats · Not yet supported

- Calling recorded services and goals again on replay
- Services whose types this program does not know: the event is recorded with who called and when, without the contents
- Remote recording (`srf bag record --server`) captures nothing while WiFi is down — if you need everything, use the in-app `Recorder`.

## Related docs

- [The full srf command](srf-cli.md)
- [Peer networking](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md) — how remote recording attaches
- [Engine concepts](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README.md) — QoS (latched, KEEP_ALL), Extension

## Source location

- [`include/srf/bag/`](../include/srf/bag/) — `mcap.hpp`, `recorder.hpp`, `player.hpp`, `bag_node.hpp`
- [`src/bag/`](../src/bag/) — implementation
- [`src/cli/bag/`](../src/cli/bag/) (`record`, `play`, `info`, `export`, `report`) — `srf bag` subcommands; `summary` is what `report` measures
- [`tests/test_bag.cpp`](../tests/test_bag.cpp)
