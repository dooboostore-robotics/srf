# Simulator (simulator)

> **In one line**: a lightweight 2.5D simulator that runs the **same robot stack** as the real robot, no hardware needed. The core steps a caller-built `World` and robot at a fixed rate and produces only **immutable snapshots** for the display to read. Topic wiring (`cmd_vel`, `scan` …) is attached by the app as "hardware stubs".

![Simulator truth view — maze world, TurtleBot3, pucks, noise-free lidar (red dots)](../images/simulator-truth-view.png)

*Truth view of the `srf_simulator` demo. The top-left HUD shows simulation time, true pose, command and wheel angles. Red dots are the noise-free lidar.*

## When to use it

- To run navigation, SLAM or control nodes without a robot, or without worrying about breaking one
- To recreate **the same situation every time** with the same seed for regression tests (`--seed`)
- To toggle sensor noise (encoder slip, IMU bias, lidar dropout) and see how well an algorithm holds up (`--no-noise`)
- To compare the truth (simulator) and what the robot believes (EKF, map) **side by side**

If you need physics-engine accuracy (joint dynamics, friction cones, 3D collision), use a tool like Gazebo or Isaac. This simulator stops at **circle/box collisions on a floor plane + ray casting**.

## Diagram — simulation loop and engine topics

```mermaid
flowchart LR
  subgraph SIM["Simulation thread (SimulationRunner, default 100 Hz)"]
    direction TB
    POST["Tasks queued with post()<br/>(e.g. moving a puck from the UI)"] --> STEP["World::step(dt)<br/>① tick() each object<br/>② object-object collisions<br/>③ push out of walls"]
    STEP --> LIS["listener<br/>· SimulatedTimeSource.set(world.time)<br/>· SnapshotRecorder.record()"]
  end
  subgraph ROBOT["TurtleBot (SimulatorRobot)"]
    TICK["tick(): integrate differential drive<br/>sample lidar 10 Hz · IMU 100 Hz<br/>(+ noise)"]
  end
  STEP -.-> TICK
  LIS --> STORE[("SnapshotStore<br/>shared_ptr&lt;const Snapshot&gt;")]
  STORE --> VIEW["Qt truth view<br/>SimulatorWindow (33 ms)"]

  subgraph APP["Demo app glue (apps/demo)"]
    BR["RobotBridge node"]
    MP["MapPublisher node"]
  end
  TICK -- "scan / imu callbacks" --> BR
  BR -- "scan, imu, joint_states(50 Hz)" --> ENG(("SRF engine<br/>topics"))
  ENG -- "cmd_vel" --> BR
  BR -- "set_command()" --> TICK
  MP -- "map (latched), tf_static map→odom,<br/>slam_status" --> ENG
  VIEW -- "W/A/S/D → cmd_vel" --> ENG
  ENG --> NODES["Robot stack (same nodes as the real robot)<br/>DiffDriveOdometry → odom<br/>Ekf → odometry/filtered, tf<br/>RobotStatePublisher → tf_static, robot_description"]
  ENG --> VIZ["Viewers (Qt / Web / TUI)"]
```

The key point is that **the two worlds are separate**.

| | Truth (simulator core) | What the robot knows (SRF topics) |
|---|---|---|
| Produced by | `World`, `SimulatorRobot` | the app's hardware stub (`RobotBridge`) + robot nodes |
| Noise | none | added by the stub / robot model |
| Viewed in | `SimulatorWindow` (truth view) | `VizWindow` / web / TUI |
| Knows about topics | **no** (independent of srf topics) | yes |

## Running the demo — `srf_simulator`

A demo that puts a TurtleBot3 Waffle Pi in a maze world and attaches the same nodes as the real robot (odometry, EKF, robot_state_publisher). Two windows open: the truth view and the [Qt viewer](../viz/qt.md).

```bash
cmake -S srf -B build -DCMAKE_BUILD_TYPE=Release -DSRF_BUILD_EXAMPLES=ON   # requires Qt6
cmake --build build --target srf_simulator -j
./build/simulator/srf_simulator                       # two windows + keyboard driving
./build/simulator/srf_simulator --server 9000         # let other devices (web viewer, srf command) connect
```

