English · [한국어](README_KO.md)

# SRF Documentation

Docs for this repo — the `srf` command and the `srf::bag` recording library — plus where to find the rest. Command-line tools that attach from outside to **watch, record and call** a robot without changing a single line of robot code.

```mermaid
flowchart LR
  subgraph PC["My PC / laptop"]
    CLI["srf (one command)<br/>topic · param<br/>service · app · bag"]
    FILE[("run1.mcap")]
  end
  subgraph ROBOT["Robot (SRF app, --port 9000)"]
    NODES["Nodes<br/>scan · odom · tf · rosout …"]
  end
  CLI <-- "PeerNetwork (TCP)" --> NODES
  CLI -- "bag record" --> FILE
  FILE -- "bag play" --> CLI
  ROBOT -. "UDP announce (app list)" .-> CLI
```

## In this repo

| Document | Contents |
|---|---|
| [Repository README](../README.md) | Philosophy, the srf family, quick start, build |
| [srf command](srf-cli.md) | The full `srf` command — `topic list/info/hz/echo/relay`, `param list/get/set`, `service call`, `app list/info/graph/run`, `bag …`, common options |
| [Record & replay (MCAP)](bag.md) | `srf bag` in depth — record, replay, export and report; in-app recording (`srf::bag::Recorder`) and replay (`Player`) |
| [Architecture](architecture.md) | Parts, threads, the course of a recording and a replay |

Figures and screenshots are in [`images/`](images/).

## Elsewhere

