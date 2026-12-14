# SRF Documentation

Docs for this repo — the `srf` command and the `srf::bag` recording library — plus where to find the rest. Command-line tools that attach from outside to **watch, record and call** a robot without changing a single line of robot code.

```mermaid
flowchart LR
  subgraph PC["My PC / laptop"]
    CLI["srf (one command)<br/>topic · service · bag · discover"]
    FILE[("run1.mcap")]
  end
  subgraph ROBOT["Robot (SRF app, --port 9000)"]
    NODES["Nodes<br/>scan · odom · tf · rosout …"]
  end
  CLI <-- "PeerNetwork (TCP)" --> NODES
  CLI -- "bag record" --> FILE
  FILE -- "bag play" --> CLI
  ROBOT -. "UDP announce (discover)" .-> CLI
```

## In this repo

| Document | Contents |
|---|---|
| [Repository README](../README.md) | Philosophy, the srf family, quick start, build |
| [srf command](srf-cli.md) | The full `srf` command — `topic list/hz/echo`, `service call`, `discover`, `bag …`, common options |
| [Record & replay (MCAP)](bag.md) | `srf bag` in depth — record, replay, export and report; in-app recording (`srf::bag::Recorder`) and replay (`Player`) |

Figures and screenshots are in [`images/`](images/).

## Elsewhere

| Repo | Docs |
|---|---|
| [srf-engine](https://github.com/dooboostore-robotics/srf-engine#readme) | [Engine guide](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README.md) (Node · topics and QoS · executor · TF · parameters · services · actions · logging) · [Peer networking](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md) |
| | [Built-in nodes](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/nodes/README.md) (SLAM · map files and markers · scheduling) · [Hardware control](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/control/README.md) |
| | [Performance (SRF vs ROS 2)](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/benchmarks.md) |
| [srf-nav](https://github.com/dooboostore-robotics/srf-nav#readme) | [Navigation (nav2)](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/nav2/README.md) (costmap · planners · controllers · behaviors · BT navigator) · [navigator](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/navigator.md) · [velocity_smoother](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/velocity_smoother.md) · [collision_monitor](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/collision_monitor.md) · [map_server](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/map_server.md) · [map_saver](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/map_saver.md) · [map_catalog](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/map_catalog.md) · [frontier_explorer](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/frontier_explorer.md) |
| [srf-manipulation](https://github.com/dooboostore-robotics/srf-manipulation#readme) | [Arm planning (moveit)](https://github.com/dooboostore-robotics/srf-manipulation/blob/main/docs/moveit/README.md) (move_group · kinematics · planners · controllers) · arm servo · arm chain |
| [srf-viz](https://github.com/dooboostore-robotics/srf-viz#readme) | Viewers: [Web](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/web.md) · [Qt plugins](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/qt-plugins.md) · [Terminal (TUI)](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/tui.md) |
| [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator#readme) | World · robot · sensors · immutable snapshots · ground-truth view · headless |
| [ros2-bridge-srf](https://github.com/dooboostore-robotics/ros2-bridge-srf#readme) | ROS 2 bridge — topics, services, actions ↔ rviz2 · nav2 · `ros2` CLI |
| [srf-examples](https://github.com/dooboostore-robotics/srf-examples#readme) | Complete robot workspaces |

## Documentation rules

- **Code is the source of truth**: copy parameter names, defaults, topics and services verbatim from the code (`declare_parameter`, `create_service` …). When the code changes, update the docs in the same commit.
- **Keep it simple, use diagrams**: one-line summary → when to use it → diagram (Mermaid) → how it works → interface tables → usage examples → caveats and limits → related docs → source location.
- **Each repo keeps its own docs**: in its `docs/` folder (and `README.md`). Link within a repo with relative paths, across repos with full GitHub URLs.