![Qt viewer of the same demo — drawn only from topics the robot published (map, scan, TF, URDF)](../images/viz-qt-3d.png)

*The Qt viewer at the same moment. Unlike the truth view, it draws only what the robot published on topics (map, noisy scan, EKF pose, URDF).*

| Option | Default | Meaning |
|---|---|---|
| `--server PORT` | off | Listen on `0.0.0.0:PORT` via PeerNetwork. The [web viewer](../viz/web.md), [srf command](../tools/srf-cli.md) and [TUI](../viz/tui.md) connect here |
| `--pucks N` | 10 | Number of pucks to scatter (plus one separate thin graspable cylinder) |
| `--seed N` | 42 | Random seed for puck placement and noise |
| `--no-noise` | (noise on) | Turn off sensor noise |
| `--zoom DIST` | — | Camera distance for both views |
| `--duration SEC` | infinite | Exit after this time |
| `--screenshot PATH` | — | After `duration` (default 4 s), save the Qt viewer window as PNG and exit |
| `--screenshot-sim PATH` | — | Same, for the truth view |
| `--headless` | — | Exit after 4 s if `--duration` is not given (see "Caveats" below) |
| `-h`, `--help` | | Usage |

In screenshot mode or with `--duration`, the robot starts circling at `v=0.16, w=0.28` right away (that is how the images above were taken).

```bash
# How to retake the images in this document
./build/simulator/srf_simulator --duration 8 --screenshot viz.png --screenshot-sim truth.png
```

### Truth view controls

| Input | Action |
|---|---|
| `W/A/S/D`, arrows | Drive (published on the `cmd_vel` topic — does not touch the robot directly) |
| `Q` / `Z` | Drive speed ×1.25 / ÷1.25 (0.25–4×) |
| `F` | Toggle follow robot |
| `L` | Toggle lidar display |
| `C` or `R` | Reset camera |
| Drag / wheel | Rotate / zoom |
| `Alt`+drag | Move a puck (`Alt+Shift` for height) |
| `Esc` | Close window |

### Topics published by the demo

| Topic | Type | Publisher | Rate |
|---|---|---|---|
| `scan` | `sensor_msgs/LaserScan` (360 beams, 0.12–3.5 m) | RobotBridge | 10 Hz |
| `imu` | `sensor_msgs/Imu` | RobotBridge | 100 Hz |
| `joint_states` | `sensor_msgs/JointState` (wheels) | RobotBridge | 50 Hz |
| `cmd_vel` (subscribed) | `geometry_msgs/Twist` | RobotBridge | — |
| `map` | `nav_msgs/OccupancyGrid` (0.05 m) | MapPublisher | latched |
| `slam_status` | `std_msgs/String` = `localization` | MapPublisher | latched |
| `tf_static` | `map → odom` + URDF fixed joints | MapPublisher, robot_state_publisher | latched |
| `robot_description` | URDF string | robot_state_publisher | latched |
| `odom` | `nav_msgs/Odometry` | diff_drive_odometry (wheel encoders) | |
| `odometry/filtered`, `tf` | EKF output (odom + IMU angular velocity) | ekf_filter_node | |

Time comes from `SimulatedTimeSource`. The world time becomes the engine clock at every step, so node `now()` and timers follow simulation time.

## Sensors

| Sensor | Implementation | Noise (`noisy=true`) |
|---|---|---|
| Lidar (LDS-01) | `World::ray_distances()` — ray casts against wall boxes + cylinder objects that span the sensor height. 360 beams, 10 Hz, 0.12–3.5 m, mount x=-0.064 m · height 0.132 m | range σ 0.01 m, 1% dropout |
| IMU (MPU-9250) | Body angular velocity and acceleration, 100 Hz | gyro σ 0.01 + bias 0.005 + bias random walk, accel σ 0.05 + bias 0.02 |
| Wheel encoders | Wheel angle (4096-tick quantization) → `joint_states` | left/right slip σ 0.05, scale -1% / +1.5% |
| Camera | **none** | — |

