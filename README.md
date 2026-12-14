# SRF — Simple Robot Framework

**Robot software that is simple, fast and approachable for anyone — with every number out in the open.**

SRF is a robot framework written in C++20. You assemble a robot from a handful of concepts — nodes, topics, timers, services,
actions, parameters and coordinate transforms (TF) — and run the same code unchanged in the simulator and on real hardware.
The core uses only the C++ standard library.

![Simulator (left, ground truth) and viewer (right, topics published by the robot)](documents/images/vnc.png)

> **Docs → [`documents/`](documents/README.md)** — engine concepts · [peer networking](documents/peer-network.md) · per-node usage · tools · simulator · viewers · bridges · performance, all in one place with diagrams.

## Philosophy

### 1. Simple
- **Few concepts.** Node · Topic · Timer · Service · Action · Parameter · TF. We add more only when these are not enough.
- **Code instead of config files.** Node assembly, parameter defaults and plugin registration all live in C++ code, so the compiler checks them first.
- **No dependencies.** The core (`engine/`) uses only the standard library + pthread. GUI (Qt) and web are attached only when needed.
- **One way.** We don't keep multiple paths that do the same thing. Unused code gets deleted.

### 2. Fast
- **No copies.** Within a process, a publish is a single `shared_ptr<const T>` shared by all subscribers.
- **No extra threads.** There is one shared worker pool; no thread is created per node or per subscription.
- **Serialize only when needed.** Only topics subscribed by another process are encoded, and one frame is shared by multiple peers.
- **Optimize only what is measured.** Every performance claim comes with a bundled benchmark (`engine/benchmarks/`).

### 3. Approachable
- **One CMake run and you're built.** The simulator, Qt viewer and web viewer are included by default, so you can drive something right away without a robot.
- **One node = one class.** Inherit from `Node`, create subscriptions and timers in the constructor, done.
- **No need to know about locks.** Callbacks of a single node never run concurrently, so you can use node members directly.
- **Deterministic tests.** With the inline executor and simulated time, the same input always gives the same result.

### 4. Transparent
- **Reproducible numbers.** Every performance claim has its comparison code and results in this repository, and a single command (`./benchmarks/compare.sh`) re-measures them.
- **Compare only under identical conditions.** Same machine, same container, same scenario names. Items where SRF loses stay in the table.
- **No hidden behavior.** No hidden threads, no hidden copies, no hidden config files. It runs exactly as the code reads.

## Quick start

Requirements: CMake 3.25+, a C++20 compiler (GCC 12+ / Clang 15+). Qt6 Widgets for the GUI.

```bash
git clone git@github.com:dooboostore-robotics/srf.git
git clone git@github.com:dooboostore-robotics/srf-simulator.git   # optional: simulator, next to srf
cd srf
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
ctest --test-dir build --output-on-failure

./build/simulator/srf_simulator          # two windows: simulator + viewer
```

- The left window is the simulation's internal **ground truth**; the right window is the **estimate** the robot publishes on topics. The difference shows at a glance how far odometry and filters drift.
- The simulator is its own repo, [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator). srf builds it automatically when it sits next to srf (`../srf-simulator`, or `-DSRF_SIMULATOR_DIR=`); without it, the rest still builds.
- Without Qt, only the core, simulator physics, web viewer and tests are built.
- The command-line tool `srf` (`srf bag`, `srf topic`) is built too: `./build/tools/srf/srf`. To put it on your PATH: `cmake --install build --prefix ~/.local` → `~/.local/bin/srf`.

| Input | Action |
|---|---|
| `W/A/S/D` or arrow keys | Drive (the simulator window drives the robot directly; the viewer window publishes `cmd_vel`) |
| `Q` / `Z` | Drive speed ×1.25 / ÷1.25 |
| `F` / `L` | Follow robot / show lidar |
| Drag · wheel | Rotate · pan · zoom |

### Web viewer

```bash
./build/simulator/srf_simulator --server 9000 &   # simulator accepts peer connections on 9000
./build/viz/web/srf_viz_web --robot 127.0.0.1:9000 --port 8080
# browser: http://localhost:8080/
```

