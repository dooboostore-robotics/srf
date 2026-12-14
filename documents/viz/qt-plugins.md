# viz/qt/plugins

Core Viz panels are not hardcoded into `VizWindow`. You pick and attach only the plugins you need.

Implemented:

- `teleop` — drive direction pad + speed + W/A/S/D forwarding while the dock has focus
- `slam` — SLAM start/stop, map list load/save/delete/unload, collision toggle
- `navigation` — 2D Pose Estimate, 2D Goal Pose, Multi Goal/Send/Clear/Cancel, Preview/Go
- `manipulator` — joint sliders, gripper, Torque/STOW/HOME/E-STOP/Reset
- `resources` — bars for the device's CPU (per core), RAM, swap, GPU and VRAM, temperatures, and this process's CPU and RSS (the `Resources` entry in `diagnostics` = the `resource_monitor` node). On by default. Parsing uses the core's `srf::nodes::parse_resources()`, shared with the TUI

Project-specific panels (arm motion planning, learned controllers, etc.) are added by the project through the same registry.

Usage:

```cpp
srf::viz::VizPluginRegistry registry;
srf::viz::register_core_plugins(registry, {"slam", "navigation"});
registry.add("my_plugin", [] { return std::make_unique<MyPlugin>(); });

srf::viz::VizOptions options;
bool help = false;
std::string error;
srf::viz::parse_viz_options(argc, argv, defaults, options, help, error);

srf::viz::Viz viz(std::move(options), std::move(registry));
return viz.run();
```

`VizWindow` builds **only the base UI**: fixed frame, Follow, Reset, Displays, Topics, TF and the like.
SLAM/map, goals, teleop and arm panels are all plugins.
`Viz` owns the Context, window, plugin loading, timers, screenshots and shutdown;
`main.cpp` only passes external parameters through `VizOptions`.
