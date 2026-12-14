# SRF Documentation

All SRF (Simple Robot Framework) documentation lives in this one folder. If you are new, read it top to bottom.

```mermaid
flowchart LR
  START(["New here"]) --> README["Repository README<br/>Quick start · First node"]
  README --> ENGINE["Engine concepts<br/>Node · Topics · QoS · Execution model"]
  ENGINE --> NET["Peer networking<br/>Robot to robot · Process to process"]
  ENGINE --> NODES["Built-in nodes<br/>SLAM · Maps · Nav · Arm · Scheduling"]
  NET --> TOOLS["Tools<br/>srf command · Recording"]
  NODES --> SIM["Simulator"]
  NODES --> VIZ["Viewers<br/>Web · Qt · Terminal"]
  NET --> BRIDGE["ROS 2 bridge"]
  ENGINE --> BENCH["Performance (vs ROS 2)"]
```

## Getting started

| Document | Contents |
|---|---|
| [Repository README](../README.md) | Philosophy, quick start, first node, what's included |
| [Engine concepts](engine/README.md) | Context · Node · Topics and QoS · Executor and per-node strands · Timers · Parameters · Services · Actions · TF · URDF · Messages · Logging · Extensions · Utilities |
| [**Peer networking (PeerNetwork)**](peer-network.md) | Robot to robot, process to process: discovery · connection lifecycle · security · byte-level message layout · send scheduling · fleet-wide flooding and loop prevention · services and actions · validation · comparison with ROS 2 |

## Engine — built-in nodes

| Area | Documents |
|---|---|
| Full list | [Built-in nodes at a glance](engine/nodes/README.md) |
| Localization · Maps | [cartographer (SLAM)](engine/nodes/cartographer.md) · [ekf](engine/nodes/ekf.md) · [diff_drive_odometry](engine/nodes/diff_drive_odometry.md) · [map_server](engine/nodes/map_server.md) · [map_saver](engine/nodes/map_saver.md) · [map_catalog (persists last map and pose)](engine/nodes/map_catalog.md) · [map_marker (markers and zones)](engine/nodes/map_marker.md) · [map_io](engine/nodes/map_io.md) |
| Exploration · Driving | [frontier_explorer](engine/nodes/frontier_explorer.md) · [navigator](engine/nodes/navigator.md) · [twist_mux](engine/nodes/twist_mux.md) · [velocity_smoother](engine/nodes/velocity_smoother.md) · [collision_monitor](engine/nodes/collision_monitor.md) |
| Navigation (Nav2) | [Overview](engine/nodes/nav2/README.md) · [bt_navigator](engine/nodes/nav2/bt_navigator.md) · [planner_server](engine/nodes/nav2/planner_server.md) · [controller_server](engine/nodes/nav2/controller_server.md) · [behavior_server](engine/nodes/nav2/behavior_server.md) · [costmap](engine/nodes/nav2/costmap.md) · [Local controllers](engine/nodes/nav2/controllers.md) · [Global planners](engine/nodes/nav2/planners.md) |
| Arm (MoveIt) | [Overview](engine/nodes/moveit/README.md) · [move_group](engine/nodes/moveit/move_group.md) · [Planners](engine/nodes/moveit/planners.md) · [Kinematics](engine/nodes/moveit/kinematics.md) · [Controllers](engine/nodes/moveit/controllers.md) |
| Hardware control | [Overview (Control · ControllerManager)](engine/control/README.md) · [joint_state_broadcaster](engine/control/joint_state_broadcaster.md) · [joint_trajectory_controller](engine/control/joint_trajectory_controller.md) · [forward_command_controller](engine/control/forward_command_controller.md) · [diff_drive_controller](engine/control/diff_drive_controller.md) |
| Robot model · TF | [robot_state_publisher](engine/nodes/robot_state_publisher.md) · [tf_echo](engine/nodes/tf_echo.md) |
| Scheduling | [scheduler (crontab · persistence · per-run logs)](engine/nodes/scheduler.md) |

## Tools · Simulator · Viewers · Bridges

| Document | Contents |
|---|---|
| [Tools](tools/README.md) | [srf command (topic · service · bag · discover)](tools/srf-cli.md) · [Record & replay (MCAP)](tools/bag.md) |
| [Simulator (srf-simulator repo)](https://github.com/dooboostore-robotics/srf-simulator#readme) | World · robot · sensors · immutable snapshots · ground-truth view · headless |
| [Viewers](viz/README.md) | [Web](viz/web.md) · [Qt](viz/qt.md) · [Terminal (TUI)](viz/tui.md) |
| [Bridges](bridges/README.md) | [ROS 2 bridge](bridges/ros2.md) |
| [Performance](benchmarks/README.md) | SRF vs ROS 2 under identical conditions · methodology · result data |

Figures and screenshots are in [`images/`](images/).

## Documentation rules

- **Code is the source of truth**: copy parameter names, defaults, topics and services verbatim from the code (`declare_parameter`, `create_service` …). When the code changes, update the docs in the same commit.
- **Keep it simple, use diagrams**: one-line summary → when to use it → diagram (Mermaid) → how it works → interface tables → usage examples → caveats and limits → related docs → source location.
- **One place**: docs live only in `documents/`. Each directory's `README.md` holds a single line pointing here.