![Web viewer: map/scan/plugin panels](documents/images/web.png)

### Terminal viewer (works over SSH)

```bash
./build/viz/tui/srf_viz_tui --robot 127.0.0.1:9000      # 1–9 tabs · arrows/mouse · q to quit
```

Every tab is a plugin: `topics` (topic list → rate, size and content of the selected topic), `teleop` (drive with w/a/s/d), `log` (rosout, filter with d/i/w/e). It is drawn with [FTXUI](https://github.com/ArthurSonzogni/FTXUI); if FTXUI 6+ is not installed, it is fetched at build time. To write a plugin, see [`documents/viz/tui.md`](documents/viz/tui.md).

## First node

```cpp
#include <atomic>
#include <chrono>
#include <csignal>
#include <thread>

#include "srf/app.hpp"

class Talker : public srf::Node {
 public:
  explicit Talker(srf::Context& context) : Node(context, "talker") {
    rate_ = declare_parameter<double>("rate", 10.0, [](double hz) { return hz > 0.0; });
    chatter_ = create_publisher<srf::msgs::String>("chatter");
    timer_ = create_timer(1.0 / rate_.value(), [this] {
      chatter_.publish(srf::msgs::String{"hello " + std::to_string(count_++)});  // no lock needed for count_
    });
  }

 private:
  srf::Parameter<double> rate_;
  srf::Publisher<srf::msgs::String> chatter_;
  srf::Timer timer_;
  int count_ = 0;
};

std::atomic<bool> running{true};

int main() {
  std::signal(SIGINT, [](int) { running = false; });
  srf::App app([](srf::Context& context) {
    std::vector<std::unique_ptr<srf::Node>> nodes;
    nodes.push_back(std::make_unique<Talker>(context));
    return nodes;
  });
  while (running) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}  // destroying app cleans up timers, subscriptions and the network
```

### Subscriptions · Services · TF

```cpp
subscribe<srf::msgs::LaserScan>("scan", [this](const auto& scan) { on_scan(scan); }, srf::QOS_SENSOR_DATA);

create_service<srf::msgs::SetBoolRequest, srf::msgs::SetBoolResponse>(
    "enable", [](const auto& request) { return srf::msgs::SetBoolResponse{request.data, "ok"}; });

srf::Buffer buffer;
srf::TransformListener listener(buffer, *this);
const auto map_to_scan = buffer.lookup_transform("map", "base_scan");
```

## Logging · Recording · Live view

```cpp
logger().info("goal reached x=%.2f", x);
logger().warn_throttle(1.0, "battery low: %.1fV", v);   // at most once per second from this call site
logger().info_once("controller ready");                 // only the first time
```

Logs go both to the console (printed by a separate thread so the control loop is never blocked) and to the `rosout` topic, with file:line recorded. Because it is a topic, it gets recorded and can be watched remotely. Messages from outside nodes (executor, timers, network, TF) use the same format via `srf::system_log(level, "srf.net", ...)`.

```bash
srf topic echo rosout --robot 192.168.0.10:9000          # live log
srf topic hz scan     --robot 192.168.0.10:9000          # rate
srf bag record -a -o run1.mcap --robot 192.168.0.10:9000 # record (MCAP)
srf bag info run1.mcap                                   # analyze
srf bag play run1.mcap --robot 127.0.0.1:9000            # replay
srf bag export run1.mcap --format csv -o out/            # export (jsonl / csv / foxglove)
srf bag report run1.mcap -o report.html                  # summary report
```

Details in [`documents/tools/bag.md`](documents/tools/bag.md).

## Execution model

```
Node A strand: [a1, a2, a3] ─┐
Node B strand: [b1]         ─┼─▶ Executor shared queue ─▶ N worker threads
Node C strand: [c1, c2]     ─┘
```

- The only threads are the single `Executor` worker pool (`Context::Options::executor_threads`; 0 means inline).
- Each node has one **serial strand (`Strand`)**. It is not a thread, just a queue and a flag. Only one task per node is on the shared queue at a time, so:
  - Subscription and timer callbacks within one node **never run concurrently** → node members need no locks.
  - Different nodes run **in parallel** on the same pool.
  - Waiting tasks sit in the strand and do not occupy a worker thread.
- Only callbacks that need parallelism bypass the strand with `CallbackGroup::Reentrant`. `TransformListener` does this (so a `lookup_transform(timeout)` inside a callback doesn't wait on its own TF updates).
- Inline mode: publishing to your own node from inside a callback does not re-enter; it runs right after the current callback finishes.
- Service handlers and action execution run outside the strand (on the calling thread / action worker). If they touch the same members as callbacks, you need a lock.

## Topics and QoS

| Profile | History | Use |
|---|---|---|
| `QOS_DEFAULT` | Last 10 | General topics |
| `QOS_SENSOR_DATA` | Last 5 | Sensors. Slow subscribers skip stale values |
| `QOS_COMMAND` | Last 1 | Values where only the latest matters, like velocity commands |
| `QOS_LATCHED` | Remembers last 1 | Values late subscribers must still receive, like maps and robot models |
| `QOS_TF` / `QOS_TF_STATIC` | Remembers 100 / 100 | Coordinate transforms |
| `QOS_PARAMETER_EVENTS` | Last 1000 | Parameter change events |
| `QOS_KEEP_ALL` | Never drops | Events that must not be lost (action status and results) |

- A topic's type is fixed to the first type used. Publishing or subscribing with a different type throws.
- For frequently published topics, use a `create_publisher<T>(topic, qos)` handle to avoid a name lookup on every publish.

## Multiple processes · Multiple machines (PeerNetwork)

Give it just `host` (the address to listen on) and `servers` (peers to connect to), and processes exchange topics, services, actions and parameters over TCP. Leave both empty to run local-only with no network.

```cpp
srf::net::PeerNetworkOptions network;
network.name = "robot";
network.host = "0.0.0.0";            // listen on 9100
network.port = 9100;
network.add_server("192.168.0.12", 9100);
network.receive_remap["cmd_vel"] = "cmd_vel_teleop";   // receive remote cmd_vel under another name

srf::App app(create_nodes, network);
```

- **Only topics the peer subscribes to** are sent. If nobody is watching, nothing is even serialized.
- **QoS travels along.** Each frame carries the publisher's history depth and latch flag (3 bytes), and the receiver republishes with the same settings.
- **The send queue holds only as many messages per topic as the publisher's depth.** Commands send only the latest one, and `tf`, written by many publishers, never has one publisher overwrite another.
- Latched topics are remembered up to their depth and **resent to peers that join later** (all static transforms from every publisher).
- If a service is not local, the call is forwarded to a remote peer and the response is matched by `request_id` (default 5 s timeout). Actions and parameter services use the same connection.
- **Version check**: protocol versions are exchanged right after connecting; on a mismatch the connection is dropped with a clear message like "peer v1, local v2 — build both with the same srf version" (no silent misinterpretation).
- **Token authentication (optional)**: set the same `network.token = "..."` on both sides and only peers with the same token can attach. Leave it empty (the default) to connect without authentication. It is an HMAC-SHA256 challenge-response (fresh nonce per connection, constant-time comparison), so the token itself never goes over the network. **Traffic is not encrypted** (not TLS) — this is access control against accidental or casual connections.
- **Fleet-wide flooding**: received topics are relayed to every peer except the sender (chain and star topologies). Even when connected in a loop (A–B–C–A), each frame carries the original publisher ID and sequence number, so **each message arrives exactly once**. Services and actions reach only directly connected peers (one hop).
- **Auto-discovery**: a listening app announces its name and port on UDP 9099 every second (disable with `announce = false`). `srf discover` lists them, and `--robot auto` attaches to the only robot found.
- **Large messages and commands**: to cut worst-case command latency while streaming a camera over a slow link like WiFi, enable two knobs together: `fragment_threshold = 128 * 1024` (split large frames into 64 KiB fragments interleaved with small frames) + `socket_send_buffer = 128 * 1024` (shrink the kernel send buffer). On a 100 Mbps link with a 10 fps camera, command round-trip p99 drops from 87 ms → 30 ms, at the cost of the median going from 0.15 ms → 19 ms. Enabling fragmentation alone gives no benefit and only slows large-message round-trips (Linux 1 MiB 1.7 → 2.5 ms), so **both are off by default** ([measurements](documents/benchmarks/README.md#large-messages-and-commands-on-a-slow-link)).
- To send and record your own message type over the network, register it once with `srf::net::register_topic_type<T>(kind, encode, decode)` ([example](documents/tools/bag.md#recording-your-own-message-types)).

**How peers find each other, connect, validate, send and flood** — down to the byte-level message layout, with diagrams: [**peer networking docs**](documents/peer-network.md).

## Map markers · Zones (map_marker)

In ROS 2, "what is where on the map" is scattered across RViz Markers (drawing only), Nav2 costmap filters (keepout/speed mask images), collision_monitor (polygons) and waypoints (YAML). SRF gathers it into **one node and one message** (`srf_msgs/MapMarkers`).

- **Markers**: a named 3D pose + size (work positions, in front of a bin, approach poses, detected items …)
- **Zones**: `polygon` (polygonal prism; 2D if no height is given) · `box` (3D box, with orientation) · `sphere`
- **Free-form info**: `properties` key-value pairs (e.g. `speed_limit=0.15`, `category=can`, `capacity=5`). The engine understands zone kinds `keepout` (blocked by the costmap `keepout_filter`) and `speed` (`speed_filter` publishes `speed_limit` and the controller obeys it)
- **Delivered on a topic**: `map_markers` (latched — late joiners get the current list, over the network, in bags and on the web alike)
- **Read · create · update · delete**: the topic (read) plus the `map_marker/upsert` (create/update; same name updates), `remove`, `set` and `clear` services — callable by any node at runtime. Markers disappear after `lifetime` (seconds), and `persistent=false` markers are not saved (transient markers such as detection results)
- **Tied to the map**: `maps/<map>/markers.yaml` — when `map_catalog` loads a map it loads the markers too, saves them along with the map, and clears them when the map is unloaded or deleted. Edits made after a map is loaded are **saved straight to that map's folder** (`autosave`, on by default)
- **Web Viz** "지도 마커 · 구역" (Map markers · Zones) panel: click the map to place markers, draw polygon, box and sphere zones, edit info, delete, and save to the map. They are drawn in both the 2D and 3D views, and in Displays the **Map markers / Map zones layers toggle independently** (a plugin overlay registered with `host.addOverlay({key, label, ...})` gets its own Displays entry automatically)

![Map markers and zones (web Viz)](documents/images/map_markers.png)

```yaml
# maps/<map>/markers.yaml (can be written by hand)
markers:
  - name: bin_can
    kind: drop
    position: [7.6, 2.9, 0.1]
    yaw: 0
    properties: {category: can, capacity: 5}
zones:
  - name: walkway
    kind: keepout
    polygon: [[0, 7.2], [24, 7.2], [24, 8.2], [0, 8.2]]
  - name: near_mat
    kind: speed
    polygon: [[3, 3], [5, 3], [5, 5], [3, 5]]
    properties: {speed_limit: 0.12}
  - name: conveyor_space
    kind: info
    shape: box
    position: [13, 12, 1.2]
    size: [9.4, 0.8, 0.7]
```

```cpp
// In task logic: find a position by name, and which zone you are in
#include "srf/nodes/map/map_marker.hpp"
const auto* bin = srf::nodes::find_marker(markers, "bin_can");
auto zones = srf::nodes::zones_at(markers, x, y);             // zones covering the current position
bool inside = srf::nodes::zone_contains(zone, x, y, z);       // 3D test (without z, projected onto the floor)
```

## What's included

| Directory | Contents | Docs |
|---|---|---|
| `engine/` | Core `srf_core`: Node/Context, topics + QoS, executor, timers, parameters, services, actions, TF, URDF, messages, PeerNetwork, built-in nodes | [Engine concepts](documents/engine/README.md) · [Peer networking](documents/peer-network.md) |
| `engine/.../nodes/` | Odometry, EKF, robot state publisher, velocity muxing and smoothing, collision monitoring, SLAM | [Built-in nodes](documents/engine/nodes/README.md) |
| `engine/.../nodes/map/` | Maps: server, saver, catalog, files (map_io), **map markers and zones (map_marker)** | [map_catalog](documents/engine/nodes/map_catalog.md) · [map_marker](documents/engine/nodes/map_marker.md) |
| `engine/.../nodes/explore/` | Exploration: follows frontiers to build a SLAM map (`explore` action) | [frontier_explorer](documents/engine/nodes/frontier_explorer.md) |
| `engine/.../nodes/scheduler/` | Scheduling: sends work as actions at set times, like crontab; persisted via `schedule.yaml` and per-run logs | [scheduler](documents/engine/nodes/scheduler.md) |
| `engine/.../nodes/nav2/` | Navigation: costmap, global planners (Navfn, Theta*, Smac 2D/Hybrid), local controllers (Pure Pursuit, DWB, MPPI, Rotation Shim), behavior tree navigator | [Navigation](documents/engine/nodes/nav2/README.md) |
| `engine/.../control/` | Hardware control: controller manager, joint state broadcaster, trajectory, forward command and diff drive controllers | [Hardware control](documents/engine/control/README.md) |
| `engine/.../nodes/moveit/` | Arm motion planning: kinematics, Cartesian/joint-space planners, execution | [Arm planning](documents/engine/nodes/moveit/README.md) |
| [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator) (separate repo) | Simulator core (world, robot, runner, immutable snapshots), Qt ground-truth view, demo app | [srf-simulator README](https://github.com/dooboostore-robotics/srf-simulator#readme) |
| `viz/qt/` | Qt viewer: TF, URDF meshes, map/costmap, scans, paths, logs, plugin panels, remote mode | [Qt viewer](documents/viz/qt.md) |
| `viz/web/` | Browser viewer: HTTP + WebSocket gateway (no Qt), JS plugin panels, JSON RPC | [Web viewer](documents/viz/web.md) |
| `viz/tui/` | Terminal viewer (FTXUI, works over SSH): topics, drive and log tabs, C++ plugins | [Terminal viewer](documents/viz/tui.md) |
| `tools/srf/` | The `srf` command (`srf bag`, `srf topic`) and the record/replay library `srf::bag` (`tools/srf/bag/`: MCAP, Recorder, Player) | [srf command](documents/tools/srf-cli.md) · [Record & replay](documents/tools/bag.md) |
| `bridges/ros2/` | ROS 2 bridge (optional, built only in a ROS environment): connects SRF ↔ ROS 2 topics, either in-app as an `srf::Extension` or as a standalone process | [ROS 2 bridge](documents/bridges/ros2.md) |

### Extensions — bridges, recording

Pass a list of extensions to `srf::App` and it calls `start` before the nodes, `ready` after the nodes are created, and `shutdown` before the nodes on exit. The engine knows only the `srf::Extension` interface; external libraries appear only in the implementations.

```cpp
srf::App app(create_nodes, options,
             srf::extensions(std::make_unique<srf::ros2::Ros2Bridge>(),      // connect to ROS 2
                             std::make_unique<srf::bag::Recorder>(bag)));    // record
```

- ROS 2 bridge: [`documents/bridges/ros2.md`](documents/bridges/ros2.md)
- Record & replay (bag): [`documents/tools/bag.md`](documents/tools/bag.md)

### Extending

Algorithms plug in as **virtual base class + derived class + name→factory registration**. Plugins receive the parent `Node&` and use only its parameters, topics and TF, never server internals.

| Area | Base | Built-in implementations |
|---|---|---|
| Local controller | `NavControllerPlugin` | Pure Pursuit, DWB, MPPI, Rotation Shim |
| Global planner | `NavPlannerPlugin` | Navfn, Theta*, Smac 2D, Smac Hybrid |
| Hardware | `Control` | (implemented by your project) |
| Controller | `Controller` | Joint state, trajectory, forward command, diff drive |
| Arm kinematics / planning / execution | `MoveItKinematicsPlugin` / `MoveItPlannerPlugin` / `MoveItControllerManagerPlugin` | ArmChain / Cartesian·JointSpace / Simple |

Qt viewer panels plug in via `VizPluginRegistry`; web panels via `VizWebPluginRegistry` + `www/plugins/*.js`.

### Hardware drivers

Device drivers live in their own repos. Each ships the device (behind an interface a simulator can implement), the srf sensor / control node that publishes it, unit tests and docs. Add one as a submodule next to srf, `add_subdirectory` it after `srf/engine`, and link its target.

| Repo | Hardware | Provides |
|---|---|---|
| [realsense-srf](https://github.com/dooboostore-robotics/realsense-srf) | Intel RealSense D400 (D435) | `RealSenseDevice` (librealsense2) · `RealSenseSensor` (color / depth `Image`, diagnostics) · depth→color alignment |
| [lds03-srf](https://github.com/dooboostore-robotics/lds03-srf) | ROBOTIS LDS-03 2D lidar | `Lds03Device` · `Lds03Sensor` (`LaserScan`) |
| [opencr-srf](https://github.com/dooboostore-robotics/opencr-srf) | ROBOTIS OpenCR 1.0 (TurtleBot3 + OpenMANIPULATOR-X) | `OpenCrSerial` · `OpenCrControl` (wheel + arm interfaces) · `OpenCrImu` (`Imu`) · board firmware |

Drivers share `srf/hardware/hardware.hpp` (device lifecycle) and `srf/hardware/serial.hpp` (POSIX serial helpers).

## Performance

Measured against ROS 2 (Lyrical, rclcpp + Fast DDS) on the same machine, in the same container, with the same scenarios (p50).

| | SRF | ROS 2 | |
|---|---:|---:|---:|
| In-process publish→deliver | 129 ns | 1,673 ns | **13× faster** |
| In-process throughput (4 workers) | 4.4 M msg/s | 0.26 M msg/s | **17× faster** |
| 1 MiB image → 10 subscribers | 1.3 us | 8.2 us | **6.6× faster** (zero-copy) |
| Inter-process round-trip, 64 B | 54 us | 245 us | **4.5× faster** |
| Inter-process lossless throughput, 1 KiB | 0.97 M msg/s | 0.002 M msg/s | **460× faster** |
| Service call round-trip | 70 us | 154 us | **2.2× faster** |
| 100 Hz timer period error | 166 us | 742 us | **4.5× more accurate** |

The full tables, methodology and caveats (Docker-on-macOS numbers, ROS 2 default settings, etc.) are in [`documents/benchmarks/README.md`](documents/benchmarks/README.md). To re-measure yourself:

```bash
./benchmarks/compare.sh          # SRF vs ROS 2 (ros:lyrical container)
./build/engine/srf_perf          # SRF only
```

## Tests

```bash
ctest --test-dir build --output-on-failure
cmake -S . -B build-tsan -DSRF_SANITIZE=thread && cmake --build build-tsan --target srf_core_tests   # race detection (address,undefined also available)
SRF_STRESS=1 SRF_TEST_FILTER=concurrency ./build/engine/srf_core_tests   # concurrency stress (TSan build recommended)
```

Tests run without a test framework, using a single `engine/tests/test_framework.hpp`. GitHub Actions (`.github/workflows/ci.yml`) runs Linux and macOS builds and tests, TSan/ASan+UBSan, the ROS 2 bridge, and the performance suite (results attached). Coverage spans topics, QoS, strands, timers, parameters, TF, URDF, services, actions, networking, navigation, control, arm planning and the simulator.

## Next

- [ ] Diagnostics aggregation (Diagnostic updater/aggregator)
- [ ] Networking: encryption (token auth, fleet-wide relay and loop deduplication are done)
- [ ] Viewer: goal pose setting, initial pose estimation, map editing

## License

[MIT](LICENSE)
