English · [한국어](srf-cli_KO.md)

# srf — Command-Line Tool

> **Summary**: A single executable (`srf`) to watch a robot's topics (`topic`), read and set parameters (`param`), call services (`service`), record and replay (`bag`), and see which Apps are on the network (`app`). Modeled after `ros2 topic` / `ros2 bag`.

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
  U->>S: srf topic hz scan --server 192.168.0.10:9000
  S->>R: TCP connect (+ keys if the robot lists its clients)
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
srf topic info [-v] TOPIC            Type, publishers, subscriptions (-v: node, class, App, QoS, received, dropped)
srf topic hz TOPIC [--app APP]       Receive rate (every second)
srf topic echo TOPIC [--once] [--field a.b] [--full-length] [-i] [--app APP]   Print message contents (rosout in log format)
srf topic relay INPUT OUTPUT [--app APP]   Publish a topic again under another name
srf param list [NODE]                Parameters of a node (without NODE: of every node)
srf param get NODE NAME              Print a value
srf param set NODE NAME VALUE        Change a value
srf service call NAME [TEXT]         Call a String request/response service
srf app list [--seconds N]           Apps on the network and behind them
srf app info APP...                  Each chosen App: nodes, topics with QoS, services, actions, links, clocks, relay
srf app graph [--services]           Tree, links, topic publishers, service owners
srf app server add|move|remove …     Change the servers a running App connects to
srf app fallback APP SERVER …        Servers that take over when one fails
srf app relay APP on|off             Join the Apps attached to a running App, or not
srf app run router [...]             Run an App that only joins other Apps
srf key new FILE | key show FILE     Make this machine's key pair | print its public key
srf bag record [-a | TOPIC...] -o FILE   Record    ┐
srf bag play FILE...                     Replay    │  Details: bag.md
srf bag info FILE...                     Summary   │
srf bag export FILE... --format …        Export    │
srf bag report FILE... [-o FILE.html]    Report    ┘
srf -h | --help                      Usage
```

### Choosing Apps

Where a command takes an `APP`, it is `name` (every App of that name), `name#id`, `#id` (6 or more digits) or `/regex/` (the whole name must fit). Give several by **repeating** the option or the word; an App that fits any of them is chosen. Commas do not split. Quote them, because the shell reads `#`, `*` and `|` itself:

```bash
srf app info pak '/pa2.*/'
srf param get lds03 enable_scan --app pak            # one App must answer: several are an error with the candidates
srf app run router --relay-filter viz --relay-filter '/tablet.*/'
srf topic echo scan --app pak:lidar_front            # only what this node of pak publishes
```

In `topic echo`, `topic hz`, `topic relay` and `bag record` a node may follow a `:`: `pak:lidar_front`, `'pak:/lidar_.*/'`, `:lidar_front` (that node of every App), `'pak:lidar_front#3f2a1c'` (only this run of it; `topic echo -i` and `topic info -v` show the id). A node's name and id are what it says about itself: they guard against mistakes and are not security. Without `--app` they take messages from all. The other commands refuse a node and say why. All forms and places: [Choosing Apps and nodes](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md#choosing-apps-and-nodes).

### Common options

| Option | Default | Meaning |
|---|---|---|
| `--server HOST:PORT` | Env var `SRF_SERVER`, else `127.0.0.1:9000` | App to attach to. With **`auto`**, it spends 2 seconds looking for SRF apps sending announcements (UDP) on the same network and attaches if there is **exactly one** (if there are several, it lists them and exits) |
| `--secret-key-file FILE` | — | This machine's secret key ([keys](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md#keys-one-pair-per-app)), for robots with security on. **A command that gets no key at all attaches with security off** (robots with `network.security: false`); it never falls back from on to off |
| `--server-public-key KEY` | — | The public key of that App (`mC4v…8Xs=`) |
| `--app-public-key APP=KEY` | — | Public key of an App reached through another App (`--server` is the relay App): `--app-public-key pak=mC4v…8Xs=`. Repeat it for more Apps |
| `--config APP_YAML` | — | Take the three above from the `network` section of this file (`secret_key_file`, `servers` by address, `apps`), and `encrypt` |
| `--timeout SEC` | 5 | How long to wait for a service (RPC) response. Raise it for slow services such as an LLM |
| `--lang en\|ko` | that of the system | Language of the help, notices and errors. Without it `LC_ALL`, `LC_MESSAGES` and `LANG` decide; anything but Korean is English. Table heads and values are the same in every language |

