# Web viewer (viz/web)

> **In one line**: a small C++ gateway (`srf_viz_web`) that attaches to the robot, serves the page over HTTP, and relays topics, commands and RPC over WebSocket. With **just a browser** and nothing to install, you can view maps, 3D, scans and URDF, set goals, drive, and edit map markers and schedules. Every panel is a JS plugin.

![Web viewer — 2D map, Navigation panel, topic list with Hz](../images/viz-web-map-navigation.png)

*The web viewer attached to the simulator demo (`srf_simulator --server 9310`). Left: Displays and Topics (actual Hz); center: map + scan + TF; right: plugin tabs.*

## When to use it

- To view the robot from a laptop, tablet or phone with nothing to install (on the same network: `http://ROBOT_IP:8080`)
- When several people watch the same robot at once (many browsers → one gateway → one robot connection)
- When you need an **editing UI**, e.g. for map markers and zones or schedules
- When you want to add a project-specific panel as a single JS file

If you need desktop performance or MoveIt-style panels, use the [Qt viewer](qt.md); if all you have is an SSH terminal, use the [TUI](tui.md). For a comparison, see the [viz overview](README.md).

## Diagram

```mermaid
flowchart LR
  subgraph BROWSER["Browser (one or more)"]
    APP["app.js<br/>Map · 3D · Displays · Topics"]
    PLG["plugins/*.js<br/>slam · navigation · teleop<br/>diagnostics · markers · scheduler · resources"]
    PLG -- "host API" --> APP
  end
  subgraph GW["srf_viz_web (gateway)"]
    HTTP["HttpServer<br/>GET /, /plugins.json, static files<br/>/ws WebSocket"]
    LINK["ContextLink<br/>topics ↔ frames"]
    RPC["WebRpc<br/>JSON RPC worker"]
    CTX(("Context<br/>+ PeerNetwork"))
    HTTP --- LINK --- CTX
    HTTP --- RPC --- CTX
  end
  ROBOT["Robot SRF app<br/>(--port 9000)"]
  APP <-- "binary: kFrameTopic(1) ↓ / kFramePublish(2) ↑" --> HTTP
  APP <-- "text: JSON RPC · events · robot status" --> HTTP
  CTX <-- "PeerNetwork (TCP)<br/>topic subscriptions · services · actions" --> ROBOT
```

## Usage

```bash
cmake --build build --target srf_viz_web -j
./build/viz/web/srf_viz_web --robot 192.168.0.10:9000            # → http://localhost:8080/
./build/viz/web/srf_viz_web --robot 127.0.0.1:9310 --port 8110 --bind 127.0.0.1
```

| Option | Default | Meaning |
|---|---|---|
| `--robot HOST[:PORT]` | `127.0.0.1:9000` | Robot to connect to (port defaults to 9000 if omitted or invalid) |
| `--token TOKEN` | — | When the robot requires token authentication |
| `--port PORT` | `8080` | Web server port (1–65535) |
| `--bind ADDRESS` | `0.0.0.0` | Address to listen on. `127.0.0.1` to view from this PC only |
| `--www DIR` | `viz/web/www` in the source tree | Static files folder (`share/srf/viz-web` when installed) |
| `-h`, `--help` | | Usage |

Unknown arguments are an error. Unlike the `srf` command, it does not read the `SRF_ROBOT` / `SRF_TOKEN` environment variables.

### Screen

| Area | Contents |
|---|---|
| Top bar | WebSocket and robot connection status, `Fit` (fit map), follow robot, cursor coordinates |
| Left: Displays | Grid, Map, Global/Local costmap, Laser scan, Plan, Local plan, Robot model, URDF visual/collision, TF axes, Odom, Odometry filtered (+ entries added by plugins, e.g. Map zones / Map markers) |
| Left: Topics | Topics the gateway knows, with kind, source (core / plugin name), live Hz and a subscribe toggle. Click a name for details (image below) |
| Center | `Map` (2D) / `3D` tabs (plugins can add tabs) |
| Right | Plugin tabs |

