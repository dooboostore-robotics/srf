[English](srf-cli.md) · 한국어

# srf — 명령줄 도구

> **요약**: 실행 파일 하나(`srf`)로 로봇의 토픽을 보고(`topic`), 파라미터를 읽고 정하고(`param`), 서비스를 부르고(`service`), 녹화하고 재생하며(`bag`), 네트워크에 어떤 App이 있는지 본다(`app`). `ros2 topic` / `ros2 bag`을 본떴다.

## 언제 쓰나

- 로봇이 어떤 토픽을 얼마나 자주 내는지 얼른 볼 때
- SSH 없이 PC에서 로봇의 로그(`rosout`)를 실시간으로 볼 때
- LLM 프롬프트 같은 문자열 서비스를 터미널에서 부를 때 (`srf service call prompt/submit "put the can in"`)
- 주행 데이터를 파일로 남기고 다시 재생할 때 ([bag.md](bag_KO.md))

**로봇 코드는 고칠 필요가 없다.** 로봇 앱이 PeerNetwork로 듣고 있기만 하면(`--port 9000` 같은 옵션) `srf`가 peer로 붙는다.

## 그림

```mermaid
sequenceDiagram
  participant U as 터미널
  participant S as srf (peer "srf_topic")
  participant R as 로봇 SRF 앱
  U->>S: srf topic hz scan --server 192.168.0.10:9000
  S->>R: TCP 연결 (+ 로봇이 붙을 쪽을 정해 두었으면 열쇠)
  S->>R: 원격 토픽 목록을 묻는다
  R-->>S: scan → sensor_msgs/LaserScan …
  S->>R: scan 구독
  loop 메시지마다
    R-->>S: scan (SRF 바이너리)
  end
  S-->>U: scan: 10.00 Hz (min 98.1 ms, max 101.1 ms, n=10)
```

## 설치