```bash
export SRF_SERVER=192.168.0.10:9000      # no need to pass --server every time
srf topic list
```

## Usage

### `srf topic list`

Lists the topics the robot knows and their types, sorted by name. Types that cannot be sent remotely (no codec) are marked `(type not known here)`.

```text
$ srf topic list --server 127.0.0.1:9310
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

(Actual output captured against the simulator demo `srf_simulator --port 9310`, truncated)

### `srf param list [NODE]` · `get NODE NAME` · `set NODE NAME VALUE`

Parameters of a node, with the words of `ros2 param`. Every topic a node publishes has one here that switches it off and on (`enable_<topic>`, `publish_tf`).

```text
$ srf param get lds03 enable_scan
Boolean value is: True
$ srf param set lds03 enable_scan false
Set parameter successful
$ srf param set lds03 port /dev/ttyUSB1
Setting parameter failed: lds03.port는 읽기 전용이다 (켤 때만 정한다 — 바꾸려면 다시 켠다)
```

- `list` without a node lists the parameters of every node of every App it can reach.
- The value is read as YAML (`true`, `0.5`, `[1, 2]`) and must fit the type the parameter has now. A string parameter takes the text as it is.
- `--app APP` picks the [App](#choosing-apps) when several have a node of that name. Only one may answer.
- Text whose parameter name contains `token`, `key`, `password` or `secret` is shown as `<hidden>`.
- Exits with 1 when the node or the parameter does not exist or the value is refused.

### `srf topic info [-v] TOPIC`

The type and how many publishers and subscriptions the topic has, over all Apps the robot is linked to. With `-v` (`--verbose`) each one is listed with the item names and order of `ros2 topic info -v`.

```text
$ srf topic info -v cmd_vel_teleop
Type: geometry_msgs/Twist

Publisher count: 1

Node name: teleop
Node class: srf_engine::Node
App: viz#34de1f
Topic type: geometry_msgs/Twist
Endpoint type: PUBLISHER
QoS profile:
  History (Depth): KEEP_LAST (1)
  Durability: VOLATILE
  Lifespan: 0.3 s
  Deadline: Infinite

Subscription count: 1

Node name: twist_mux
Node class: srf_mux::TwistMuxNode
App: pak#a270e4
Topic type: geometry_msgs/Twist
Endpoint type: SUBSCRIPTION
QoS profile:
  History (Depth): KEEP_LAST (1)
  Durability: VOLATILE
  Lifespan: Infinite
  Deadline: Infinite
Statistics:
  Received: 240
  Dropped (queue full): 0
  Dropped (lifespan): 12
  Age: 4.1 ms
  Deadline missed: 0
  Incompatible deadline: 0
```

- `Node class` (the C++ class with namespaces), `App` and `Statistics` are additions of srf. The statistics are counted by the subscribing App. Items srf does not have are left out: namespace, type hash, GID, Reliability, Liveliness.
- `Node name: ?` means the App publishes or subscribes without a node (`context.topics()`), and `Age: ?` that nothing arrived yet or the clock offset of the sender is unknown.
- A publisher's QoS is that of its last message. An App that does not answer is named on stderr; its endpoints are missing from the list.
- Exit code 1 when no App publishes or subscribes to the topic.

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
| Any other type | YAML with the message's fields. Image and point cloud bytes show only their size (`data: "<921600 bytes>"`) |
| Your own type registered without `to_json` | `#seq type (bytes)` |

As with `ros2 topic echo`, `---` ends each message (not on `rosout`), and an array longer than 128 shows its first 128 items, then its length: `"... (360 total)"`.

| Option | Meaning |
|---|---|
| `--once` | Print one message and exit. When several nodes publish a latched topic (`map`: map_server and cartographer), it is the one published first, not the newest: choose with `--app pak:cartographer_node` |
| `--field a.b` | Print only that field. A field that does not exist ends the command with exit code 1 |
| `-i`, `--include-message-info` | Print `app`, `node` (with its id, `lidar_front#3f2a1c`) and `node_class` of the sender and `---` before each message (`?` = not known: published without a node) |
| `--full-length` | Print arrays in full (image and point cloud bytes stay a size) |

