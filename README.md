English · [한국어](README_KO.md)

# SRF — Simple Robot Framework

**Build a robot from small, simple parts.** C++20, the names of ROS 2, and the same code in the simulator and on the robot. This repo is the door to the family: the `srf` command, recording, and the docs. [See it on the site](https://dooboostore-robotics.github.io/package/srf).

![Left: a robot with an arm in a simulated room. Right: the map it is building, in the viewer](docs/images/front/hero.jpg)

*Left: a simulated room. Right: what the robot has seen of it so far, in the viewer. Simulation.*

| Look inside | Record and replay | Take only what you need |
|---|---|---|
| `srf topic`, `srf param` and `srf app` show and change a running robot from outside, without touching its code. | `srf bag` writes a run to one MCAP file, plays it back, and exports it. Foxglove opens it too. | Navigation, arms, maps, viewers, simulator, drivers: each is [its own repo](#the-srf-family). |

## Try it: record a robot

Start a simulated robot, record six seconds and look at what is inside. Shown: four of its twelve topics, with the columns moved closer:

```bash
../srf-simulator/build/srf_simulator --headless --port 9000 --duration 30 &
./build/srf bag record -a --duration 6 -o run1.mcap
./build/srf bag info run1.mcap
```

```text
file:      run1.mcap
size:      830.1 KB
duration:  6.00 s
messages:  1941

topic         type                     count      Hz      size  gaps (>3x median)
imu           sensor_msgs/Imu            601   100.0  188.7 KB  0
scan          sensor_msgs/LaserScan       60    10.0   90.4 KB  0
odom          nav_msgs/Odometry          300    50.0  213.0 KB  0
joint_states  sensor_msgs/JointState     300    50.0   23.7 KB  0
```

The robot here is the [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator#getting-started) demo, already built next to this repo. The `srf` command comes from [Getting started](#getting-started).

## What is inside

**Robot software that is simple, fast and approachable for anyone — with every number out in the open.**

SRF is a robot framework written in C++20. You assemble a robot from a handful of concepts — nodes, topics, timers, services,
actions, parameters and coordinate transforms (TF) — and run the same code unchanged in the simulator and on real hardware.
The core uses only the C++ standard library, zlib, zstd and libsodium.

This repo is the entry point of the SRF family: the `srf` command-line tool, the `srf::bag` recording library, and the docs that tie the repos together.

## Flow

```mermaid
flowchart LR
    R["robot app"] -- "topic" --> C["srf bag record<br/>or Recorder in the app"]
    C --> F[("run1.mcap")]
    F --> P["srf bag play<br/>or Player in an app"]
    P -- "topic" --> A["robot · simulator<br/>algorithm"]
    F --> I["srf bag info<br/>export · report"]
    R -- "topic · service<br/>parameter" --> W["srf topic · param<br/>service · app"]
```

Parts, threads and the course of a recording: [architecture](docs/architecture.md).

## Philosophy

### 1. Simple
- **Few concepts.** Node · Topic · Timer · Service · Action · Parameter · TF. We add more only when these are not enough.
- **Code instead of config files.** Node assembly, parameter defaults and plugin registration all live in C++ code, so the compiler checks them first.
- **Few dependencies.** The core ([srf-engine](https://github.com/dooboostore-robotics/srf-engine)) uses only the C++ standard library, zlib, zstd and libsodium. GUI (Qt) and web are attached only when needed.
- **One way.** We don't keep multiple paths that do the same thing. Unused code gets deleted.

### 2. Fast
- **No copies.** Within a process, a publish is a single `shared_ptr<const T>` shared by all subscribers.
- **No extra threads.** There is one shared worker pool; no thread is created per node or per subscription.
- **Serialize only when needed.** Only topics subscribed by another process are encoded, and one frame is shared by multiple peers.
- **Measure before optimizing.** Performance claims state the machine and scenario they were measured on.

### 3. Approachable
- **One CMake run and you're built.** With [srf-viz](https://github.com/dooboostore-robotics/srf-viz) and [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator) next to srf, the viewers and the simulator are built along, so you can drive something right away without a robot.
- **One node = one class.** Inherit from `Node`, create subscriptions and timers in the constructor, done.
- **No need to know about locks.** Callbacks of a single node never run concurrently, so you can use node members directly.
- **Deterministic tests.** With the inline executor and simulated time, the same input always gives the same result.

### 4. Transparent
- **Stated conditions.** Every performance number says where and how it was measured. The benchmark programs were removed from srf-engine, so re-measuring means writing a new one.
- **Compare only under identical conditions.** Same machine, same container, same scenario names. Items where SRF loses stay in the table.
- **No hidden behavior.** No hidden threads, no hidden copies, no hidden config files. It runs exactly as the code reads.

## The srf family

| Repo | What it is |
|---|---|
| **srf** (this repo) | The `srf` command (`topic` · `param` · `service` · `app` · `key` · `bag`), the `srf::bag` record/replay library, and the family docs |
| [srf-engine](https://github.com/dooboostore-robotics/srf-engine) | The core library `srf_engine::srf_engine`: nodes, topics + QoS, executor, parameters, services, actions, PeerNetwork, diagnostics — start here to write nodes |
| [srf-nav](https://github.com/dooboostore-robotics/srf-nav) | Navigation `srf_nav::srf_nav`: Nav2-style stack (costmaps, planners, controllers, behaviors, BT navigator), navigator, velocity smoother, collision monitor, frontier exploration, the nav2 messages; navigation, SLAM and map editor panels for the viewers |
| [srf-manipulation](https://github.com/dooboostore-robotics/srf-manipulation) | Arm `srf_manipulation::srf_manipulation`: MoveIt-style planning (move_group, kinematics, planners, execution), arm servo, URDF arm chain, the moveit messages; manipulator panels for the Qt and web viewers |
| [srf-tf](https://github.com/dooboostore-robotics/srf-tf) | Coordinate transforms `srf_tf::srf_tf`: the TF buffer, listener and broadcasters, robot_state_publisher (URDF → TF), tf_echo; TF axes and robot model display for the viewers |
| [srf-localization](https://github.com/dooboostore-robotics/srf-localization) | Localization `srf_localization::srf_localization`: wheel odometry (diff_drive_odometry) and the odometry + IMU EKF; odometry and trail display for the viewers |
| [srf-cartographer](https://github.com/dooboostore-robotics/srf-cartographer) | 2D SLAM `srf_cartographer::srf_cartographer`: scan matching against a probability grid, `map → odom` TF, mapping / localization modes |
| [srf-map](https://github.com/dooboostore-robotics/srf-map) | Maps `srf_map::srf_map`: nav2 map files (map_io), the map server / saver / catalog nodes and the map_marker node (named markers and keepout / speed zones, `markers.yaml`); map layer and markers panel for the viewers |
| [srf-control](https://github.com/dooboostore-robotics/srf-control) | Hardware control `srf_control::srf_control` (ros2_control style): hardware interface, read / write loop, controller manager, joint state broadcaster, trajectory, forward command and diff drive controllers |
| [srf-mux](https://github.com/dooboostore-robotics/srf-mux) | Command muxes `srf_mux::srf_mux`: of several velocity (`twist_mux`) or arm joint (`joint_state_mux`) commands, only the highest-priority live one goes out |
| [srf-drone-swarm](https://github.com/dooboostore-robotics/srf-drone-swarm) | Drones flying together `srf_drone_swarm::srf_drone_swarm`: one plan whose paths do not collide, leader and member nodes, device interfaces |
| [srf-teleop](https://github.com/dooboostore-robotics/srf-teleop) | Driving by hand `srf_teleop::srf_teleop`: a robot moved by hand drives another (`leader_follower`); viewer plugins `teleop` · `teleop_drone` (web, Qt, terminal) |
| [srf-imu](https://github.com/dooboostore-robotics/srf-imu) | IMU merging `srf_imu::srf_imu`: several IMUs into one `imu/data` (`imu_merge`) |
| [srf-lidar](https://github.com/dooboostore-robotics/srf-lidar) | 2D lidar merging `srf_lidar::srf_lidar`: the scans of several lidars into one `merged/scan` (`lidar_merge`) |
| [srf-point-cloud](https://github.com/dooboostore-robotics/srf-point-cloud) | Point cloud nodes `srf_point_cloud::srf_point_cloud`: the clouds of several sensors into one (`point_cloud_merge`) |
| [srf-point-cloud-reconstruction](https://github.com/dooboostore-robotics/srf-point-cloud-reconstruction) | 3D reconstruction `srf_point_cloud_reconstruction::srf_point_cloud_reconstruction`: a TSDF surface from a camera's point cloud and TF, objects on the floor as markers, Gaussian splats |
| [srf-scheduler](https://github.com/dooboostore-robotics/srf-scheduler) | Scheduler `srf_scheduler::srf_scheduler`: sends goals to String actions at cron times ("every day at 9, sort the recycling"); jobs and run logs persist to files; scheduler panel for the viewers |
| [srf-system-agent](https://github.com/dooboostore-robotics/srf-system-agent) | The node on the robot's OS `srf_system_agent::srf_system_agent`: machine status (CPU, RAM, temperature, GPU) on `diagnostics`, `system/command` and PTY terminals for the web and Qt viewers |
| [srf-viz](https://github.com/dooboostore-robotics/srf-viz) | Viewers that attach to a robot over the network: Qt (3D/2D), web (browser), terminal (SSH), with a diagnostics panel. The core draws the scene; each library above adds its own panels and map layers as plugins |
| [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator) | Floor-plane simulator (world, robot, sensors, ground-truth view) that runs the same robot code |
| [srf-twin](https://github.com/dooboostore-robotics/srf-twin) | Digital twin `srf_twin::srf_twin` on top of srf-simulator: a sensed map as the simulator's world, calibration, a mirror of the real robot |
| [srf-gym](https://github.com/dooboostore-robotics/srf-gym) | Python package `srf_gym`: tools for learning in the simulator |
| [data-studio](https://github.com/dooboostore-robotics/data-studio) | Local web app to label and curate robot learning data |
| [ros2-bridge-srf](https://github.com/dooboostore-robotics/ros2-bridge-srf) | Optional ROS 2 bridge (rviz2, nav2, `ros2 topic`), built only in a ROS environment |
| [opencr-srf](https://github.com/dooboostore-robotics/opencr-srf) · [lds03-srf](https://github.com/dooboostore-robotics/lds03-srf) · [realsense-srf](https://github.com/dooboostore-robotics/realsense-srf) · [picam-srf](https://github.com/dooboostore-robotics/picam-srf) · [iphone-srf](https://github.com/dooboostore-robotics/iphone-srf) · [android-srf](https://github.com/dooboostore-robotics/android-srf) | Hardware drivers: ROBOTIS OpenCR board (+ firmware), LDS-03 lidar, Intel RealSense D400 camera, Raspberry Pi camera, iPhone, Android phone |
| [srf-examples](https://github.com/dooboostore-robotics/srf-examples) | Complete robot workspaces that pull all of the above in as submodules |

## Getting started

This builds the `srf` command and `srf::bag` on their own. To see a whole robot running in the simulator instead, follow the [srf-examples Getting started](https://github.com/dooboostore-robotics/srf-examples#getting-started).

Copy the blocks in order. Each one was run as written on macOS and on clean Ubuntu 24.04 and 26.04 machines.

### 1. Prerequisites

CMake 3.25 or newer, a C++20 compiler, git, zlib, zstd and libsodium.

**macOS** — the Xcode Command Line Tools (compiler, git, zlib) and [Homebrew](https://brew.sh):

```bash
xcode-select --install
brew install cmake zstd libsodium
```

**Ubuntu 24.04 / 26.04**:

```bash
sudo apt update && sudo apt install -y build-essential cmake git zlib1g-dev libzstd-dev libsodium-dev
```

Tested with Apple Clang 21 (Xcode 27) + CMake 3.28 on macOS, GCC 13 + CMake 3.28 (Ubuntu 24.04) and GCC 15 + CMake 4.2 (Ubuntu 26.04).

### 2. Get the source

```bash
git clone https://github.com/dooboostore-robotics/srf.git && cd srf
```

### 3. Configure

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
```

srf needs [srf-engine](https://github.com/dooboostore-robotics/srf-engine). If a checkout sits next to this repo (`../srf-engine`, or `-DSRF_ENGINE_DIR=/path`) it is used; otherwise the first configure downloads it from GitHub (`-DSRF_ENGINE_GIT_TAG=main`), so it needs network access. For faster builds add `-G Ninja` (`brew install ninja` / `sudo apt install ninja-build`).

### 4. Build

```bash
cmake --build build -j 4
```

### 5. Test

```bash
ctest --test-dir build --output-on-failure
```

You should see `100% tests passed, 0 tests failed out of 2` (`srf_bag_tests` and the engine's `srf_engine_tests`).

### 6. Try it

```bash
./build/srf --help
```

It lists the sub-commands — `bag record / play / info / export / report`, `topic list / hz / info / echo / relay`, `param list / get / set`, `service call`, `app list / info / graph / run / server`, `key new / show`. Point them at a running App with `--server HOST:PORT` (the [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator#getting-started) demo with `--port 9000` is one). To put `srf` on your `PATH`: `cmake --install build --prefix ~/.local` (→ `~/.local/bin/srf`).

### 7. Use it in your project

Link `srf::bag` to record inside your robot process. With CMake's FetchContent (srf-engine comes along unless your project already has `srf_engine::srf_engine`):

```cmake
cmake_minimum_required(VERSION 3.25)
project(my_robot LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)

include(FetchContent)
set(SRF_BUILD_TOOLS OFF)   # only the library, not the srf command
FetchContent_Declare(srf GIT_REPOSITORY https://github.com/dooboostore-robotics/srf.git GIT_TAG main GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(srf)

add_executable(my_robot main.cpp)
target_link_libraries(my_robot PRIVATE srf::bag)
```

Or as git submodules next to each other under `libs/` (what [srf-examples](https://github.com/dooboostore-robotics/srf-examples) does), engine first:

```bash
git submodule add https://github.com/dooboostore-robotics/srf-engine.git libs/srf-engine
git submodule add https://github.com/dooboostore-robotics/srf.git libs/srf
```

```cmake
add_subdirectory(libs/srf-engine)
add_subdirectory(libs/srf)
target_link_libraries(my_robot PRIVATE srf::bag)
```

`GIT_TAG main` follows the latest commit; pin a commit hash for reproducible builds.

### 8. Troubleshooting

- **`CMake 3.25 or higher is required`** — your CMake is too old (Ubuntu 22.04 ships 3.22). Install a newer one from [Kitware's APT repository](https://apt.kitware.com/) or with `pip install cmake`.
- **The first configure hangs or fails at `srf_engine`** — it is cloning srf-engine from GitHub. Check the network/proxy, or clone it yourself next to this repo (`git clone https://github.com/dooboostore-robotics/srf-engine.git ../srf-engine`) and configure again.
- **`Could not find ZSTD_LIBRARY`** (or `ZSTD_INCLUDE_DIR`) — install `zstd` (macOS) / `libzstd-dev` (Ubuntu) and configure again.
- **`srf topic …` / `srf app list` find nothing** — no App is listening; start the app with a server port first. `topic`, `param`, `service` and `bag` attach to `--server` (default `127.0.0.1:9000`); `app list / info / graph` without `--server` look for Apps on the network for 2 seconds (`--seconds`).
- **Strange errors after switching compilers or CMake versions** — configure into a new build directory or delete `build/`.
- **The machine slows to a crawl or the compiler gets killed during the build** — with the default Makefile generator, `-j` without a number starts every compile job at once, which is why the build commands here say `-j 4`. Raise the number if you have more cores and RAM (about 1 GB per job), or configure with `-G Ninja`, which picks a sensible number by itself.

## Whole-stack workspace build

When [srf-nav](https://github.com/dooboostore-robotics/srf-nav), [srf-manipulation](https://github.com/dooboostore-robotics/srf-manipulation), [srf-viz](https://github.com/dooboostore-robotics/srf-viz) and/or [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator) also sit next to srf (`../srf-nav`, `../srf-manipulation`, `../srf-viz`, `../srf-simulator`, or `-DSRF_NAV_DIR=` / `-DSRF_MANIPULATION_DIR=` / `-DSRF_VIZ_DIR=` / `-DSRF_SIMULATOR_DIR=`), the same build builds them too — one build directory for the whole stack: `build/nav/srf_nav_tests`, `build/manipulation/srf_manipulation_tests`, `build/viz/web/srf_viz_web`, `build/viz/tui/srf_viz_tui`, `build/simulator/srf_simulator`. Options: `SRF_BUILD_TOOLS` (the `srf` command, default ON), `SRF_BUILD_TESTS`, `SRF_SANITIZE=thread|address|undefined`.

## The srf command

One executable to watch, call and record a robot from outside, without changing robot code (modeled after `ros2 topic` / `ros2 bag`). It attaches to any SRF app that listens with PeerNetwork.

```bash
srf topic list        --server 192.168.0.10:9000      # topics and types
srf topic hz scan     --server 192.168.0.10:9000      # rate
srf topic info -v scan --server 192.168.0.10:9000     # publishers, subscribers, QoS, dropped
srf topic echo rosout --server 192.168.0.10:9000      # live log
srf topic echo imu --once                            # message contents as YAML (any type; --field a.b for one field)
srf topic relay scan scan2                           # publish a running topic again under another name
srf param set lds03 enable_scan false                # a node's parameter; enable_<topic> switches a topic off and on
srf service call prompt/submit "put the can in"      # String request/response service
srf app list                                         # Apps on the network and behind them
srf app info pak                                     # one App: topics, services, links, clocks
srf app graph                                        # how the Apps are linked, and who publishes what
srf app run router --relay-filter viz                # join robots and viewers, but not robots with each other ('/viz.*/' = regex for the whole name)
```

Against the recycling-ws simulator:

```text
$ srf topic hz scan --server 127.0.0.1:9000
scan: 10.01 Hz  (min 98.4 ms, max 100.8 ms, n=10)
scan: 9.99 Hz  (min 99.4 ms, max 100.8 ms, n=10)
scan: 10.00 Hz  (min 99.4 ms, max 100.4 ms, n=10)
```

`--server` defaults to `$SRF_SERVER`, else `127.0.0.1:9000`; `--server auto` attaches to the only App found. `--secret-key-file FILE --server-public-key KEY` for Apps that accept only listed Apps (`srf key new FILE` makes a key). All commands and options: [docs/srf-cli.md](docs/srf-cli.md).

## Recording (srf::bag)

```bash
srf bag record -a -o run1.mcap --server 192.168.0.10:9000 # record (MCAP; all but the robot terminal)
srf bag info run1.mcap                                   # length, topics, counts
srf bag play run1.mcap --server 127.0.0.1:9000            # replay
srf bag play run1.mcap --remap scan:=scan_old            # replay under another name
srf bag play run1.mcap --port 9000 --config player.yaml  # apps attach to the player, as to a robot
srf bag export run1.mcap --format csv -o out/            # export (jsonl / csv / foxglove)
srf bag report run1.mcap                                 # what is wrong with it (-o page.html: with charts)
```

```text
$ srf bag info run1.mcap        # six seconds of the recycling-ws simulator
file:      run1.mcap
size:      737.3 KB
start:     2026-12-24 21:10:03
duration:  5.79 s
messages:  1572

topic                                type                                   count        Hz
odom                                 nav_msgs/Odometry                        194      33.5
tf                                   tf2_msgs/TFMessage                      1320     228.0
scan                                 sensor_msgs/LaserScan                     58      10.0
```

Files are standard MCAP, so the `mcap` CLI and Foxglove open them too. To record inside the robot process instead (nothing is lost when WiFi drops), add the `srf::bag::Recorder` extension to your `srf_engine::App` and link `srf::bag`. Details in [docs/bag.md](docs/bag.md).

## Layout

```
include/srf/bag/   srf::bag public headers — mcap.hpp, recorder.hpp, player.hpp
src/bag/           srf::bag implementation (MCAP writer/reader, Recorder, Player)
src/main.cpp       the srf command entry point: usage and dispatch to src/cli/
src/cli/           the srf sub-commands — common.*, topic/, param/, service/, app/, key/, bag/
tests/             srf_bag_tests
docs/              docs for this repo + the family index
```

## Documentation

[docs/README.md](docs/README.md) — the srf command and recording, plus an index of every other repo's docs (engine guide, built-in nodes, viewers, simulator, ROS 2 bridge).

## License

[MIT](LICENSE)
