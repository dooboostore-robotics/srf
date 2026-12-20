# srf — Command-Line Tool

> **Summary**: A single executable (`srf`) to watch a robot's topics (`topic`), call services (`service`), record and replay (`bag`), and find robots on the same network (`discover`). Modeled after `ros2 topic` / `ros2 bag`.

## When to use

- To quickly see which topics a robot publishes and at what rate
- To watch the robot's log (`rosout`) live from a PC, without SSH
- To call a string service, such as an LLM prompt, from the terminal (`srf service call prompt/submit "put the can in"`)
- To save driving data to a file and play it back ([bag.md](bag.md))

**No changes to robot code are needed.** As long as the robot app listens with PeerNetwork (an option like `--port 9000`), `srf` attaches to it as a peer.

## Diagram

```mermaid
sequenceDiagram
  participant U as Terminal
  participant S as srf (peer "srf_topic")
  participant R as Robot SRF app
  U->>S: srf topic hz scan --robot 192.168.0.10:9000
  S->>R: TCP connect (+ auth if --token is given)
  S->>R: Request remote topic list
  R-->>S: scan → sensor_msgs/LaserScan …
  S->>R: Subscribe to scan
  loop Every message
    R-->>S: scan (SRF binary)
  end
  S-->>U: scan: 10.00 Hz (min 98.1 ms, max 101.1 ms, n=10)
```

## Installation

