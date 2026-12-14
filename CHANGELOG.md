# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to
[Semantic Versioning](https://semver.org/spec/v2.0.0.html). No version has been released yet.

## [Unreleased]

### Added

- `srf` command-line tool: `srf bag record | play | info | export | report | summary`, `srf topic list | hz | echo | discover` and `srf service call`.
- `srf::bag` library: MCAP recording and replay (`srf::bag::Recorder`, `srf::bag::Player`) that apps can link to record in-process; optional zstd chunk compression.
- Workspace build: as the top-level project, srf also builds srf-viz and srf-simulator when they are checked out next to it.
- Umbrella documentation in `docs/`: framework overview, the `srf` command and bag recording.
- Tests for the bag library (`srf_bag_tests`).

### Changed

- The engine is now `srf_engine` (`srf_engine/...`, `srf_engine::`, `srf_engine::srf_engine`); the bag library keeps `srf/bag/`, `srf::bag` and the `srf::bag` target — the `srf` name belongs to this repo (ROS-style: repo name = include folder = namespace = CMake target). Wire, topic, service and action names are unchanged.
- One-step build: srf-engine is fetched from GitHub when it is not next to the repo (`SRF_ENGINE_GIT_TAG`, default `main`); README quick start in one command line.
- The engine (`srf::core`) now lives in its own repository, srf-engine, found next to srf or through `-DSRF_ENGINE_DIR`.
- The viewers (srf-viz), the simulator (srf-simulator), the ROS 2 bridge (ros2-bridge-srf) and the hardware drivers (opencr-srf, lds03-srf, realsense-srf) are separate repositories.