`srf`는 srf와 함께 빌드된다(CMake target `srf_cli`, 실행 파일 이름 `srf`). 빌드에는 srf 옆에 [srf-engine](https://github.com/dooboostore-robotics/srf-engine)이 있거나 `-DSRF_ENGINE_DIR=`이 필요하다.

```bash
cmake -S srf -B srf/build -DCMAKE_BUILD_TYPE=Release
cmake --build srf/build --target srf_cli -j 4          # → srf/build/srf
cmake --install srf/build --prefix ~/.local          # → ~/.local/bin/srf
```

- 끄려면: `-DSRF_BUILD_TOOLS=OFF` (명령만 빠지고 `srf::bag` 라이브러리는 남는다).
- PATH에 없으면 전체 경로로 부른다: `./srf/build/srf topic list`

## 명령 한눈에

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

### App 고르기

명령이 `APP`을 받는 자리에는 `name`(그 이름의 모든 App), `name#id`, `#id`(6자리 이상), `/regex/`(이름 전체가 맞아야 함)를 쓴다. 여러 개를 주려면 옵션이나 낱말을 **되풀이한다**. 그 가운데 하나라도 맞는 App이 골라진다. 쉼표로는 나뉘지 않는다. 셸이 `#`, `*`, `|`를 먼저 읽어 버리므로 따옴표로 감싼다:

```bash
srf app info pak '/pa2.*/'
srf param get lds03 enable_scan --app pak            # one App must answer: several are an error with the candidates
srf app run router --relay-filter viz --relay-filter '/tablet.*/'
srf topic echo scan --app pak:lidar_front            # only what this node of pak publishes
```

`topic echo`, `topic hz`, `topic relay`, `bag record`에서는 `:` 뒤에 노드도 쓸 수 있다: `pak:lidar_front`, `'pak:/lidar_.*/'`, `:lidar_front`(모든 App의 그 노드), `'pak:lidar_front#3f2a1c'`(지금 켜져 있는 그것만. id는 `topic echo -i`와 `topic info -v`가 보여 준다). 노드 이름과 id는 스스로 밝힌 값이라 실수를 막는 것이지 보안이 아니다. `--app`이 없으면 모두에게서 받는다. 다른 명령은 노드를 적으면 까닭을 말하고 끝난다. 모든 꼴과 자리는 [App · 노드 고르기](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network_KO.md#app--노드-고르기)에 있다.

### 공통 옵션

| 옵션 | 기본값 | 뜻 |
|---|---|---|
| `--server HOST:PORT` | 환경 변수 `SRF_SERVER`, 없으면 `127.0.0.1:9000` | 붙을 App. **`auto`** 면 같은 네트워크에서 자기를 알리는(UDP) SRF 앱을 2초 동안 찾아, **딱 하나**일 때 붙는다 (여럿이면 목록을 보여 주고 끝난다) |
| `--secret-key-file FILE` | — | 이 컴퓨터의 비밀 열쇠 ([열쇠](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network_KO.md#열쇠-app마다-한-쌍)). 보안을 켠 로봇용이다. **열쇠를 하나도 받지 못한 명령은 보안을 끈 채로 붙는다** (`network.security: false`인 로봇). 켜진 것에서 꺼진 것으로 저절로 내려가는 일은 없다 |
| `--server-public-key KEY` | — | 그 App의 공개 열쇠 (`mC4v…8Xs=`) |
| `--app-public-key APP=KEY` | — | 다른 App을 거쳐 닿는 App의 공개 열쇠 (`--server`가 중앙 서버일 때): `--app-public-key pak=mC4v…8Xs=`. App이 여럿이면 되풀이한다 |
| `--config APP_YAML` | — | 위의 셋을 이 파일의 `network` 칸에서 가져온다 (`secret_key_file`, 주소로 찾는 `servers`, `apps`). `encrypt`도 |
| `--timeout SEC` | 5 | 서비스 (RPC) 응답을 기다리는 시간. LLM처럼 느린 서비스면 늘린다 |
| `--lang en\|ko` | 시스템의 언어 | 도움말 · 알림 · 오류의 언어. 주지 않으면 `LC_ALL`, `LC_MESSAGES`, `LANG`을 보고, 한국어가 아니면 영어다. 표의 머리와 값은 어느 언어에서나 같다 |

```bash
export SRF_SERVER=192.168.0.10:9000      # no need to pass --server every time
srf topic list
```

## 쓰는 법

### `srf topic list`

로봇이 아는 토픽과 타입을 이름순으로 보여 준다. 원격으로 보낼 수 없는 타입(codec 없음)에는 `(type not known here)`이 붙는다.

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

(시뮬레이터 데모 `srf_simulator --port 9310`에서 실제로 받은 출력을 줄인 것)

### `srf param list [NODE]` · `get NODE NAME` · `set NODE NAME VALUE`

노드의 파라미터를 `ros2 param`과 같은 말로 다룬다. 노드가 내는 토픽마다 그것을 끄고 켜는 파라미터가 여기 있다(`enable_<topic>`, `publish_tf`).

```text
$ srf param get lds03 enable_scan
Boolean value is: True
$ srf param set lds03 enable_scan false
Set parameter successful
$ srf param set lds03 port /dev/ttyUSB1
Setting parameter failed: lds03.port는 읽기 전용이다 (켤 때만 정한다 — 바꾸려면 다시 켠다)
```

- 노드 없이 `list`만 쓰면 닿을 수 있는 모든 App의 모든 노드의 파라미터를 보여 준다.
- 값은 YAML로 읽고(`true`, `0.5`, `[1, 2]`), 그 파라미터의 지금 타입에 맞아야 한다. string 파라미터는 글자를 그대로 받는다.
- 같은 이름의 노드가 여러 App에 있으면 `--app APP`으로 [App](#app-고르기)을 고른다. 하나만 답해야 한다.
- 파라미터 이름에 `token`, `key`, `password`, `secret`이 들어 있으면 글자 값 대신 `<hidden>`을 보여 준다.
- 노드나 파라미터가 없거나 값이 거절되면 1로 끝난다.

### `srf topic info [-v] TOPIC`

로봇과 이어진 모든 App에 걸쳐, 그 토픽의 타입과 내는 쪽 · 구독하는 쪽의 수를 보여 준다. `-v`(`--verbose`)면 하나하나를 `ros2 topic info -v`와 같은 항목 이름과 차례로 늘어놓는다.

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

- `Node class`(namespace까지 붙은 C++ 클래스), `App`, `Statistics`는 srf가 더한 것이다. 통계는 구독하는 App이 센다. srf에 없는 항목은 뺐다: namespace, type hash, GID, Reliability, Liveliness.
- `Node name: ?`는 그 App이 노드 없이(`context.topics()`) 내거나 구독한다는 뜻이고, `Age: ?`는 아직 아무것도 오지 않았거나 보낸 쪽 시계와의 차이를 모른다는 뜻이다.
- 내는 쪽의 QoS는 마지막 메시지의 것이다. 답하지 않는 App은 stderr에 이름이 나오고, 그 App의 것은 목록에서 빠진다.
- 내거나 구독하는 App이 하나도 없으면 종료 코드 1.

### `srf topic hz TOPIC`

1초마다, 그 1초 동안 받은 메시지의 속도 · 최소 / 최대 간격 · 개수를 찍는다. 메시지가 2개보다 적으면 `no messages`.

```text
$ srf topic hz scan
scan: 10.00 Hz  (min 98.1 ms, max 101.1 ms, n=10)
scan: 10.00 Hz  (min 99.6 ms, max 100.4 ms, n=10)
scan: 9.60 Hz  (min 97.4 ms, max 134.8 ms, n=10)
```

### `srf topic echo TOPIC`

| 타입 | 출력 |
|---|---|
| `rcl_interfaces/Log` (`rosout`) | `[시각] [수준] [node]: 메시지  (파일:줄)` |
| `std_msgs/String` | 글자 그대로 |
| 그 밖의 타입 | 메시지의 필드를 YAML로. 이미지와 point cloud의 바이트는 크기만 (`data: "<921600 bytes>"`) |
| `to_json` 없이 등록한 내 타입 | `#seq type (bytes)` |

`ros2 topic echo`처럼 메시지마다 끝에 `---`를 찍고(`rosout`은 아님), 128개보다 긴 배열은 앞 128개와 길이만 보여 준다: `"... (360 total)"`.

| 옵션 | 뜻 |
|---|---|
| `--once` | 메시지 하나만 찍고 끝난다. latched 토픽을 여러 노드가 내면 (`map`: map_server와 cartographer) 가장 새것이 아니라 먼저 나온 것이다: `--app pak:cartographer_node`로 고른다 |
| `--field a.b` | 그 필드만 찍는다. 없는 필드면 종료 코드 1로 끝난다 |
| `-i`, `--include-message-info` | 메시지마다 앞에 보낸 쪽의 `app`, `node`(id까지, `lidar_front#3f2a1c`), `node_class`와 `---`를 찍는다 (`?` = 모름: 노드 없이 낸 것) |
| `--full-length` | 배열을 끝까지 찍는다 (이미지와 point cloud의 바이트는 그래도 크기만) |

```bash
srf topic echo rosout        # robot log live (subscribed with KEEP_ALL so nothing is dropped)
srf topic echo slam_status   # String topic
srf topic echo imu --once    # one message
srf topic echo odom --field pose.pose.position
```

Ctrl+C로 멈춘다.

### `srf topic relay INPUT OUTPUT`

돌고 있는 토픽을 받아 다른 이름으로 다시 낸다. `topic_tools relay`와 같다. 타입과 QoS(depth, latched)는 받은 메시지 하나하나의 것을 따른다. Ctrl+C로 멈추면 메시지를 몇 개 옮겼는지 찍는다.

```bash
srf topic relay scan scan_front --server 127.0.0.1:9000
```

- 큰 토픽에는 비용이 없는 이름 바꾸기(remapping)를 쓴다(`Context::Options::remappings`, [엔진 문서](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README_KO.md#이름-바꾸기-remapping)). relay는 모든 메시지를 이 프로세스까지 가져왔다가 되돌려 보내므로, 이미 돌고 있는 토픽을 잠깐 이을 때 쓴다.
- 로봇의 PC에서 돌린다: 토픽이 여기까지 왔다가 돌아가기 때문이다.
- `INPUT`은 이미 나오고 있어야 하고(아니면 종료 코드 1), `OUTPUT`과 달라야 한다(같으면 종료 코드 2). 같으면 자기가 낸 것을 끝없이 다시 옮기게 된다. 이미 돌고 있는 relay와 고리를 이루는 것(`a b`와 `b a`, 또는 더 긴 고리)은 시작하지 않는다(종료 코드 1). 둘이 같은 순간에 시작하면 하나가 멈춘다. 지켜보는 것은 `srf topic relay`뿐이고, 다시 내는 노드까지 보지는 않는다.
- `OUTPUT`을 아무도 구독하지 않아도 계속 옮긴다(`lazy` 옵션 없음).

### `srf service call NAME [TEXT]`

**요청과 응답이 모두 `std_msgs/String`** 인 서비스를 부르고 응답을 그대로 찍는다. `TEXT`가 여러 낱말이면 빈칸으로 잇는다.

```bash
srf service call prompt/submit "put the can in" --timeout 60     # slow LLM service
srf service call scheduler/list '{}'                        # service that exchanges JSON strings
```

- 서비스가 없으면 `Calling NAME failed: no peer serves 'NAME'`을 찍고 종료 코드 1로 끝난다.
- 다른 타입의 서비스(예: `SetBool`)는 이 명령으로 부를 수 없다.

### App 하나 고르기: `APP`

App은 [어디서나 같은 방식](#app-고르기)으로 고른다. id는 App이 시작할 때마다 바뀐다.

### `app` 명령이 보는 App

`--server HOST:PORT`(또는 `SRF_SERVER`)를 주면 `app list`, `app info`, `app graph`는 그 App에 붙어서 그 뒤에 있는 것을 모두 본다. 주지 않으면 `--seconds N`(기본 2) 동안 알림(UDP beacon)을 듣고, 붙을 수 있는 모든 App에 붙어서 그것들과 그 뒤의 모든 것을 본다. 붙어 있는 동안 App 사이에서 아무것도 전달하지 않는다.

### `srf app list [--seconds N]`

```text
$ srf app list
app                          address                protocol keys   reach
far#f79b3d                   -                      v19      -      via router#99138b
locked#616dcc                127.0.0.1:7004         v19      yes    ✗ its security is on: give its public key (--server-public-key or --config)
pak#35b9a1                   127.0.0.1:7001         v19      -      direct
router#99138b                127.0.0.1:7003         v19      -      direct
```

`reach`는 `direct`(바로 붙음), `via X`(X를 거쳐 닿음), 또는 붙지 못한 까닭이 적힌 `✗`(열쇠, 프로토콜 버전)다. 같은 App이 두 번 나오는 일은 없고, 하나에 붙지 못해도 나머지는 계속한다. `--config`를 주면 각 App의 공개 열쇠를 `servers`의 주소로 먼저 찾고, 다음으로 `apps`의 이름으로 찾는다. 하나에도 붙지 못하면 종료 코드 1로 끝난다.

### `srf app info APP...`

맞는 App을 모두 보여 준다. 노드와 그 클래스가 먼저 나오고, 그다음은 `ros2 node info`의 차례(Subscribers, Publishers, Service Servers, Action Servers)로 토픽마다 QoS와 노드가 붙는다. 마지막은 srf가 더한 것이다: 연결(왕복 시간, 속도, 버린 수), 시계 차이, 서버들(옮겼으면 어디로인지도)과 `relay`. 서비스 클라이언트와 액션 클라이언트는 App이 알리지 않으므로 나오지 않는다.

### `srf app graph [--services]`

찍는 것:

- App들: `name#id`, 듣는 포트, 목록에 있는 App만 받는지(`keys`), 각각이 붙는 server
- 나무 그림: 듣는 App이 부모, 거기 붙은 App이 자식이다. 연결마다 왕복 시간(rtt)과 속도가 붙는다 (↑ 자식이 보냄, ↓ 자식이 받음)
- 연결마다 바이트, 큐 크기, 버린 프레임
- 토픽마다 어느 App이 내고(`from`) 받는지(`to`). `!`는 내는 쪽이 둘 이상이라는 표시다
- 서비스의 주인. 파라미터 서비스만 수백 개라서 기본으로는 주인이 둘 이상인 것만 보여 준다. `--services`면 모두 보여 준다

붙어 있지만 답하지 않는 App은 `(no answer)`으로 나온다.

### `srf app server add|move APP HOST:PORT PUBLIC_KEY [--name NAME] [--no-connect]` · `srf app server remove|connect|disconnect|return APP NAME|HOST:PORT`

돌고 있는 App에게, 다시 시작하지 않고 server 하나에 더 붙거나, 다른 server로 옮기거나, 하나를 잊거나, 아는 server(app.yaml의 `network.servers`)에 붙고 떨어지라고 시킨다. `--no-connect`는 주소만 적어 둔다(`fallback`에 쓸 것)([App이 하는 일](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/nodes/app_KO.md)).

```bash
srf app server move pak 192.168.0.20:9000 mC4v…8Xs= --server 192.168.0.10:9000 --config pc.yaml
```

- `network.security`가 켜져 있고, `network.clients`에 이 명령(`srf_app`)이 들어 있는 App에만 된다. 이쪽에는 자기 열쇠와 그 App의 공개 열쇠가 있어야 한다: 바로 붙을 때는 `--server-public-key`, 다른 App 뒤에 있을 때는 `--app-public-key`나 `--config`의 `apps`.
- `PUBLIC_KEY`는 그 App이 아니라 새 **server**의 열쇠다.
- App이 답한 것을 찍고, 거절했으면 1로 끝난다: 닿지 않음, 다른 열쇠, 거절됨, 시간 초과(3초), 이미 있음. 옮기기가 실패하면 App은 예전 server에 그대로 있다.
- App의 app.yaml은 바뀌지 않는다. 다시 시작하면 거기 적힌 server에 붙는다.
- 찍히는 주소는 그 **App**이 보는 주소다: `127.0.0.1`은 App 자신의 컴퓨터를 뜻한다.

### `srf app fallback APP SERVER|--hand-out [OTHER]... [--silent SEC] [--slow-over SEC --slow-for SEC] [--next SEC] [--return SEC]`

`SERVER`(그 App이 부르는 이름)가 소식이 없거나 느리면 대신 맡을 server들을 정한다([어떻게 되나](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network_KO.md#서버가-안-될-때--fallback)). `OTHER`가 없으면 예비를 없앤다. `--hand-out`은 그 App이 자기에게 붙은 App들에게 알려 주는 것을 정한다. `--next`: 한 server에 이만큼 붙어 보고 다음으로(기본 3초). `--return`: `SERVER`가 그만큼 내내 살아 있으면 돌아간다. 지금 돌려보내려면 `srf app server return APP SERVER`.

```bash
srf app fallback pak leader1 leader2 --silent 3 --slow-over 0.2 --slow-for 10 --server 192.168.0.10:9000 --config pc.yaml
srf app fallback leader1 --hand-out leader2 --server 192.168.0.10:9000 --config pc.yaml
```

### `srf app relay APP on|off [--filter-app APP]... [--filter-server NAME|all]...`

그 App이 자기에게 붙은 App들 사이를 이어 줄지, 무엇을 이을지 바꾼다([relay](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network_KO.md#누가-누구와-말할-수-있나--relay)). 거르기는 통째로 바뀐다. 열쇠는 `srf app server`와 같고, 둘 다 App을 다시 시작할 때까지만이다.

### `srf app run router [--name N] [--port P] [--host H] [--config APP_YAML] [--secret-key-file FILE] [--security on|off] [--relay-filter APP]...`

노드도 화면도 없이, 자기에게 붙은 App들을 이어 주는 App(중앙 서버)을 돌린다. 로봇과 뷰어는 서로에게 붙는 대신 여기에 붙는다(`servers`, `SRF_VIZ_SERVER`, `--server`). `srf app run`만 치면 돌릴 수 있는 것을 보여 준다.

```bash
srf app run router --port 9000 --config router.yaml --relay-filter viz    # viewers reach every robot, robots do not reach each other
```

| 옵션 | 기본값 | 뜻 |
|---|---|---|
| `--name` | `router` | 남들이 보는 App 이름 |
| `--port`, `--host` | `9000`, `0.0.0.0` | 듣는 곳 |
| `--config` | 없음 | router의 `network.security: true`, `network.secret_key_file`, `network.clients`가 든 app.yaml. 거기 있는 App만 붙는다. 목록이 비면 아무도 못 들어온다. `security: true`가 없으면 누구나 붙는다 |
| `--security` | `--config`에 적힌 대로, 없으면 `off` | `on`: `network.clients`에 있는 App만, 열쇠로 확인하고 붙는다. `off`: 누구나, 확인 없이, 암호화하지 않고 붙는다. `--config`보다 앞선다. 보안 칸(`secret_key_file`, `clients` 등)을 하나라도 적거나 열쇠를 주고 보안을 말하지 않으면 router가 시작하지 않는다. router와 거기 붙는 App의 설정이 같아야 한다 |
| `--secret-key-file` | 없음 | `--config`에 없을 때, router의 비밀 열쇠 |
| `--relay-filter` | 없음 | 보내는 쪽이나 받는 쪽이 이 [App들](#app-고르기) 가운데 하나일 때만 전달한다. 여럿이면 되풀이한다 (`--relay-filter viz --relay-filter '/robot.*/'`). **없으면 모두 전달되어 로봇 하나의 `cmd_vel`이 다른 로봇까지 몬다** — 이때는 경고를 찍는다 |

App이 붙고 떨어질 때마다 로그를 남긴다. 모르는 메시지 타입도 전달한다. 규칙은 엔진의 것이다: [relay](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network_KO.md#누가-누구와-말할-수-있나--relay). PC 한 대에서 늘어나는 왕복 시간: 16 B는 중간값 0.08 → 0.09 ms, 95 %에서 0.25 → 0.5 ms. 100 kB는 중간값 0.9 → 1.9 ms, 95 %에서 1.3 → 2.6 ms.

### `srf key new FILE` · `srf key show FILE`

`new`는 이 컴퓨터의 열쇠 한 쌍을 만든다: 비밀 열쇠는 FILE에 넣고(권한 600, 있는 파일은 절대 덮어쓰지 않는다) 공개 열쇠를 찍는다. `show`는 공개 열쇠를 다시 찍는다. 공개 열쇠를 상대 App의 `network.clients`, `servers`, `apps`에 넣는다. 파일은 이 컴퓨터에만 둔다.

### `srf bag …`

녹화, 재생, 요약, 내보내기, 보고서는 옵션과 함께 [bag.md](bag_KO.md)에 있다. 짧게:

| 명령 | 옵션 |
|---|---|
| `bag record [-a \| TOPIC...] -o FILE` | `--duration 10m`, `--compress`, `--max-size 500M`, `--max-duration 10m`, `--app APP` (`-o` 대신 `--output`) |
| `bag play FILE...` | `--rate R`, `--loop`, `--topics a,b`, `--start-offset SEC`, `--playback-duration SEC`, `--delay SEC`, `--start-paused`, `--remap old:=new,...`, `--port PORT` (with `--host ADDRESS`, `--security on\|off`) |
| `bag info FILE...` | `-v` |
| `bag export FILE... --format jsonl\|csv\|foxglove -o OUT` | `--topics a,b` |
| `bag report FILE...` | `--compare FILE`, `-o FILE.html` (없으면 웹 페이지를 쓰지 않는다) |

시간은 `30`(초) · `90s` · `10m` · `1h`로, 크기는 `1000` · `64K` · `500M` · `1G`로 쓴다.

## 짜임 · 동작

- 안에서는 `srf_engine::App` 하나를 만들어 **PeerNetwork client**로 그 App에 붙는다(`--server`가 `servers`가 된다). 그 App이 보기에는 peer가 하나 더 생긴 것뿐이다(`srf_topic`, `srf_service`, …).
- 연결을 5초 기다린다. 붙지 못하면 `로봇 HOST:PORT에 연결하지 못했다`를 찍고 종료 코드 1로 끝난다.
- `hz` / `echo`는 원격 토픽 목록에서 타입을 찾고(많아야 10번 다시 시도) 그 타입의 토픽 codec으로 구독한다. codec이 없는 타입은 받을 수 없다. 내 타입을 등록하려면 [bag.md › 내가 만든 메시지 타입 녹화하기](bag_KO.md#내가-만든-메시지-타입-녹화하기)를 본다.
- 인자 읽기: 값이 없는 옵션은 `-a`, `--loop`, `--compress`, `--services`, `--once`, `--full-length`, `-i`, `--include-message-info`, `-v`, `--verbose`, `-h`, `--help`다. 나머지 `--option`은 모두 뒤에 값을 받는다.

| 종료 코드 | 뜻 |
|---|---|
| 0 | 성공 (`hz`, `echo`, `relay`, `record`를 Ctrl+C로 멈춘 것 포함) |
| 1 | 연결 실패, 토픽이나 서비스를 찾지 못함, 예외 |
| 2 | 잘못 씀 (인자 빠짐, 모르는 명령). `srf --help`는 0으로, `srf topic --help`는 같은 사용법을 찍고 2로 끝난다 |

## 늘리기

하위 명령 하나 = 파일 하나. 새 명령을 더하려면:

1. `src/cli/<group>/<command>.cpp`에 `int my_command(const Args& args)`를 만든다 (함께 쓰는 도우미는 `common.hpp`에 있다: `server_address`, `peer_options`, `wait_connected`, `remote_topics`, `resolve` …)
2. `common.hpp`에 선언하고, `main.cpp`의 나눠 부르기와 `kUsage`에 한 줄씩 더한다
3. [`CMakeLists.txt`](../CMakeLists.txt)의 `srf_cli` 소스 목록에 더한다

## 주의할 점 · 한계

- `topic pub` 명령(터미널에서 내기)은 아직 없다. 조종하려면 웹 · Qt · 터미널 뷰어에서 [srf-teleop](https://github.com/dooboostore-robotics/srf-teleop)의 `teleop` 플러그인을 쓴다.
- `service call`은 String ↔ String 서비스만 된다.
- 액션 내부의 이벤트 토픽(`…/_action/event`)은 목록에 나오지만 원격으로 보낼 수 없다.

## 관련 문서

- [bag.md](bag_KO.md) — 녹화와 재생 자세히
- [앱 사이 통신](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network_KO.md) — 연결, 열쇠, 자동 찾기
- [엔진 개념](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README_KO.md) — 토픽, 서비스, QoS
- [뷰어 (viz)](https://github.com/dooboostore-robotics/srf-viz/blob/main/README_KO.md)

## 소스 위치

- [`src/main.cpp`](../src/main.cpp) — 사용법(`kUsage`)과 나눠 부르기
- [`src/cli/common.hpp`](../src/cli/common.hpp), `common.cpp` — `--server`/`--secret-key-file`/`--timeout`, 연결, 원격 토픽
- [`src/cli/topic/`](../src/cli/topic/) — `list.cpp`, `info.cpp`, `hz.cpp`, `echo.cpp`, `relay.cpp`
- [`src/cli/app/`](../src/cli/app/) — `list.cpp`, `info.cpp`, `graph.cpp`, `run.cpp`. `collect.cpp`가 App들을 찾는다
- [`src/cli/param/param.cpp`](../src/cli/param/param.cpp)
- [`src/cli/service/call.cpp`](../src/cli/service/call.cpp)
- [`src/cli/bag/`](../src/cli/bag/) — `record/play/info/export/report.cpp`, `summary.cpp`(`report`가 재는 것). `srf::bag` 라이브러리는 [`include/srf/bag/`](../include/srf/bag/) · [`src/bag/`](../src/bag/)에 있다