| Input | 2D map | 3D |
|---|---|---|
| Drag | Pan | Left: rotate, right/Shift: pan |
| Wheel | Zoom | Zoom |
| Click | 2D goal (when a mode is selected in Navigation) | — |
| `W/A/S/D` | Drive (`cmd_vel_teleop`) | 〃 |

The current tab, Displays and follow state are kept in the URL (`?view=map&tab=navigation&displays=grid,map,…&follow=1`), so they survive a reload.

![3D tab — URDF, TF axes, scan, map points, Teleop panel](../images/viz-web-3d-teleop.png)

![Topic details — kind, source, QoS, subscription, rate, message count](../images/viz-web-topic-detail.png)

## Core plugins

| id | Tab | What it does | Topics / RPC used |
|---|---|---|---|
| `slam` | SLAM / Map | Start/stop SLAM; list, load, save, delete and unload maps; toggle collision monitoring | `slam_status`, `map_list`, `map_name`, `map_status`, `collision_status` / `map/*` |
| `navigation` | Navigation | 2D Pose Estimate, single goal (path preview, go), multi-goal (waypoints), cancel, costmap parameters | `goal_status` / `nav/*`, `params/get`·`params/set` |
| `teleop` | Teleop | Direction buttons and STOP, speed sliders (0.05–0.30 m/s, 0.3–1.8 rad/s). Same speed as keyboard WASD | publishes `cmd_vel_teleop` |
| `diagnostics` | Diagnostics | Merges `DiagnosticArray` into the latest value per `status.name`, shown as OK/WARN/ERROR/STALE | `diagnostics` |
| `resources` | Resources | The device's CPU (per core), RAM, swap, GPU, VRAM and temperatures, this process's CPU and RSS, and a 2-minute graph. Colors change at 85/90% thresholds; after 4 s without data it shows `끊김` ("disconnected") | the `Resources` entry in `diagnostics` (`resource_monitor` node) |
| `markers` | `지도 마커 · 구역` (Map markers · zones) | Place, draw, edit and save named 3D poses (markers) and zones (polygon prisms, boxes, spheres; `keepout`/`speed`/`info`), shown in 2D and 3D | `map_markers` / `markers/upsert`·`remove`·`save` |
| `scheduler` | `스케줄` (Schedule) | Send action goals at set times, like crontab: task list, running instances, history; add, enable/disable, run now, cancel, delete | `scheduler/status` / `scheduler/call` |

- `srf_viz_web` enables `slam, navigation, teleop, diagnostics, markers, resources`. **It does not enable `scheduler`** — the gateway main of a project that has a scheduler node enables it with `register_core_web_plugins(registry, {..., "scheduler"})`.
- If a plugin creates no panels, its tab disappears.

![Map markers · zones panel](../images/viz-web-markers-panel.png)

Markers and zones placed for real (a project with a map_marker node):

![Map markers and zones (web Viz)](../images/map_markers.png)

## Architecture and how it works

### WebSocket frames

A single WebSocket (`/ws`) carries both **binary** and **text** frames.

| Direction | Type | Contents |
|---|---|---|
| Gateway → browser | binary `kFrameTopic = 1` | Topic message. body = `[u8 type][u16 topic_len][topic][u8 kind][payload]` (same `net_protocol.hpp` definition as PeerNetwork, minus the length prefix) |
| Browser → gateway | binary `kFramePublish = 2` | Published by the browser (`cmd_vel_teleop` Twist, JointState …). The gateway publishes to its local Context → PeerNetwork → robot. Twist uses `QOS_COMMAND`, everything else `QOS_DEFAULT` |
| Both | text | JSON RPC requests and responses, RPC events, robot status `{"type":"robot","connected":true}` |

