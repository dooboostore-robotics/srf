# SRF — Simple Robot Framework

**Robot software that is simple, fast and approachable for anyone — with every number out in the open.**

SRF is a robot framework written in C++20. You assemble a robot from a handful of concepts — nodes, topics, timers, services,
actions, parameters and coordinate transforms (TF) — and run the same code unchanged in the simulator and on real hardware.
The core uses only the C++ standard library.

![Simulator (left, ground truth) and viewer (right, topics published by the robot)](docs/images/vnc.png)

This repo is the entry point of the SRF family: the `srf` command-line tool, the `srf::bag` recording library, and the docs that tie the repos together.

## Philosophy

### 1. Simple
- **Few concepts.** Node · Topic · Timer · Service · Action · Parameter · TF. We add more only when these are not enough.
- **Code instead of config files.** Node assembly, parameter defaults and plugin registration all live in C++ code, so the compiler checks them first.
- **No dependencies.** The core ([srf-engine](https://github.com/dooboostore-robotics/srf-engine)) uses only the standard library + pthread. GUI (Qt) and web are attached only when needed.
- **One way.** We don't keep multiple paths that do the same thing. Unused code gets deleted.

### 2. Fast
- **No copies.** Within a process, a publish is a single `shared_ptr<const T>` shared by all subscribers.
- **No extra threads.** There is one shared worker pool; no thread is created per node or per subscription.
- **Serialize only when needed.** Only topics subscribed by another process are encoded, and one frame is shared by multiple peers.
- **Optimize only what is measured.** Every performance claim comes with a bundled benchmark ([`srf-engine/benchmarks/`](https://github.com/dooboostore-robotics/srf-engine/tree/main/benchmarks)).

### 3. Approachable
- **One CMake run and you're built.** The simulator, Qt viewer and web viewer are included by default, so you can drive something right away without a robot.
- **One node = one class.** Inherit from `Node`, create subscriptions and timers in the constructor, done.
- **No need to know about locks.** Callbacks of a single node never run concurrently, so you can use node members directly.
- **Deterministic tests.** With the inline executor and simulated time, the same input always gives the same result.

### 4. Transparent
- **Reproducible numbers.** Every performance claim has its comparison code and results in the repository, and a single command (`./benchmarks/compare.sh` in srf-engine) re-measures them.
- **Compare only under identical conditions.** Same machine, same container, same scenario names. Items where SRF loses stay in the table.
- **No hidden behavior.** No hidden threads, no hidden copies, no hidden config files. It runs exactly as the code reads.

## The srf family

| Repo | What it is |
|---|---|
| **srf** (this repo) | The `srf` command (`topic` · `service` · `bag` · `discover`), the `srf::bag` record/replay library, and the family docs |
| [srf-engine](https://github.com/dooboostore-robotics/srf-engine) | The core library `srf::core`: nodes, topics + QoS, executor, TF, PeerNetwork and the built-in nodes (SLAM, map files and markers, control) — start here to write nodes |
| [srf-nav](https://github.com/dooboostore-robotics/srf-nav) | Navigation `srf::nav`: Nav2-style stack (costmaps, planners, controllers, behaviors, BT navigator), navigator, velocity smoother, collision monitor, map server / saver / catalog, frontier exploration, the nav2 messages; navigation and map panels for the viewers |
| [srf-manipulation](https://github.com/dooboostore-robotics/srf-manipulation) | Arm `srf::manipulation`: MoveIt-style planning (move_group, kinematics, planners, execution), arm servo, URDF arm chain, the moveit messages; a manipulator panel for the Qt viewer |
| [srf-viz](https://github.com/dooboostore-robotics/srf-viz) | Viewers that attach to a robot over the network: Qt (3D/2D), web (browser), terminal (SSH) |
| [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator) | Floor-plane simulator (world, robot, sensors, ground-truth view) that runs the same robot code |
| [ros2-bridge-srf](https://github.com/dooboostore-robotics/ros2-bridge-srf) | Optional ROS 2 bridge (rviz2, nav2, `ros2 topic`), built only in a ROS environment |
| [opencr-srf](https://github.com/dooboostore-robotics/opencr-srf) · [lds03-srf](https://github.com/dooboostore-robotics/lds03-srf) · [realsense-srf](https://github.com/dooboostore-robotics/realsense-srf) | Hardware drivers: ROBOTIS OpenCR board (+ firmware), LDS-03 lidar, Intel RealSense D400 camera |
| [srf-examples](https://github.com/dooboostore-robotics/srf-examples) | Complete robot workspaces that pull all of the above in as submodules |

## Quick start

Requirements: CMake 3.25+, a C++20 compiler (GCC 12+ / Clang 15+). Qt6 Widgets for the GUI.

```bash
git clone git@github.com:dooboostore-robotics/srf-examples.git srf-examples
cd srf-examples && git submodule update --init
cd recycling-ws && ./build.sh && ./run-simulator-vizweb.sh
```

This builds a complete robot (engine, simulator, viewers and the robot's own nodes) and starts it in the simulator with the web viewer. See the [srf-examples README](https://github.com/dooboostore-robotics/srf-examples#readme) for the workspaces and their scripts.

## The srf command

One executable to watch, call and record a robot from outside, without changing robot code (modeled after `ros2 topic` / `ros2 bag`). It attaches to any SRF app that listens with PeerNetwork.

```bash
srf topic list        --robot 192.168.0.10:9000      # topics and types
srf topic hz scan     --robot 192.168.0.10:9000      # rate
srf topic echo rosout --robot 192.168.0.10:9000      # live log
srf service call prompt/submit "put the can in"      # String request/response service
srf discover                                         # SRF apps on the same network (UDP announce)
```

`--robot` defaults to `$SRF_ROBOT`, else `127.0.0.1:9000`; `--robot auto` attaches to the only robot found. `--token` (or `$SRF_TOKEN`) for robots that require token authentication. All commands and options: [docs/srf-cli.md](docs/srf-cli.md).

## Recording (srf::bag)

```bash
srf bag record -a -o run1.mcap --robot 192.168.0.10:9000 # record (MCAP)
srf bag info run1.mcap                                   # analyze
srf bag play run1.mcap --robot 127.0.0.1:9000            # replay
srf bag export run1.mcap --format csv -o out/            # export (jsonl / csv / foxglove)
srf bag report run1.mcap -o report.html                  # summary report
```

Files are standard MCAP, so the `mcap` CLI and Foxglove open them too. To record inside the robot process instead (nothing is lost when WiFi drops), add the `srf::bag::Recorder` extension to your `srf::App` and link `srf::bag`. Details in [docs/bag.md](docs/bag.md).

## Build on its own

srf needs [srf-engine](https://github.com/dooboostore-robotics/srf-engine) checked out next to it (or `-DSRF_ENGINE_DIR=/path/to/srf-engine`).

```bash
git clone git@github.com:dooboostore-robotics/srf.git
git clone git@github.com:dooboostore-robotics/srf-engine.git
cmake -S srf -B srf/build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build srf/build -j
ctest --test-dir srf/build --output-on-failure
./srf/build/srf --help
cmake --install srf/build --prefix ~/.local   # → ~/.local/bin/srf
```

**Whole-stack workspace build**: when [srf-nav](https://github.com/dooboostore-robotics/srf-nav), [srf-manipulation](https://github.com/dooboostore-robotics/srf-manipulation), [srf-viz](https://github.com/dooboostore-robotics/srf-viz) and/or [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator) also sit next to srf (`../srf-nav`, `../srf-manipulation`, `../srf-viz`, `../srf-simulator`, or `-DSRF_NAV_DIR=` / `-DSRF_MANIPULATION_DIR=` / `-DSRF_VIZ_DIR=` / `-DSRF_SIMULATOR_DIR=`), the same build builds them too — one build directory for the whole stack: `build/nav/srf_nav_tests`, `build/manipulation/srf_manipulation_tests`, `build/viz/web/srf_viz_web`, `build/viz/tui/srf_viz_tui`, `build/simulator/srf_simulator`. Options: `SRF_BUILD_TOOLS` (the `srf` command, default ON), `SRF_BUILD_TESTS`, `SRF_SANITIZE=thread|address|undefined`.

## Layout

```
include/srf/bag/   srf::bag public headers — mcap.hpp, recorder.hpp, player.hpp
src/bag/           srf::bag implementation (MCAP writer/reader, Recorder, Player)
src/cli/           the srf command — main.cpp, common.*, topic/, service/, bag/
tests/             srf_bag_tests
docs/              docs for this repo + the family index
```

## Documentation

[docs/README.md](docs/README.md) — the srf command and recording, plus an index of every other repo's docs (engine guide, built-in nodes, viewers, simulator, ROS 2 bridge, performance).

## License

[MIT](LICENSE)