The lidar respects object height: pucks lower than the sensor are invisible to it, as are held objects (`held`) and objects carried on the robot (`on_robot`).

## Architecture and how it works

```mermaid
classDiagram
  class World {
    +add_wall(Wall)
    +add(unique_ptr~WorldObject~, pose?) WorldObject*
    +step(dt)
    +ray_distance(x, y, angle, height)
    +ray_distances(x, y, angles, height, out)
    +push_out(x, y, radius)
    +walls() / objects() / time()
  }
  class WorldObject {
    pose, radius, height, z
    mass, friction
    is_static, movable, graspable, held, on_robot
    sides, color
    +tick(time, dt)
    +kind() string
  }
  class SimulatorRobot {
    <<abstract>>
    +state() RobotState
  }
  class Simulator {
    +Simulator(Context&, World&, SimulatorRobot&, SimulatorOptions)
    +start() / stop()
    +runner() SimulationRunner&
    +snapshots() SnapshotStore&
  }
  class SimulationRunner {
    +add_listener(fn)
    +post(fn)
    +step_once()
  }
  class SnapshotStore {
    +set(shared_ptr~const SimulatorSnapshot~)
    +latest()
  }
  World "1" o-- "*" WorldObject
  WorldObject <|-- SimulatorRobot
  SimulatorRobot <|-- TurtleBot
  WorldObject <|-- Puck
  WorldObject <|-- BoxObstacle
  WorldObject <|-- CylinderObstacle
  World <|-- MazeWorld
  World <|-- RoomWorld
  Simulator --> World
  Simulator --> SimulationRunner
  Simulator --> SnapshotStore
```

- **`World`** — axis-aligned wall boxes (`Wall`) and objects. `step(dt)` runs ① `tick()` on every object ② circle-circle collisions (moving objects push each other) ③ push out of walls, in that order. Independent of srf topics.
- **`WorldObject`** — one cylinder/prism on the floor. `sides` of 3, 4, 6 or 32 draws a triangle, square, hexagon or circle; 0 leaves it out of the snapshot.
- **`SimulatorRobot`** — `WorldObject` + `state()` (command, joints, true lidar, 3D pieces for display `RobotVisual`). The robot moves itself, so `movable=false`.
- **`SimulationRunner`** — a thread that steps the world at a fixed interval, paced to real time. **Only this thread touches the world.** Other threads (UI etc.) queue work with `post(task)`, which runs before the next step.
- **`Simulator`** — takes `World&` + `SimulatorRobot&` and connects the Runner and `SnapshotRecorder`. The constructor throws if the robot was not first added with `World::add()`. `SimulatorOptions::step_hz` defaults to 100.
- **Immutable snapshots** — every step builds a new `SimulatorSnapshot` (time, robot pose/command/wheels, object list, true lidar, RobotVisual) and swaps it in as `shared_ptr<const …>`. The display (Qt thread) just grabs the pointer with `latest()`, so it never blocks the simulation and never sees torn values.
- **Qt truth view** — `SimulatorWindow` (separate library `srf::simulator_qt`) draws the latest snapshot with QPainter every 33 ms. The core knows nothing about Qt. A side panel (`QWidget`) can be injected.
- **Headless** — `srf::simulator` (core) and `srf::simulator_assets` build without Qt. For tests or training without a display, link only the core and run `Simulator` (`simulator/tests/test_sim.cpp` does this).

| CMake target | Contents | Depends on |
|---|---|---|
| `srf::simulator` | World / Runner / Snapshot / Simulator | `srf::core` (no Qt) |
| `srf::simulator_assets` | MazeWorld, RoomWorld, Puck, Box/CylinderObstacle, TurtleBot | `srf::simulator` |
| `srf::simulator_qt` | SimulatorWindow (truth view) | Qt6 |
| `srf_simulator` | Demo app | the above + `srf::viz`, `SRF_BUILD_EXAMPLES=ON` |

## Extending — your own world and robot

### Building a world