`kind` is the message type number: Twist 1, String 2, TF 3, Scan 4, Imu 5, Odometry 6, JointState 7, Grid 8, Path 9, Diagnostics 10, Log 11, Pose 12, PoseCov 13, Empty 14, Bool 15, Image 17, ParameterEvent 18, MapMarkers 19 (1–63 reserved for SRF, 64–255 user types).

### Forwarded topics (forward_topics)

On startup the gateway subscribes to a default list and forwards it to browsers:

`tf`, `tf_static`, `robot_description`, `map`, `map_markers`, `scheduler/status`, `global_costmap/costmap`, `local_costmap/costmap`, `plan`, `local_plan`, `scan`, `imu`, `odom`, `odometry/filtered`, `joint_states`, `diagnostics`, `rosout`, `map_list`, `map_name`, `map_status`, `slam_status`, `goal_status`, `collision_status`

- A project main adds `{name, kind, QoS}` to `VizWebOptions::forward_topics` (same name overrides; source `project`).
- Browser plugins can also add topics at runtime via the RPC `topic/register` (source = plugin name).
- For **latched** QoS topics (maps, status strings, `tf_static` …) the gateway holds the last value and sends it **immediately even to browsers that connect late** (`tf_static` arrives split per publisher, so up to 64 of them are kept). The cache is cleared when the robot disconnects.
- High-rate topics are thinned to the display rate: `tf` 50 Hz, `joint_states` 30 Hz, `odom`·`odometry/filtered` 20 Hz, `local_plan` 10 Hz. With no browser connected, frames are not even built.

### JSON RPC

Low-rate commands (maps, parameters, actions) go as JSON RPC in text frames. A gateway worker thread receives them and turns them into **local/remote SRF service calls**.

```jsonc
// request (browser → gateway)
{"id": 7, "method": "scheduler/call", "params": {"method": "list", "params": {}}}
// response
{"id": 7, "ok": true,  "result": { ... }}
{"id": 7, "ok": false, "error": "unknown method: foo"}
// event during processing (Notify)
{"event": "progress", "params": { ... }}
```

| method | params | SRF service / action called |
|---|---|---|
| `topic/list` | — | gateway topic list (`name, kind, source, subscribed, qos`) |
| `topic/register` | `name, kind, qos(default/sensor/latched/command), source, subscribe` | add a topic to forward to browsers |
| `topic/subscribe`, `topic/unsubscribe` | `name` | toggle subscription |
| `nav/navigate_to_pose` | `x, y, yaw, frame(map)` | action `navigate_to_pose` |
| `nav/compute_path_to_pose` | 〃 | action `compute_path_to_pose` (preview) |
| `nav/navigate_through_poses` | `poses: [{x, y, yaw}…]` | action `navigate_through_poses` |
| `nav/compute_path_through_poses` | 〃 | action `compute_path_through_poses` |
| `nav/cancel` | — | cancel the active goal |
| `scheduler/call` | `method: add/update/remove/list/history/run/cancel`, `params: {...}` | service `scheduler/<method>` (String JSON ↔ String JSON) |
| `map/load` · `map/save` · `map/delete` | `name` | `map_catalog/load_map` · `save_map` · `delete_map` |
| `map/unload` | — | `map_catalog/unload_map` |
| `map/slam_mode` | `mode` | `map_catalog/set_slam_mode` |
| `markers/upsert` | `markers: [...]`, `zones: [...]` (same JSON shape as the `map_markers` topic) | `map_marker/upsert` |
| `markers/remove` | `names: [...]` | `map_marker/remove` |
| `markers/save` | `path` (empty = `markers.yaml` of the current map) | `map_marker/save` |
| `params/get` | `node, names: [...]` | `<node>/get_parameters` |
| `params/set` | `node, parameters: {name: value}` (reads the current type first to preserve int/double) | `<node>/set_parameters` |
| `controller/switch` | `start: [...], stop: [...], strictness` | `controller_manager/switch_controller` |
| `rl/reload` | — | `rl_nav_controller/reload` |

