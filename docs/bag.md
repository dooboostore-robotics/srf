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
src/cli/bag/                 `srf bag` subcommands — record play info export report (summary.*: what info and report share)
tests/test_bag.cpp
```

## Commands

| Command | What it does |
|---|---|
| `srf bag record -a -o FILE` | Record all of the robot's topics except the robot terminal (`system/terminal/*`: typed passwords would end up in the file; name them to record them). Topics that appear later are picked up too (checked every second) |
| `srf bag record scan odom tf -o FILE` | Only the selected topics |
| `srf bag record -a --app pak:lidar_front -o FILE` | Only what [these Apps or nodes](srf-cli.md#choosing-apps) publish |
| `--duration 10m` | Record for a fixed time (`30` · `90s` · `10m` · `1h`) |
| `srf bag play FILE` | Replay with the original timing and original QoS (late joiners still receive latched `map` and `tf_static`) |
| `--rate R`, `--loop`, `--topics a,b`, `--start-offset SEC` | Playback speed, loop, topic selection, skip the beginning (the last latched value of each publisher in the skipped part, such as `map` and `tf_static`, is published first) |
| `--playback-duration SEC`, `--delay SEC`, `--start-paused` | Play only this much of the recording, wait before starting, start paused |
| `srf bag play FILE --port 9000` | Open a port instead of attaching to an app: [Play as a server](#play-as-a-server) |
| `--remap old:=new,old2:=new2` | Publish recorded topics under other names (`--topics` still takes the names in the file) |
| `--compress` | Compress with zstd chunks (when this build has libzstd) |
| `--max-size 500M`, `--max-duration 10m` | Split files: `run1_0.mcap`, `run1_1.mcap` … The most recent latched messages (`map`, `tf_static`) are rewritten at the start of each new file, so any single file can be replayed on its own |
| `srf bag play run1_*.mcap` | Replay split files back to back on a single timeline |
| `srf bag info [-v] FILE...` | Topics, types, counts, Hz, sizes, gaps (intervals over 3× the median), counts per log level; with `-v` the App, node and class that sent each topic, with counts (for split files, latched messages are counted once more per file) |
| `srf bag export FILE... --format jsonl -o out.jsonl` | One message per line (JSON) |
| `srf bag export FILE... --format csv -o out/` | One CSV per topic (nested fields `a.b`, short numeric arrays `a[0]`, long arrays `a.len`) |
| `srf bag export FILE... --format foxglove -o fg.mcap` | MCAP with JSON messages — for plotting in Foxglove |
| `srf bag export FILE... --format frames -o - [--start S] [--end S] [--every S]` | For another program: the JSONL lines, and after the line of an image (`"bytes":N`) its N bytes. `-` is standard output. `--start`, `--end` (recorded time, as in `time`) and `--every` (images of a topic at most once per S seconds) work with every format |
| `srf bag report FILE... -o report.html` | One-page summary report: topic table, messages-per-second chart, gaps, warning/error logs, odom trajectory |

A name that exists is refused before anything is recorded, also when that recording was cut off or, with split files, when any `run1_N.mcap` is there. `srf bag record` and the `Recorder` inside an app do the same, so a script that records again needs a new name, for example `-o "run-$(date +%Y%m%d-%H%M%S).mcap"`.

Common options: `--server HOST:PORT` (default: env var `SRF_SERVER`, else `127.0.0.1:9000`; `auto` = auto-discovery), `--secret-key-file FILE` and `--server-public-key KEY` (for an App that lists its clients). The recording file can be given with `--output` instead of `-o`. `export` and `report` also accept both `-o` and `--output`.

## Controlling the replay

In a terminal the two lines at the bottom show where the replay is; logs scroll above them. Piped into a file, the state is printed as a normal line when it changes and every 10 seconds.

```text
20261223-134922-G.mcap: 00:26, 11 topics
Listening on 127.0.0.1:9561, security off: any app can connect
▶ Playing  00:06 / 00:26  [███░░░░░░░░░] 25%  1.2x  | 1 app: srf_topic  | 209 msg/s
Space pause · → next · ↑↓ rate · Ctrl+C quit
```

| Key | Service (`rosbag2_interfaces/srv/…`) | What it does |
|---|---|---|
| Space | `rosbag2_player/pause`, `resume`, `toggle_paused`, `is_paused` | Pause and go on |
| → | `rosbag2_player/play_next` | While paused, publish one message |
| ↑ ↓ | `rosbag2_player/set_rate`, `get_rate` | Rate ±0.1 |
| | `rosbag2_player/seek` | Go to a recorded time (seconds). The last latched values up to that time are published first; while paused, also the last value of every other topic, so the screen shows that moment |

- When a person presses the E-STOP of a connected robot (`hardware/e_stop` turns true), the player pauses. It stays paused after the reset: press Space to go on.
- The names are those of ROS 2's `rosbag2_player`. The types are in `srf/bag/rosbag2_interfaces.hpp` (header only; a caller in another process calls `register_codecs()` once).
- The state is the latched topic `rosbag2_player/status` (a String with JSON: `state`, `time`, `start`, `end`, `rate`, `delay_left`, `loop`, `loops`, `played`), on every change and once a second. ROS 2 has no such topic.
- **Commands are not published by a seek or by `--start-offset`**, so moving in the recording never moves a robot. A topic counts as a command when its type is Twist, or when a word of its name (split at `/` and `_`) is `cmd`, `command`, `goal`, `target`, `setpoint`, `trajectory`, `teleop`, `jog`, `limit`, `initialpose`, `play` or `terminal`, unless the name ends in `status` (`srf::bag::is_command`). Playing on and → do publish them.
- Pausing stops the messages, it does not publish a stop. A robot that was receiving `cmd_vel` stops by its own timeout (0.5 s in `diff_drive_controller` and `velocity_smoother`); an arm stays at the last command.
- Going back less than 10 seconds: the Qt and terminal viewers keep the newer TF until the replay reaches that time again, so the robot stands at the later place meanwhile.
- A seek reads the file up to that time, which takes a few seconds in a recording of several GB.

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
srf bag play run1.mcap --port 9000 --security off           # anyone may attach (a network you trust)
```

- `--host` · `--config` · `--secret-key-file` · `--security` are the same as for `srf app run router`. Security is on by default, and with no `network.clients` nobody can attach.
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
bag.topics = {"scan", "odom", "tf", "rosout"};   // empty = all but system/terminal/*

srf_engine::App app(create_nodes, options, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(bag)));
```

```cmake
target_link_libraries(my_robot PRIVATE srf_engine::srf_engine srf::bag)
```

- Other options: `compress`, `max_bytes` and `max_duration` (seconds) to split files, `max_queue` (100000 messages), `quiet`.
- It starts before the nodes, so `map`, `tf_static` and `robot_description` published while nodes are being created are captured too.
- The publishing thread only pushes the message pointer (`shared_ptr<const T>`) onto a queue. Copying, encoding and file writes happen on the writer thread.
- If writing fails (disk full, etc.), only recording stops: an error is logged and the robot app keeps running. Failures while closing the file are logged, not thrown.
- If the writer thread falls behind, it drops messages **without blocking the robot** and counts them. On close it reports in one line: `closed run1.mcap: 3060 messages, 1.3 MB, 1 file(s), dropped 0, unsupported 360` (`unsupported` = messages that could not be captured because their type has no codec).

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

Other options: `prefixes` (file → name in front of its topics), `rate`, `delay`, `start_offset`, `playback_duration`, `start_paused`, `loop`, `remap`, `paths` (split files on one timeline), `start_when` (wait until this returns true), `quiet`. `pause`, `resume`, `set_rate`, `play_next`, `seek` and `status` can be called from any thread. With `drive_clock` the clock stops while paused, and because simulated time does not go back, `seek` only goes forward and `loop` is refused.

Node code stays the same; it receives recorded data instead of live sensors. With the inline executor and simulated time, every run executes in the same order with the same result, faster than real time.

## File format

- MCAP. Records: Header, Schema, Channel, Message, Chunk (zstd, with `--compress`), DataEnd, Statistics (summary), Footer.
- Message bodies are SRF binary (`topic_codec`, the same bytes sent over the network) with `message_encoding = "srf"`; the schema name is the SRF type name (`sensor_msgs/LaserScan`, etc.).
- Channel metadata stores `srf.kind`, `srf.qos.depth`, `srf.qos.durability` and, when set, `srf.qos.lifespan` and `srf.qos.deadline`, so replay publishes with the original QoS.
- Each sender of a topic has its own channel, with `srf.app`, `srf.app_id`, `srf.node` and `srf.node_class` in the metadata (left out when not known), so it costs nothing per message. Read by topic name, not by channel. Replay does not restore the sender: the messages come from the App that plays them. Older recordings have no such keys and read as before.
- Verified that the official MCAP reader (Python `mcap`) reads the summary, channels and messages of uncompressed files, zstd-compressed files and Foxglove export files. A file whose recording was cut off (no summary) is still read up to where it ends.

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

## Caveats · Not yet supported

- Recording action events (each action has its own codec, so they are currently counted as `unsupported`)
- Indexes (Chunk Index/Message Index) — seeking directly to a point in time in large files during replay
- Remote recording (`srf bag record --server`) captures nothing while WiFi is down — if you need everything, use the in-app `Recorder`.

## Related docs

- [The full srf command](srf-cli.md)
- [Peer networking](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md) — how remote recording attaches
- [Engine concepts](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README.md) — QoS (latched, KEEP_ALL), Extension

## Source location

- [`include/srf/bag/`](../include/srf/bag/) — `mcap.hpp`, `recorder.hpp`, `player.hpp`
- [`src/bag/`](../src/bag/) — implementation
- [`src/cli/bag/`](../src/cli/bag/) (`record`, `play`, `info`, `export`, `report`) — `srf bag` subcommands; `summary` is what `info` and `report` share
- [`tests/test_bag.cpp`](../tests/test_bag.cpp)
