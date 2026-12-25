# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to
[Semantic Versioning](https://semver.org/spec/v2.0.0.html). No version has been released yet.

## [Unreleased]

### Added

- `srf topic echo -i` and `srf topic info -v` show the id of a node, `lidar_front#3f2a1c`, and `--app 'pak:lidar_front#3f2a1c'` takes it.
- `--app APP` in `srf topic echo`, `hz`, `relay` and `srf bag record` (`RecorderOptions::from`): only what that App, or one node of it (`pak:lidar_front`), publishes.
- `srf bag record -a` and `Recorder` record everything that happened: service calls and actions, the parameters, nodes and Apps, next to all topics. Secrets are left out and counted. `srf bag report` shows the calls and the Apps.
- `srf::bag::BagNode`: records and replays inside a running App by services (`bag/list`, `bag/inspect`, `bag/open`, `bag/record` …), for the Bag panel of srf-viz. `PlayerOptions::to` limits who receives a replay.
- `srf bag export --format frames`: for another program, JSON lines with the bytes of each image right after its line, also to standard output (`-o -`). `--start`, `--end` and `--every` cut the range for every format.
- `srf bag export` and `srf bag report` never write over a recording: an `-o` that is an existing `.mcap` file is refused.
- `srf bag record` and the `Recorder` inside an app never write over a file: a name that exists is refused, also a recording that was cut off, and with split files any `run1_N.mcap`.
- `srf bag export` and `srf bag report` fail when the disk is full. They said "exported" and ended with 0.
- `srf bag play` pauses when the E-STOP of a connected robot is pressed (`hardware/e_stop`). A person resumes it.
- The help, notices and errors of `srf` in English or Korean, by the language of the system or `--lang en|ko`.
- Recordings survive a power cut: written in indexed chunks and flushed to the disk every second, so about the last second is lost. `info`, `play` and `report` say when a recording was cut off.
- A recording says what it is missing: messages dropped because the disk was too slow, and messages of unknown types, per topic (`srf bag report`). What waits for the disk is limited to a quarter of the memory.
- `srf bag report` prints what looks wrong in a recording and tables for topics, images, IMU, lidar, movement and commands; `--compare` puts two recordings side by side; a web page is written only with `-o`. `srf bag info` reads only the end of the file.
- `srf bag play`: pause, step, rate and seek with keys (Space, ← →, Shift+← →, ↑ ↓) and with the services of ROS 2's `rosbag2_player`; `--delay`, `--start-paused`, `--playback-duration`; the state on the latched topic `rosbag2_player/status`.
- `srf bag play real/=a.mcap sim/=b.mcap`: recordings side by side, each under its own topic name.
- `srf bag play --port PORT`: the player opens a port and apps attach to it, as to a robot.
- `srf bag play` and `srf bag record` show their state on a line that stays at the bottom of the terminal.
- Who sent a message: `srf topic info -v` and `srf app info` show each node's class, `srf topic echo -i` (`--include-message-info`, as in ROS 2) prints App, node and class before each message, and recordings keep them per channel (`srf bag info -v`). Older recordings still read.
- `srf param list | get | set`: parameters of a node, with the words of `ros2 param`; also switches topics off and on (`enable_<topic>`).
- `srf app list | info | graph`: the Apps on the network and behind them, with or without `--server`. Apps are chosen with `name`, `name#id`, `'#id'` or `'/regex/'`; options that take Apps (`--app`, `--relay-filter`, `--app-public-key`) are repeated for several, commas do not split.
- `srf app server add | move | remove | connect | disconnect | return`: change the servers a running App connects to. `srf app fallback`: which servers take over when one is silent or slow. `srf app relay on | off`.
- `srf app run router`: an App that only joins other Apps, with `--relay-filter` to keep robots from reaching each other (names or regular expressions, `'/robot.*/'`).
- `srf key new FILE`, `srf key show FILE`: a key pair per machine. `--secret-key-file`, `--server-public-key`, `--app-public-key APP=KEY` or `--config APP_YAML` for robots that accept only listed Apps, and `srf app run router --config APP_YAML` for a router that does.
- `srf topic relay` refuses to close a loop with relays that are already running.
- `srf topic info [-v] TOPIC`: type, publisher and subscription count; with `-v` each one's node, App, QoS and, for subscriptions, what it received and dropped (`ros2 topic info -v`).
- Recordings keep a topic's QoS `lifespan` and `deadline`, and `srf bag play` publishes with them.
- `srf topic relay INPUT OUTPUT`: publishes a running topic again under another name with the same type and QoS (`topic_tools relay`). `srf bag play --remap old:=new,...` publishes recorded topics under other names.
- `srf` command-line tool: `srf bag record | play | info | export | report | summary`, `srf topic list | hz | echo` and `srf service call`.
- `srf::bag` library: MCAP recording and replay (`srf::bag::Recorder`, `srf::bag::Player`) that apps can link to record in-process; optional zstd chunk compression.
- Workspace build: as the top-level project, srf also builds srf-viz and srf-simulator when they are checked out next to it.
- Umbrella documentation in `docs/`: framework overview, the `srf` command and bag recording.
- Tests for the bag library (`srf_bag_tests`).

### Changed

- `--secret-key-file`, `--server-public-key` and `--app-public-key APP=KEY` (were `--key-file`, `--server-key`, `--app-key`). An option that `srf --help` does not list stops the command.
- The App to attach to is `--server HOST:PORT` and `SRF_SERVER` (were `--robot` and `SRF_ROBOT`).
- `srf bag play --start-offset` publishes the last latched values (`map`, `tf_static`) of the part it skips. Before, they were lost.
- Tokens are gone (`--token`, `--token-file`, `--app-token-file`, `SRF_TOKEN`): each App has a key pair. The old options are errors.
- Recording everything (`srf bag record -a`, or `Recorder` with no topic list) leaves out the robot terminal's `system/terminal/*`, which can carry typed passwords. Name them to record them.
- `srf topic echo` prints the contents of every message type as YAML with `---` after each message (`ros2 topic echo`), not only `rosout` and String. Arrays longer than 128 are cut and show their length, image and point cloud bytes show only their size. New options: `--once`, `--field a.b`, `--full-length`.
- `srf discover` and `srf graph` are gone: use `srf app list` and `srf app graph`.
- `srf` with an unknown single word exits with code 2.
- The engine is now `srf_engine` (`srf_engine/...`, `srf_engine::`, `srf_engine::srf_engine`); the bag library keeps `srf/bag/`, `srf::bag` and the `srf::bag` target — the `srf` name belongs to this repo (ROS-style: repo name = include folder = namespace = CMake target). Wire, topic, service and action names are unchanged.
- One-step build: srf-engine is fetched from GitHub when it is not next to the repo (`SRF_ENGINE_GIT_TAG`, default `main`); README quick start in one command line.
- The engine (`srf::core`) now lives in its own repository, srf-engine, found next to srf or through `-DSRF_ENGINE_DIR`.
- The viewers (srf-viz), the simulator (srf-simulator), the ROS 2 bridge (ros2-bridge-srf) and the hardware drivers (opencr-srf, lds03-srf, realsense-srf) are separate repositories.