Requests are limited to 1 MiB; the queue holds 256 (oldest dropped on overflow). The default response timeout on the browser side is 10 s.

## Extending — plugins

### Writing a JS plugin

`www/plugins/battery.js`:

```js
import { row, setLevel } from './util.js';

export function init(host, entry) {
  const body = host.addPanel('Battery');          // one panel in this plugin's tab
  const volts = row(body, 'voltage');

  // with kind given, the gateway registers a subscription even for topics it doesn't know yet (2 = String; assumes the robot publishes a JSON string)
  host.onTopic('battery_status', (msg) => {
    const { voltage } = JSON.parse(msg.data);     // String arrives as { data: "..." }
    setLevel(volts, `${voltage.toFixed(2)} V`, voltage < 11 ? 'bad' : 'ok');
  }, { kind: 2, qos: 'latched' });

  host.addOverlay({                                // draw over the map (adds a toggle in Displays)
    key: 'battery_text', label: 'Battery',
    draw2d(ctx, { worldToScreen }) {
      const pose = host.robotPose();
      if (!pose) return;
      const p = worldToScreen(pose.x, pose.y);
      ctx.fillText('BAT', p.x + 12, p.y - 12);
    },
  });
}
```

The browser fetches `/plugins.json`, `import()`s each `module` and calls `init(host, entry)`. `/plugins.json` lists only what the gateway main put into the registry.

### host API

| Function | What it does |
|---|---|
| `addPanel(title)` → `HTMLElement` | Create a collapsible panel in this plugin's tab and return its body element |
| `addRow(parent, label, value?)` → value element | One label-value row |
| `addView({id, title})` → `{tab, panel, activate()}` | New view tab in the center (next to Map / 3D) |
| `addOverlay({key, label, visible, draw2d(ctx, {worldToScreen, screenToWorld, scale}), draw3d(ctx, {project3d})})` → dispose function | Draw over the 2D and 3D map |
| `captureMapClick(cb)` | Receive left clicks on the 2D map as `cb({x, y}, event)`; `null` releases |
| `onTopic(name, cb, {kind, qos}?)` → dispose function | Receive a topic. Called once immediately if a last value exists |
| `latest(name)` | Last value of a topic |
| `registerTopic({name, kind, qos, source, subscribe})`, `subscribeTopic(name)`, `unsubscribeTopic(name)`, `refreshTopics()` | Manage gateway topics |
| `rpc(method, params, timeoutMs=10000)` → `Promise` | JSON RPC (rejects on failure) |
| `onEvent(name, cb)` → dispose function | Receive events during RPC processing |
| `getParameters(node, names)`, `setParameters(node, params)` | `params/get` · `params/set` |
| `sendTwist(topic, linear, angular)`, `sendJointState(topic, names, positions)` | Publish from the browser |
| `setTeleopSpeed(linear, angular)` | Speed shared by keyboard and Teleop (0.03–0.30, 0.2–1.8) |
| `setGoalMode('move'\|'preview')`, `setGoalArmed(bool)`, `setPoseArmed(bool)`, `setMultiGoal(bool)` | Map-click goal modes |
| `onGoalSent(cb)`, `onPoseSent(cb)` | When a goal or initial pose is sent |
| `waypointCount()`, `clearWaypoints()`, `sendWaypoints(preview)`, `cancelNavigation()` | Waypoints |
| `robotPose()`, `lookup(target, source)` | Pose computed from TF `{x, y, yaw}` |
| `urdfPrimitives(filter)`, `urdfBoxes(filter)`, `urdfLinkFrames()`, `armPoints()`, `isArmLink(name)` | URDF information |
| `fitMap()`, `toast(text)`, `settings` | Fit view, notification, Displays settings object |
| `setArmTorque(on)`, `stopArm()`, `resetArm(target)`, `beep(freq, dur)` | Arm and buzzer RPCs (`arm/*`, `buzzer` — work only in projects that register those RPCs) |

`util.js` provides `element`, `row`, `button`, `buttonRow`, `input`, `select`, `setLevel` and `parseFields` for building panels quickly.