| Repo | Docs |
|---|---|
| [srf-engine](https://github.com/dooboostore-robotics/srf-engine#readme) | [Engine guide](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README.md) (Node · topics and QoS · executor · TF · parameters · services · actions · logging) · [Peer networking](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md) |
| | [Built-in nodes](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/nodes/README.md) (which node is in which repository) |
| [srf-nav](https://github.com/dooboostore-robotics/srf-nav#readme) | [Navigation (nav2)](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/nav2/README.md) (costmap · planners · controllers · behaviors · BT navigator) · [navigator](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/navigator.md) · [velocity_smoother](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/velocity_smoother.md) · [collision_monitor](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/collision_monitor.md) · [frontier_explorer](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/frontier_explorer.md) |
| [srf-manipulation](https://github.com/dooboostore-robotics/srf-manipulation#readme) | [Arm planning (moveit)](https://github.com/dooboostore-robotics/srf-manipulation/blob/main/docs/moveit/README.md) (move_group · kinematics · planners · controllers) · arm servo · arm chain |
| [srf-map](https://github.com/dooboostore-robotics/srf-map#readme) | [map_server](https://github.com/dooboostore-robotics/srf-map/blob/main/docs/map_server.md) · [map_saver](https://github.com/dooboostore-robotics/srf-map/blob/main/docs/map_saver.md) · [map_catalog](https://github.com/dooboostore-robotics/srf-map/blob/main/docs/map_catalog.md) · [map_marker](https://github.com/dooboostore-robotics/srf-map/blob/main/docs/map_marker.md) · [map_io](https://github.com/dooboostore-robotics/srf-map/blob/main/docs/map_io.md) |
| [srf-cartographer](https://github.com/dooboostore-robotics/srf-cartographer#readme) | 2D SLAM |
| [srf-localization](https://github.com/dooboostore-robotics/srf-localization#readme) | [diff_drive_odometry](https://github.com/dooboostore-robotics/srf-localization/blob/main/docs/diff_drive_odometry.md) · [ekf](https://github.com/dooboostore-robotics/srf-localization/blob/main/docs/ekf.md) |
| [srf-tf](https://github.com/dooboostore-robotics/srf-tf#readme) | [robot_state_publisher](https://github.com/dooboostore-robotics/srf-tf/blob/main/docs/robot_state_publisher.md) · [tf_echo](https://github.com/dooboostore-robotics/srf-tf/blob/main/docs/tf_echo.md) |
| [srf-control](https://github.com/dooboostore-robotics/srf-control#readme) | [Hardware control](https://github.com/dooboostore-robotics/srf-control/blob/main/docs/control.md) · [joint_state_broadcaster](https://github.com/dooboostore-robotics/srf-control/blob/main/docs/joint_state_broadcaster.md) |
| [srf-mux](https://github.com/dooboostore-robotics/srf-mux#readme) | [twist_mux](https://github.com/dooboostore-robotics/srf-mux/blob/main/docs/twist_mux.md) |
| [srf-drone-swarm](https://github.com/dooboostore-robotics/srf-drone-swarm#readme) | — |
| [srf-teleop](https://github.com/dooboostore-robotics/srf-teleop#readme) | [leader_follower](https://github.com/dooboostore-robotics/srf-teleop/blob/main/docs/leader_follower.md) |
| [srf-imu](https://github.com/dooboostore-robotics/srf-imu#readme) | [imu_merge](https://github.com/dooboostore-robotics/srf-imu/blob/main/docs/imu_merge.md) |
| [srf-lidar](https://github.com/dooboostore-robotics/srf-lidar#readme) | [lidar_merge](https://github.com/dooboostore-robotics/srf-lidar/blob/main/docs/lidar_merge.md) |
| [srf-point-cloud](https://github.com/dooboostore-robotics/srf-point-cloud#readme) | [point_cloud_merge](https://github.com/dooboostore-robotics/srf-point-cloud/blob/main/docs/point_cloud_merge.md) |
| [srf-point-cloud-reconstruction](https://github.com/dooboostore-robotics/srf-point-cloud-reconstruction#readme) | 3D surface, objects and splats from point clouds |
| [srf-scheduler](https://github.com/dooboostore-robotics/srf-scheduler#readme) | cron scheduler |
| [srf-system-agent](https://github.com/dooboostore-robotics/srf-system-agent#readme) | Machine status, commands, terminal |
| [srf-viz](https://github.com/dooboostore-robotics/srf-viz#readme) | Viewers: [Web](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/web.md) · [Qt plugins](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/qt-plugins.md) · [Terminal (TUI)](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/tui.md) |
| [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator#readme) | World · robot · sensors · immutable snapshots · ground-truth view · headless |
| [srf-twin](https://github.com/dooboostore-robotics/srf-twin#readme) | Digital twin on top of the simulator |
| [srf-gym](https://github.com/dooboostore-robotics/srf-gym#readme) | Tools for learning in the simulator |
| [opencr-srf](https://github.com/dooboostore-robotics/opencr-srf#readme) · [lds03-srf](https://github.com/dooboostore-robotics/lds03-srf#readme) · [realsense-srf](https://github.com/dooboostore-robotics/realsense-srf#readme) · [picam-srf](https://github.com/dooboostore-robotics/picam-srf#readme) · [iphone-srf](https://github.com/dooboostore-robotics/iphone-srf#readme) · [android-srf](https://github.com/dooboostore-robotics/android-srf#readme) | Hardware drivers |
| [data-studio](https://github.com/dooboostore-robotics/data-studio#readme) | Robot learning data: labels and datasets · [session format](https://github.com/dooboostore-robotics/data-studio/blob/main/docs/session-format.md) |
| [ros2-bridge-srf](https://github.com/dooboostore-robotics/ros2-bridge-srf#readme) | ROS 2 bridge — topics, services, actions ↔ rviz2 · nav2 · `ros2` CLI |
| [srf-examples](https://github.com/dooboostore-robotics/srf-examples#readme) | Complete robot workspaces |

## Documentation rules

- **Code is the source of truth**: copy parameter names, defaults, topics and services verbatim from the code (`declare_parameter`, `create_service` …). When the code changes, update the docs in the same commit.
- **Keep it simple, use diagrams**: one-line summary → when to use it → diagram (Mermaid) → how it works → interface tables → usage examples → caveats and limits → related docs → source location.
- **Each repo keeps its own docs**: in its `docs/` folder (and `README.md`). Link within a repo with relative paths, across repos with full GitHub URLs.
