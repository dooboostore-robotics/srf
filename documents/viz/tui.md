# viz/tui — terminal viewer

A viewer you can use over SSH on the robot, or on a device without a desktop. It puts tabs on top of [FTXUI](https://github.com/ArthurSonzogni/FTXUI), and **every tab is a plugin**. The structure mirrors `viz/qt` (IVizPlugin/VizHost).

```bash
./build/viz/tui/srf_viz_tui --robot 127.0.0.1:9000 [--token T] [--plugins topics,log]
```

| Key | |
|---|---|
| `1`–`9` · mouse | Select tab |
| Arrows · Enter · wheel | Move within a tab |
| `q` · Ctrl+C | Quit (engine logs go to `$TMPDIR/srf_viz_tui.log` while it runs) |

## Core plugins

| id | Tab | What it does |
|---|---|---|
| `topics` | `토픽` (Topics) | The robot's topic list. Subscribes to **only the one** you select and shows rate, size, count and content (JSON). It never subscribes to everything, so cameras and maps don't saturate the link |
| `teleop` | `주행` (Drive) | `w/s` speed · `a/d` turn · space to stop. Sends on `cmd_vel_teleop` (twist_mux teleop priority) every 0.1 s |
| `log` | `로그` (Log) | Last 1000 lines of `rosout`. `d/i/w/e` for all/INFO+/WARN+/ERROR+ |
| `resources` | `자원` (Resources) | Gauges for the device's CPU, per-core, RAM, swap, GPU and VRAM, temperatures, this process's CPU and RSS, and a 60-second block graph. Reads the `Resources` entry in `diagnostics` (the `resource_monitor` node) |

## Writing a plugin

```cpp
#include <ftxui/component/component.hpp>
#include "srf/msgs.hpp"
#include "srf/node.hpp"
#include "srf/viz_tui/tui_plugin.hpp"

class SpeedPlugin final : public srf::viz_tui::TuiPlugin {
 public:
  SpeedPlugin() : TuiPlugin({"speed", "Speed"}) {}
  void initialize(srf::viz_tui::TuiHost& host) override {
    // Subscription callbacks arrive on an executor thread → values shared with the screen need atomics/mutexes.
    host.node().subscribe<srf::msgs::Odometry>("odom", [speed = speed_](const srf::msgs::Odometry& odom) {
      *speed = odom.twist.twist.linear.x;
    });
    host.add_tab("Speed", ftxui::Renderer([speed = speed_] {  // the screen redraws every 0.1 s
      return ftxui::text(" " + std::to_string(speed->load()) + " m/s");
    }));
  }

 private:
  std::shared_ptr<std::atomic<double>> speed_ = std::make_shared<std::atomic<double>>(0.0);
};
```

- Subscriptions and timers created through `host.node()` are cleaned up by the core when the screen closes. Anything you create yourself (`TopicType::subscribe` etc.) must be torn down in `shutdown()`.
- To receive keys, wrap with `ftxui::CatchEvent` or inherit `ComponentBase` and implement `OnEvent`/`OnRender` (`plugins/teleop_plugin.cpp`). Only keys the tab doesn't consume reach the global handlers (`q`, `1`–`9`).
- For graphics, FTXUI `canvas` (pixels via braille characters) can draw maps and scans.

### Adding to a project app

As with `viz/qt`, the project owns its `main` and puts the core plugins plus its own into the registry.

```cpp
srf::viz_tui::TuiPluginRegistry registry;
srf::viz_tui::register_core_tui_plugins(registry);
registry.add("speed", [] { return std::make_unique<SpeedPlugin>(); });
// ... srf::App app(nullptr, network);
return srf::viz_tui::VizTui(options, std::move(registry), app.context()).run();
```

```bash
cmake -S srf -B build -DSRF_VIZ_TUI_PROJECT_DIR=/path/to/my-ws/viz/tui   # the CMakeLists.txt in that folder builds the app
```

```cmake
# my-ws/viz/tui/CMakeLists.txt
add_executable(my_viz_tui main.cpp speed_plugin.cpp)
target_link_libraries(my_viz_tui PRIVATE srf::viz_tui_plugins)
```