### Building a project gateway

To add plugins, topics or RPCs, the project owns its own main (same shape as `srf_viz_web`'s `main.cpp`):

```cpp
#include "srf/app.hpp"
#include "srf/viz_web/viz_web.hpp"
#include "srf/viz_web/viz_web_cli.hpp"

int main(int argc, char** argv) {
  srf::viz_web::VizWebOptions options;
  bool help = false;
  std::string error;
  if (!srf::viz_web::parse_viz_web_options(argc, argv, options, help, error)) return 1;
  if (help) return 0;
  options.overlay_root = MY_WWW_DIR;     // look in my www before the core www (same path → my file wins)
  options.forward_topics.push_back({"battery_status", srf::net::Kind::String, srf::QOS_LATCHED});

  srf::viz_web::VizWebPluginRegistry registry;
  srf::viz_web::register_core_web_plugins(registry, {"slam", "navigation", "teleop", "markers", "scheduler"});
  registry.add("battery", "Battery", "/plugins/battery.js");

  srf::net::PeerNetworkOptions network;
  network.name = "my_viz_web";
  network.add_server(options.robot_host, options.robot_port);
  network.token = options.token;
  srf::App app(nullptr, network);
  srf::viz_web::VizWeb web(std::move(options), std::move(registry), app.context());
  web.rpc().add("battery/reset", [&](const srf::Json& params, const srf::viz_web::WebRpc::Notify&) {
    return srf::Json::object();          // my RPC
  });
  if (!web.initialize(error)) return 1;
  return web.run();
}
```

```bash
cmake -S srf -B build -DSRF_VIZ_WEB_PROJECT_DIR=/path/to/my-ws/viz/web   # the CMakeLists.txt in that folder builds the app
```

```cmake
add_executable(my_viz_web main.cpp)
target_link_libraries(my_viz_web PRIVATE srf::viz_web)
```

## Caveats and limits

- **No authentication**: the web server itself has no login. With `--bind 0.0.0.0` (the default), anyone on the same network can open it and drive the robot. On untrusted networks use `--bind 127.0.0.1` + an SSH tunnel. It does not do HTTPS itself either (put a reverse proxy in front and connect via `wss://`).
- Keyboard and Teleop publish on `cmd_vel_teleop` (twist_mux teleop priority). In apps without twist_mux (e.g. the simulator demo) the robot will not move.
- Topics without a supported kind (types with no codec) cannot be forwarded. Also, the browser (`decodeFrame` in `app.js`) **decodes only built-in kinds (1–19)** — user types (64–255) reach the gateway but arrive at plugins as `null`. The easiest way to ship your own data is a String (JSON) topic.
- The Navigation panel reads parameters of the `global_costmap`/`local_costmap` nodes, so without a navigation stack it shows an error message (first image above).

## Related documents

- [viz overview — Qt / Web / TUI comparison](README.md)
- [Peer network](../peer-network.md) — how the gateway connects to the robot, tokens
- [Engine concepts](../engine/README.md) — topics, services, actions, QoS
- [Simulator (srf-simulator)](https://github.com/dooboostore-robotics/srf-simulator#readme) — a demo to view in the web viewer

## Source locations

- `viz/web/main.cpp` — `srf_viz_web`
- `viz/web/include/srf/viz_web/` — `viz_web.hpp` (VizWeb, VizWebOptions), `viz_web_cli.hpp`, `viz_web_plugins.hpp`, `context_link.hpp`, `web_rpc.hpp`, `http_server.hpp`, `websocket.hpp`
- `viz/web/core/` — implementation (`viz_web.cpp` default topic list, `web_rpc.cpp` default RPCs, `http_server.cpp` caching and thinning)
- `viz/web/www/` — `index.html`, `app.js` (host API), `style.css`, `plugins/*.js`
- `engine/include/srf/net/net_protocol.hpp` — frame types and kind numbers