```cpp
#include "srf/simulator/world.hpp"
#include "srf/simulator/objects/obstacle.hpp"

class MyWorld final : public srf::simulator::World {
 public:
  MyWorld() {
    add_wall({0.0,  2.0, 2.0, 0.025, 0.25});   // center_x, center_y, half_x, half_y, height
    add_wall({0.0, -2.0, 2.0, 0.025, 0.25});
    add(std::make_unique<srf::simulator::CylinderObstacle>(0.15, 0.4, std::array{0.9, 0.3, 0.3}),
        srf::msgs::Pose2D{1.0, 0.5, 0.0});
  }
};
```

Ready-made worlds: `MazeWorld(puck_count, seed)` (4.48 × 6.37 m maze + pucks), `RoomWorld(width, height, wall_height, wall_thickness)` (empty rectangular room).

### Building a robot

```cpp
#include "srf/simulator/robot.hpp"

class MyRobot final : public srf::simulator::SimulatorRobot {
 public:
  MyRobot() { radius = 0.2; height = 0.15; }
  void tick(double time, double dt) override {
    // integrate pose from the command, sample sensors (ray cast via World* world: world->ray_distances(...))
  }
  srf::simulator::RobotState state() const override {
    srf::simulator::RobotState s;
    // fill s.scan_ranges, s.scan_pose, s.visuals (Box/Cylinder pieces)
    return s;
  }
};
```

### Attaching to the engine

```cpp
MyWorld world;
auto* robot = static_cast<MyRobot*>(world.add(std::make_unique<MyRobot>()));   // add to the world first

srf::simulator::Simulator simulator(app.context(), world, *robot);   // if the Context uses SimulatedTimeSource, the clock follows too
simulator.start();
auto snapshot = simulator.snapshots().latest();                     // for display / telemetry
```

The app wires up topics. To use the same robot stack as the real robot, write simulation stub nodes with **the same topic interface** as the real hardware drivers — the demo's `apps/demo/robot_bridge.cpp` is an example (`cmd_vel` → `set_command`, sensor callbacks → `scan`/`imu`, timer → `joint_states`). The stub (or robot model) adds sensor noise; the truth view draws the noise-free snapshot.

To attach a panel to the truth view:

```cpp
auto* arm_panel = new ArmPanel(robot);  // a QWidget built by the app
srf::simulator::SimulatorWindow window(world.walls(), simulator.snapshots(), node, "cmd_vel", {arm_panel});
```

## Caveats and limits

- **2.5D**: collisions only between circles (objects) and axis-aligned boxes (walls) on the floor plane. No rotated walls, slopes or joint dynamics.
- **No camera sensor**: only lidar, IMU and wheel encoders.
- The demo's `--headless` does not hide windows (Qt windows still open; it only sets the exit time to 4 s). On a machine without a display, use `QT_QPA_PLATFORM=offscreen` or build your own app that links only the core.
- Instead of SLAM, the demo assumes the map is known and publishes `map → odom` as a static TF.
- `SimulationRunner` on its own defaults to 60 Hz; through `Simulator` it uses `SimulatorOptions::step_hz` (default 100 Hz).
- It runs paced to real time. If steps fall slightly behind, it runs several back to back to catch up; if it falls more than 250 ms behind, it drops that time instead of catching up (there is no faster-than-real-time mode; to run faster, call `step_once()` yourself).

## Related documents

- [Viewers (viz)](../viz/README.md) — Qt / web / TUI viewers to attach to the simulator
- [srf command](../tools/srf-cli.md), [recording and playback](../tools/bag.md) — record simulation data for regression tests
- [Engine concepts](../engine/README.md) — Context, time sources, nodes
- [Peer network](../peer-network.md) — connect to other devices with `--server`

## Source locations

- `simulator/include/srf/simulator/` — `world.hpp`, `robot.hpp`, `runner.hpp`, `snapshot.hpp`, `simulator.hpp`, `simulator_window.hpp`
- `simulator/core/` — core implementation + Qt truth view
- `simulator/worlds/`, `simulator/objects/`, `simulator/robots/turtlebot/` (includes URDF) — ready-made assets
- `simulator/apps/demo/` — `srf_simulator` demo (`main.cpp`, `robot_bridge.*`, `map_publisher.*`)
- `simulator/tests/test_sim.cpp`