```bash
srf topic echo rosout        # robot log live (subscribed with KEEP_ALL so nothing is dropped)
srf topic echo slam_status   # String topic
srf topic echo imu --once    # one message
srf topic echo odom --field pose.pose.position
```

Stop with Ctrl+C.

### `srf topic relay INPUT OUTPUT`

Receives a running topic and publishes it again under another name, like `topic_tools relay`. The type and the QoS (depth, latched) are those of each received message. Stop with Ctrl+C; it then prints how many messages it relayed.

```bash
srf topic relay scan scan_front --server 127.0.0.1:9000
```

- For large topics use remapping (`Context::Options::remappings`, [engine docs](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README.md#remapping-names)), which costs nothing. A relay sends every message to this process and back; use it to bridge a topic that is already running for a while.
- Run it on the robot's PC: the topic travels to it and back.
- `INPUT` must already be published (exit code 1 otherwise), and must differ from `OUTPUT` (exit code 2), or it would relay its own output forever. A relay that would close a loop with relays already running (`a b` and `b a`, or longer) does not start (exit code 1); if two start at the same moment, one of them stops. Only `srf topic relay` is watched, not nodes that republish.
- It relays all the time, also when nobody subscribes to `OUTPUT` (no `lazy` option).

### `srf service call NAME [TEXT]`

Calls a service whose **request and response are both `std_msgs/String`** and prints the response as is. If `TEXT` is several words, they are joined with spaces.

```bash
srf service call prompt/submit "put the can in" --timeout 60     # slow LLM service
srf service call scheduler/list '{}'                        # service that exchanges JSON strings
```

- If the service does not exist, it prints `Calling NAME failed: no peer serves 'NAME'` and exits with code 1.
- Services of other types (e.g. `SetBool`) cannot be called with this command.

### Choosing an App: `APP`

Apps are chosen [as everywhere](#choosing-apps). An id changes every time the App starts.

### Which Apps the `app` commands see

With `--server HOST:PORT` (or `SRF_SERVER`), `app list`, `app info` and `app graph` attach to that App and see everything behind it. Without it they listen `--seconds N` (default 2) for announcements (UDP beacons), attach to every App they can, and see those and everything behind them. While attached they pass nothing on between the Apps.

### `srf app list [--seconds N]`

```text
$ srf app list
app                          address                protocol keys   reach
far#f79b3d                   -                      v19      -      via router#99138b
locked#616dcc                127.0.0.1:7004         v19      yes    ✗ its security is on: give its public key (--server-public-key or --config)
pak#35b9a1                   127.0.0.1:7001         v19      -      direct
router#99138b                127.0.0.1:7003         v19      -      direct
```

`reach` is `direct`, `via X` or `✗` with the reason an App could not be attached (keys, protocol version). An App never appears twice, and one that cannot be attached does not stop the rest. With `--config`, each App's public key is looked up by its address in `servers`, then by its name in `apps`. Exits with code 1 if no App could be attached.

### `srf app info APP...`

Shows every App that matches, starting with its nodes and their classes, then in the order of `ros2 node info` (Subscribers, Publishers, Service Servers, Action Servers) with the QoS and node of each topic, then what srf adds: links (round trip, rates, dropped), clock offsets, its servers (and where it moved to) and `relay`. Service and action clients are not listed, because Apps do not announce them.

### `srf app graph [--services]`

It prints:

- the Apps: `name#id`, the listening port, whether it accepts only listed Apps (`keys`), and the servers each one connects to
- a tree: the App that listens is the parent and the Apps connected to it are its children, with the round-trip time (rtt) and rates of each link (↑ sent by the child, ↓ received by the child)
- the links with bytes, queue size and dropped frames
- which App publishes (`from`) and subscribes to (`to`) each topic; `!` marks one with two or more publishers
- service owners. By default only services with two or more owners are listed, because the parameter services alone number in the hundreds. `--services` lists all of them

An App that is connected but does not answer is shown as `(no answer)` ("no response").

### `srf app server add|move APP HOST:PORT PUBLIC_KEY [--name NAME] [--no-connect]` · `srf app server remove|connect|disconnect|return APP NAME|HOST:PORT`

Tells a running App to connect to one more server, to move to another one, to forget one, or to attach to and leave one it knows (`network.servers` of its app.yaml), without a restart. `--no-connect` only notes the address, for a `fallback` ([what the App does](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/nodes/app.md)).

```bash
srf app server move pak 192.168.0.20:9000 mC4v…8Xs= --server 192.168.0.10:9000 --config pc.yaml
```

- Works only for Apps with `network.security` on that have this command (`srf_app`) in their `network.clients`. This side needs its own key, and the App's public key: `--server-public-key` when attached directly, `--app-public-key` or `apps` in `--config` when it is behind another App.
- `PUBLIC_KEY` is the key of the new **server**, not of the App.
- Prints what the App answered and exits with 1 when it refused: not reachable, another key, refused, timed out (3 s), or already there. After a failed move the App stays with its old server.
- The App's app.yaml does not change. After a restart it connects to the servers written there.
- The printed address is as seen from the **App**: `127.0.0.1` means the App's own machine.

### `srf app fallback APP SERVER|--hand-out [OTHER]... [--silent SEC] [--slow-over SEC --slow-for SEC] [--next SEC] [--return SEC]`

Sets the servers that take over when `SERVER` (its name in that App) is silent or slow ([how it works](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md#when-a-server-fails--fallback)). No `OTHER`: no fallback any more. `--hand-out` sets what the App tells the Apps attached to it. `--next`: how long to try one server before the next (3 s by default). `--return`: go back once `SERVER` has been up for that long; `srf app server return APP SERVER` sends it back now.

```bash
srf app fallback pak leader1 leader2 --silent 3 --slow-over 0.2 --slow-for 10 --server 192.168.0.10:9000 --config pc.yaml
srf app fallback leader1 --hand-out leader2 --server 192.168.0.10:9000 --config pc.yaml
```

### `srf app relay APP on|off [--filter-app APP]... [--filter-server NAME|all]...`

Switches whether the App passes messages between the Apps attached to it, and which ([relay](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md#who-may-talk-to-whom--relay)). The filter is replaced as a whole. Keys as for `srf app server`; both last until the App restarts.

### `srf app run router [--name N] [--port P] [--host H] [--config APP_YAML] [--secret-key-file FILE] [--security on|off] [--relay-filter APP]...`

Runs an App with no nodes and no screen that joins the Apps connecting to it. Robots and viewers connect to it (`servers`, `SRF_VIZ_SERVER`, `--server`) instead of to each other. `srf app run` alone lists what can be run.

```bash
srf app run router --port 9000 --config router.yaml --relay-filter viz    # viewers reach every robot, robots do not reach each other
```

| Option | Default | Meaning |
|---|---|---|
| `--name` | `router` | the App name others see |
| `--port`, `--host` | `9000`, `0.0.0.0` | where it listens |
| `--config` | none | app.yaml with the router's `network.security: true`, `network.secret_key_file` and `network.clients`: only those Apps attach. An empty list lets nobody in. Without `security: true` anyone attaches |
| `--security` | what `--config` says, else `off` | `on`: only the Apps in `network.clients`, with keys. `off`: anyone may attach, unconfirmed and in plain text. Wins over `--config`. With any security field written (`secret_key_file`, `clients`, …) or a key given, and no word about security, the router does not start. The router and the Apps that attach to it need the same setting |
| `--secret-key-file` | none | the router's secret key, when it is not in `--config` |
| `--relay-filter` | none | pass on only when the sender or the receiver is one of these [Apps](#choosing-apps). Repeat it for several (`--relay-filter viz --relay-filter '/robot.*/'`). **Without it everything passes, and one robot's `cmd_vel` drives the others** — it prints a warning |

It logs each App that attaches and detaches. Message types it does not know pass too. The rules are the engine's: [relay](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md#who-may-talk-to-whom--relay). Added round trip on one PC: 16 B 0.08 → 0.09 ms median and 0.25 → 0.5 ms at 95 %, 100 kB 0.9 → 1.9 ms median and 1.3 → 2.6 ms at 95 %.

### `srf key new FILE` · `srf key show FILE`

`new` makes this machine's key pair: the secret key goes into FILE (mode 600, an existing file is never overwritten) and the public key is printed. `show` prints it again. Put the public key into the other App's `network.clients`, `servers` or `apps`; the file stays on this machine.

### `srf bag …`

Record, replay, summary, export and report are documented with their options in [bag.md](bag.md). In short:

| Command | Options |
|---|---|
| `bag record [-a \| TOPIC...] -o FILE` | `--duration 10m`, `--compress`, `--max-size 500M`, `--max-duration 10m`, `--app APP` (`--output` instead of `-o`) |
| `bag play FILE...` | `--rate R`, `--loop`, `--topics a,b`, `--start-offset SEC`, `--playback-duration SEC`, `--delay SEC`, `--start-paused`, `--remap old:=new,...`, `--port PORT` (with `--host ADDRESS`, `--security on\|off`) |
| `bag info FILE...` | `-v` |
| `bag export FILE... --format jsonl\|csv\|foxglove -o OUT` | `--topics a,b` |
| `bag report FILE...` | `--compare FILE`, `-o FILE.html` (no page without it) |

Durations are written as `30` (seconds) · `90s` · `10m` · `1h`; sizes as `1000` · `64K` · `500M` · `1G`.

## Structure · How it works

- Internally, `srf` creates one `srf_engine::App` and attaches to that App as a **PeerNetwork client** (`--server` becomes `servers`). From that App's point of view, it is just one more peer (`srf_topic`, `srf_service`, …).
- It waits 5 seconds for the connection. If it cannot attach, it prints `로봇 HOST:PORT에 연결하지 못했다` ("could not connect to robot HOST:PORT") and exits with code 1.
- `hz` / `echo` look up the type in the remote topic list (retrying up to 10 times) and subscribe with that type's topic codec. Types without a codec cannot be received — to register your own type, see [bag.md › Recording your own message types](bag.md#recording-your-own-message-types).
- Argument parsing: the flags without a value are `-a`, `--loop`, `--compress`, `--services`, `--once`, `--full-length`, `-i`, `--include-message-info`, `-v`, `--verbose`, `-h`, `--help`; every other `--option` takes a value after it.

| Exit code | Meaning |
|---|---|
| 0 | Success (including `hz`, `echo`, `relay` and `record` stopped with Ctrl+C) |
| 1 | Connection failure, topic or service not found, exception |
| 2 | Usage error (missing arguments, unknown command). `srf --help` exits with 0, `srf topic --help` prints the same usage and exits with 2 |

## Extending

One subcommand = one file. To add a new command:

1. Create `int my_command(const Args& args)` in `src/cli/<group>/<command>.cpp` (shared helpers are in `common.hpp`: `server_address`, `peer_options`, `wait_connected`, `remote_topics`, `resolve` …)
2. Declare it in `common.hpp`, and add one line each to the dispatch in `main.cpp` and to `kUsage`
3. Add it to the `srf_cli` source list in [`CMakeLists.txt`](../CMakeLists.txt)

## Caveats · Limits

- There is no `topic pub` command (publish from the terminal) yet. For control, use the `teleop` plugin of [srf-teleop](https://github.com/dooboostore-robotics/srf-teleop) in a web, Qt or terminal viewer.
- `service call` only supports String ↔ String services.
- Internal action event topics (`…/_action/event`) appear in the list but cannot be sent remotely.

## Related docs

- [bag.md](bag.md) — record and replay in depth
- [Peer networking](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md) — connections, keys, auto-discovery
- [Engine concepts](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README.md) — topics, services, QoS
- [Viewers (viz)](https://github.com/dooboostore-robotics/srf-viz/blob/main/README.md)

## Source location

- [`src/main.cpp`](../src/main.cpp) — usage (`kUsage`) and dispatch
- [`src/cli/common.hpp`](../src/cli/common.hpp), `common.cpp` — `--server`/`--secret-key-file`/`--timeout`, connection, remote topics
- [`src/cli/topic/`](../src/cli/topic/) — `list.cpp`, `info.cpp`, `hz.cpp`, `echo.cpp`, `relay.cpp`
- [`src/cli/app/`](../src/cli/app/) — `list.cpp`, `info.cpp`, `graph.cpp`, `run.cpp`; `collect.cpp` finds the Apps
- [`src/cli/param/param.cpp`](../src/cli/param/param.cpp)
- [`src/cli/service/call.cpp`](../src/cli/service/call.cpp)
- [`src/cli/bag/`](../src/cli/bag/) — `record/play/info/export/report.cpp`, `summary.cpp` (what `report` measures); the `srf::bag` library is in [`include/srf/bag/`](../include/srf/bag/) · [`src/bag/`](../src/bag/)