`srf` is built along with srf (CMake target `srf_cli`, executable name `srf`). The build needs [srf-engine](https://github.com/dooboostore-robotics/srf-engine) next to srf, or `-DSRF_ENGINE_DIR=`.

```bash
cmake -S srf -B srf/build -DCMAKE_BUILD_TYPE=Release
cmake --build srf/build --target srf_cli -j 4          # → srf/build/srf
cmake --install srf/build --prefix ~/.local          # → ~/.local/bin/srf
```

- To disable: `-DSRF_BUILD_TOOLS=OFF` (drops only the command; the `srf::bag` library stays).
- If it is not on your PATH, call it by full path: `./srf/build/srf topic list`

## Commands at a glance

```text
srf topic list                       Robot's topics and types
srf topic hz TOPIC                   Receive rate (every second)
srf topic echo TOPIC                 Print messages (rosout in log format)
srf service call NAME [TEXT]         Call a String request/response service
srf discover [--seconds N]           Find SRF apps on the same network
srf graph [--services]               Apps, links, topic publishers, service owners
srf bag record [-a | TOPIC...] -o FILE   Record    ┐
srf bag play FILE...                     Replay    │  Details: bag.md
srf bag info FILE...                     Summary   │
srf bag export FILE... --format …        Export    │
srf bag report FILE... [-o report.html]  Report    ┘
srf -h | --help                      Usage
```

### Common options

| Option | Default | Meaning |
|---|---|---|
| `--robot HOST:PORT` | Env var `SRF_ROBOT`, else `127.0.0.1:9000` | Robot to attach to. With **`auto`**, it spends 2 seconds looking for SRF apps sending announcements (UDP) on the same network and attaches if there is **exactly one** (if there are several, it lists them and exits) |
| `--token TOKEN` | Env var `SRF_TOKEN` | When the robot requires token authentication |
| `--timeout SEC` | 5 | How long to wait for a service (RPC) response. Raise it for slow services such as an LLM |

```bash
export SRF_ROBOT=192.168.0.10:9000      # no need to pass --robot every time
export SRF_TOKEN=...                    # pass the token via env var so it stays out of shell history
srf topic list
```

## Usage

### `srf topic list`

Lists the topics the robot knows and their types, sorted by name. Types that cannot be sent remotely (no codec) are marked `(원격 전송 미지원)` ("remote transport not supported").

```text
$ srf topic list --robot 127.0.0.1:9310
cmd_vel                          geometry_msgs/Twist
diagnostics                      diagnostic_msgs/DiagnosticArray
imu                              sensor_msgs/Imu
joint_states                     sensor_msgs/JointState
map                              nav_msgs/OccupancyGrid
odom                             nav_msgs/Odometry
odometry/filtered                nav_msgs/Odometry
parameter_events                 rcl_interfaces/ParameterEvent
robot_description                std_msgs/String
rosout                           rcl_interfaces/Log
scan                             sensor_msgs/LaserScan
tf                               tf2_msgs/TFMessage
tf_static                        tf2_msgs/TFMessage
...
```

(Actual output captured against the simulator demo `srf_simulator --server 9310`, truncated)

### `srf topic hz TOPIC`

Every second, prints the rate, min/max interval and count for the messages received in that second. With fewer than 2 messages it prints `no messages`.

```text
$ srf topic hz scan
scan: 10.00 Hz  (min 98.1 ms, max 101.1 ms, n=10)
scan: 10.00 Hz  (min 99.6 ms, max 100.4 ms, n=10)
scan: 9.60 Hz  (min 97.4 ms, max 134.8 ms, n=10)
```

### `srf topic echo TOPIC`

| Type | Output |
|---|---|
| `rcl_interfaces/Log` (`rosout`) | `[time] [level] [node]: message  (file:line)` |
| `std_msgs/String` | The string as is |
| Anything else | `#seq type (bytes)` — view the content in the topic tab of the [TUI viewer](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/tui.md) or with `srf bag export` |

```bash
srf topic echo rosout        # robot log live (subscribed with KEEP_ALL so nothing is dropped)
srf topic echo slam_status   # String topic
```

Stop with Ctrl+C.

### `srf service call NAME [TEXT]`

Calls a service whose **request and response are both `std_msgs/String`** and prints the response as is. If `TEXT` is several words, they are joined with spaces.

```bash
srf service call prompt/submit "put the can in" --timeout 60     # slow LLM service
srf service call scheduler/list '{}'                        # service that exchanges JSON strings
```

- If the service does not exist, it prints `srf: NAME 호출 실패: no peer serves 'NAME'` ("call failed") and exits with code 1.
- Services of other types (e.g. `SetBool`) cannot be called with this command.

### `srf discover [--seconds N]`

Collects SRF apps sending UDP announcements (beacons) on the same network for `N` seconds (default 2).

```text
$ srf discover
name                         address                protocol  auth
srf_simulator                192.168.0.23:9310             7  -

붙기: srf topic list --robot <address>   (하나뿐이면 --robot auto)
```

(The last line reads "Attach: srf topic list --robot <address>   (if there is only one, --robot auto)".)

If `auth` is `token`, you need `--token`. Exits with code 1 if nothing is found.

### `srf graph [--services]`

Shows the network around the robot as this App sees it. Attach to any App and the rest appears through relays. It prints:

- the Apps: `name#id`, the listening port, whether a token is needed, and the servers each one connects to
- a tree: the App that listens is the parent and the Apps connected to it are its children, with the round-trip time (rtt) and rates of each link (↑ sent by the child, ↓ received by the child)
- the links with bytes, queue size and dropped frames
- which App publishes each topic
- service owners. By default only services with two or more owners are listed, because the parameter services alone number in the hundreds. `--services` lists all of them

Each App answers for itself through its `srf/apps/<id>` service. An App that does not answer (an older srf-engine) is shown as `(응답 없음)` ("no response"). If the robot's srf-engine has no `srf/apps` services at all, the command exits with code 1.

### `srf bag …`

Record, replay, summary, export and report are documented with their options in [bag.md](bag.md). In short:

| Command | Options |
|---|---|
| `bag record [-a \| TOPIC...] -o FILE` | `--duration 10m`, `--compress`, `--max-size 500M`, `--max-duration 10m` (`--output` instead of `-o`) |
| `bag play FILE...` | `--rate R`, `--loop`, `--topics a,b`, `--start-offset SEC` |
| `bag info FILE...` | — |
| `bag export FILE... --format jsonl\|csv\|foxglove -o OUT` | `--topics a,b` |
| `bag report FILE...` | `-o report.html` (default `report.html`) |

Durations are written as `30` (seconds) · `90s` · `10m` · `1h`; sizes as `1000` · `64K` · `500M` · `1G`.

## Structure · How it works

- Internally, `srf` creates one `srf_engine::App` and attaches to the robot as a **PeerNetwork client** (`--robot` becomes `servers`). From the robot's point of view, it is just one more peer (`srf_topic`, `srf_service`, …).
- It waits 5 seconds for the connection. If it cannot attach, it prints `로봇 HOST:PORT에 연결하지 못했다` ("could not connect to robot HOST:PORT") and exits with code 1.
- `hz` / `echo` look up the type in the remote topic list (retrying up to 10 times) and subscribe with that type's topic codec. Types without a codec cannot be received — to register your own type, see [bag.md › Recording your own message types](bag.md#recording-your-own-message-types).
- Argument parsing: the flags without a value are `-a`, `--loop`, `--compress`, `--services`, `-h`, `--help`; every other `--option` takes a value after it.

| Exit code | Meaning |
|---|---|
| 0 | Success (including `hz`, `echo` and `record` stopped with Ctrl+C) |
| 1 | Connection failure, topic or service not found, exception |
| 2 | Usage error (missing arguments, unknown command) |

## Extending

One subcommand = one file. To add a new command:

1. Create `int my_command(const Args& args)` in `src/cli/<group>/<command>.cpp` (shared helpers are in `common.hpp`: `robot_address`, `peer_options`, `wait_connected`, `remote_topics`, `resolve` …)
2. Declare it in `common.hpp`, and add one line each to the dispatch in `main.cpp` and to `kUsage`
3. Add it to the `srf_cli` source list in [`CMakeLists.txt`](../CMakeLists.txt)

## Caveats · Limits

- There is no `topic pub` command (publish from the terminal) yet. For control, use Teleop in the [web viewer](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/web.md) or the drive tab in the [TUI](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/tui.md).
- `topic echo` does not decode content for types other than `rosout` and String.
- `service call` only supports String ↔ String services.
- Internal action event topics (`…/_action/event`) appear in the list but cannot be sent remotely.

## Related docs

- [bag.md](bag.md) — record and replay in depth
- [Peer networking](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md) — connections, tokens, auto-discovery
- [Engine concepts](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README.md) — topics, services, QoS
- [Viewers (viz)](https://github.com/dooboostore-robotics/srf-viz/blob/main/README.md)

## Source location

- [`src/main.cpp`](../src/main.cpp) — usage (`kUsage`) and dispatch
- [`src/cli/common.hpp`](../src/cli/common.hpp), `common.cpp` — `--robot`/`--token`/`--timeout`, connection, remote topics
- [`src/cli/topic/`](../src/cli/topic/) — `list.cpp`, `hz.cpp`, `echo.cpp`, `discover.cpp`
- [`src/cli/graph.cpp`](../src/cli/graph.cpp) — `srf graph`
- [`src/cli/service/call.cpp`](../src/cli/service/call.cpp)
- [`src/cli/bag/`](../src/cli/bag/) — `record/play/info/export/report.cpp`; the `srf::bag` library is in [`include/srf/bag/`](../include/srf/bag/) · [`src/bag/`](../src/bag/)
