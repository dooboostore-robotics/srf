[English](bag.md) · 한국어

# srf bag — 녹화 · 재생 · 분석

로봇에 흐르는 토픽을 파일로 담고, 다시 재생하고, 들여다본다. 파일은 공개 표준인 **MCAP**이라 `mcap` CLI나 Foxglove 같은 도구로도 열린다.

```bash
srf bag record -a -o run1.mcap --server 192.168.0.10:9000   # record (stop with Ctrl+C)
srf bag info run1.mcap                                      # what's inside
srf bag play run1.mcap --server 127.0.0.1:9000 --rate 2      # replay
```

로봇 코드는 고칠 필요가 없다. 로봇 앱이 PeerNetwork로 듣고 있기만 하면 된다(`--port 9000`).

> `srf`의 다른 명령(`topic`, `param`, `service`, `app`)과 공통 옵션은 [srf-cli.md](srf-cli_KO.md)에 있다. 스레드와 녹화가 가는 길: [구조](architecture_KO.md).

```mermaid
flowchart LR
  R["로봇 SRF 앱"] -- "PeerNetwork" --> REC["srf bag record"]
  REC --> F[("run1.mcap<br/>(MCAP 표준)")]
  F --> INFO["srf bag info / report"]
  F --> EXP["srf bag export<br/>jsonl · csv · foxglove · frames"]
  F --> PLAY["srf bag play"]
  PLAY -- "원래 시간 간격과 QoS" --> R2["로봇 / 시뮬레이터 / 알고리즘"]
  EXP --> FG["Foxglove · pandas …"]
```

## `srf` 명령 설치

`srf`는 실행 파일 하나이고 `bag`과 `topic`은 그 하위 명령이다(`ros2 bag`, `ros2 topic`과 같은 모양). srf와 함께 빌드된다(빌드에는 srf 옆에 [srf-engine](https://github.com/dooboostore-robotics/srf-engine)이 있거나 `-DSRF_ENGINE_DIR=`이 필요하다).

```bash
cmake -S srf -B srf/build -DCMAKE_BUILD_TYPE=Release
cmake --build srf/build --target srf_cli -j 4          # → srf/build/srf
cmake --install srf/build --prefix ~/.local          # → ~/.local/bin/srf (just `srf` if ~/.local/bin is on your PATH)
```

- PATH에 없으면 전체 경로로 부른다: `./srf/build/srf bag info run1.mcap`
- default-ws에서는 `./build.sh tools`가 빌드하고 경로를 알려 준다.
- 끄려면: `-DSRF_BUILD_TOOLS=OFF` (명령만 빠지고 `srf::bag` 라이브러리는 남는다).

## 폴더

```
include/srf/bag/  src/bag/   srf::bag library — MCAP, Recorder, Player (apps link it to record/replay in-process)
src/cli/bag/                 `srf bag` subcommands — record play info export report (summary.*: what report measures)
tests/test_bag.cpp
```

## 명령

| 명령 | 하는 일 |
|---|---|
| `srf bag record -a -o FILE` | 로봇에서 일어나는 것을 모두 녹화한다: 모든 토픽, 서비스 호출, 액션, 파라미터 · 노드 · App([담는 것](#녹화에-담기는-것)). 나중에 생긴 것도 담는다. 로봇이 처음 내기 시작한 토픽은 맨 앞 0.1초쯤이 빠질 수 있다. 내기 2초 전에 발행자를 만들어 둔 토픽은 빠지지 않는다 |
| `srf bag record scan odom tf -o FILE` | 고른 토픽만 |
| `srf bag record -a --app pak:lidar_front -o FILE` | [이 App이나 노드](srf-cli_KO.md#app-고르기)가 낸 것만 |
| `--duration 10m` | 정한 시간만 녹화한다 (`30` · `90s` · `10m` · `1h`) |
| `srf bag play FILE` | 원래 시간 간격과 원래 QoS로 재생한다 (늦게 붙은 쪽도 latched인 `map`, `tf_static`을 받는다) |
| `--rate R`, `--loop`, `--topics a,b`, `--start-offset SEC` | 재생 속도, 되풀이, 토픽 고르기, 앞부분 건너뛰기 (건너뛴 부분의 마지막 latched 값, 예를 들어 `map`과 `tf_static`은 낸 곳마다 하나씩 먼저 낸다) |
| `--playback-duration SEC`, `--delay SEC`, `--start-paused` | 녹화의 이만큼만 재생, 시작 전에 기다리기, 멈춘 채로 시작 |
| `srf bag play FILE --port 9000` | 앱에 붙는 대신 문을 연다: [서버로 재생하기](#서버로-재생하기) |
| `--app APP` (여럿이면 되풀이) | `record`: 이 앱들이 낸 것만. `play`: 이 앱들에게만. 화면의 앱 고르개와 같은 뜻이다 |
| `--remap old:=new,old2:=new2` | 녹화된 토픽을 다른 이름으로 낸다 (`--topics`에는 여전히 파일 안의 이름을 쓴다) |
| `--compress` | zstd 묶음으로 압축한다 (이 빌드에 libzstd가 있을 때) |
| `--max-size 500M`, `--max-duration 10m` | 파일을 나눈다: `run1_0.mcap`, `run1_1.mcap` … 새 파일마다 맨 앞에 가장 최근 latched 메시지(`map`, `tf_static`)를 다시 써서, 파일 하나만으로도 재생할 수 있다 |
| `srf bag play run1_*.mcap` | 나눈 파일을 한 시간축에서 이어서 재생한다 |
| `srf bag info [-v] FILE...` | 길이, 토픽, 타입, 개수, 평균 Hz. 파일 끝만 읽어 크기와 상관없이 바로 나온다. `-v`면 토픽마다 보낸 앱, 노드, 클래스와 개수 (나눈 파일에서는 latched 메시지를 파일마다 한 번씩 더 센다) |
| `srf bag export FILE... --format jsonl -o out.jsonl` | 한 줄에 메시지 하나 (JSON) |
| `srf bag export FILE... --format csv -o out/` | 토픽마다 CSV 하나 (안쪽 필드는 `a.b`, 짧은 숫자 배열은 `a[0]`, 긴 배열은 `a.len`) |
| `srf bag export FILE... --format foxglove -o fg.mcap` | 메시지가 JSON인 MCAP — Foxglove에서 그래프로 볼 때 |
| `srf bag export FILE... --format frames -o - [--start 초] [--end 초] [--every 초]` | 다른 프로그램이 이어 읽을 때: JSONL 과 같은 줄이고, 영상은 줄 (`"bytes":N`) 바로 뒤에 바이트 N개가 온다. `-` 는 표준 출력이다. `--start`, `--end` (`time` 과 같은 녹화 시각) 와 `--every` (토픽마다 영상을 그 초에 한 장까지) 는 모든 형식에서 된다 |
| `srf bag report FILE... [--compare FILE] [-o FILE.html]` | 녹화를 다 읽고 어디가 이상한지 말한다, [아래](#report)를 본다. `-o`면 그래프가 있는 웹 페이지 한 장도 쓴다 |

이미 있는 이름이면 녹화를 시작하지 않는다. 끊긴 녹화도, 파일을 나눌 때 `run1_N.mcap`이 하나라도 남아 있어도 그렇다. `srf bag record`와 앱 안의 `Recorder`가 같으니, 되풀이해 녹화하는 스크립트는 새 이름을 준다. 예: `-o "run-$(date +%Y%m%d-%H%M%S).mcap"`.

공통 옵션: `--server HOST:PORT` (기본: 환경 변수 `SRF_SERVER`, 없으면 `127.0.0.1:9000`. `auto` = 자동 찾기), `--secret-key-file FILE`과 `--server-public-key KEY` (붙을 수 있는 쪽을 목록으로 정해 둔 App용). 녹화 파일은 `-o` 대신 `--output`으로도 준다. `export`와 `report`도 `-o`와 `--output`을 모두 받는다.

## 녹화에 담기는 것

| 무엇 | 어떻게 |
|---|---|
| 토픽 | 모든 토픽. 녹화 전에 발행된 latched 값도 |
| 서비스 | 호출마다 요청과 답. ROS 2처럼 토픽 `<서비스>/_service_event`의 메시지(`srf_msgs/ServiceEvent`)로 담는다. 실패한 호출, 답이 없던 호출도 담는다 |
| 액션 | goal, feedback, 상태, 결과, 취소. 액션마다 토픽 하나 |
| 파라미터 · 노드 · App | 녹화를 시작할 때의 것, 바뀔 때마다, App이 떠날 때(메타데이터 `srf.app/<id>`, `srf.node/<id>/<노드>`) |
| 빠진 것 | 버린 메시지, 모르는 타입, 일부러 뺀 것의 수를 토픽마다(`srf.dropped`, `srf.unsupported`, `srf.withheld`), 내용을 뺀 서비스와 액션(`srf.withheld_contents`). `srf bag info`와 `srf bag report`가 보여 준다 |

- **비밀은 녹화하지 않는다.** 로봇 터미널(`system/terminal/*`)은 뺀다: 친 암호가 파일에 들어가기 때문이다(녹화하려면 토픽 이름을 적는다). 이름이 비밀임을 말하는 파라미터(`…token`, `…password`, `…secret`, `…key`)는 `<hidden>`으로 담는다. 비밀을 받는 서비스는 만드는 곳에서 그렇게 밝히고(`create_service(…, ServiceIntrospection::Metadata)`), 그러면 누가 언제 불렀는지만 담는다. 파라미터 서비스가 그렇다. 새 값은 `parameter_events`에 있다.
- 녹화하는 동안 서비스의 요청과 답이 녹화하는 App으로도 간다. 토픽을 구독할 수 있는 App이면 누구나 이것을 구독할 수 있다. [피어 네트워크](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network.md)를 본다.
- 재생하면 토픽은 명령까지 다시 발행한다. 서비스 호출과 액션은 보라고 이벤트로 발행할 뿐, 다시 부르지 않는다.
- 재생하는 동안에는 녹화할 때 있던 앱도 앱 목록에 보인다(`srf/apps`도 다른 토픽처럼 그대로 나간다).
- 화면의 녹화는 위쪽에서 고른 앱들이 낸 것을(`srf.recorded_apps`) 화면이 도는 컴퓨터에 한 파일로 담는다. 화면이나 다른 앱이 고른 로봇*에게* 보낸 명령은 들어 있지 않다. 그것도 담으려면 앱을 모두 고른다. 대상은 녹화를 시작할 때 정해진다. 로봇 자신에 녹화하려면 로봇에서 `srf bag record`를 쓴다.
- 보내는 앱이 녹화하는 곳으로 오는 길에 버린 메시지는 앱마다 센다(`srf.link/<앱>`). 그 가운데 서비스 · 액션 이벤트가 몇 개인지, 연결이 몇 번 끊겼는지도 적는다. 로봇은 서비스가 불린 것을 알리려고 느린 녹화기를 기다리지 않는다. 보내는 앱이 그 수를 2초마다 알리므로, 녹화가 끝나기 바로 앞 2초 동안 버린 것은 빠질 수 있다. 끊긴 동안 낸 것은 셀 수 없다.
- 녹화는 앱마다의 마지막 latched 값(지도, 로봇 모양)으로 시작한다. 녹화 전에 나온 것도 담긴다.

## Report

```bash
srf bag report run1.mcap                          # 어디가 이상한가, 그다음 표
srf bag report run1.mcap --compare run2.mcap      # 녹화 둘을 나란히
srf bag report run1.mcap -o run1.html             # 웹 페이지도: 길, 명령과 실제, 초당 메시지
```

첫 줄들이 볼 것을 말한다. 없으면 찾은 것이 없다는 뜻이다. 숫자는 그 아래 표에 있다.

| 표 | 재는 것 |
|---|---|
| 토픽 | 보통 간격, 끊김(보통 간격의 3배를 넘는 것), 기록 시각 - `header.stamp`, 거꾸로 간 시각, 용량의 비율 |
| 영상 | `header.stamp`로 본 빠진 장, 흐림(압축하지 않은 영상만, 앞뒤 장과 견준다), 깊이의 빈 화소, 깊이와 색의 시각 차 |
| IMU, 라이다 | 보통 값과 가장 큰 값, 튄 값, 숫자가 아닌 값 |
| 움직임 | `nav_msgs/Odometry`마다 거리, 최고 속도, 멈춤, 튐 |
| 서비스와 액션 | 부른 수, 실패, 가장 긴 것, 부른 곳 |
| App | App마다 노드와 파라미터, 떠난 때 |
| 명령과 실제 | `cmd_vel`과 `odom`, 관절 명령과 `joint_states`: 늦음과 그만큼 밀고 남은 차이 |

- latched 토픽에는 끊김이 없다. 명령은 필요할 때만 나오므로 세기만 하고 흠으로 말하지 않는다.
- `diagnostics`처럼 여러 노드가 함께 쓰는 토픽은 그 토픽의 느린 쪽 10 % 간격을 기준으로 본다.
- 끝을 맺지 못한 파일은 있는 데까지 읽고, 그렇다고 말한다.
- 잰 값: 4.0 GB 녹화(132초, 메시지 30,025개)가 디스크 캐시에 있으면 13.6초, 없으면 32초, 메모리 16 MB.

## 재생하기

**로봇을 붙이지 않은 화면에서 재생한다.** 그러면 섞일 것이 없고, 녹화할 때 화면이 보여 주던 것이 그대로 보인다. Qt나 터미널 화면의 Bag 패널을 열고, 파일을 고르고, 재생을 누른다. 명령줄에서는 `srf bag play run1.mcap --port 9000`이 문을 열고, 화면이 로봇에 붙듯이 거기에 붙는다.

- **켜져 있는 로봇에 재생하면 그 로봇의 지도가 망가진다.** 녹화된 `scan`, `odom`, `tf`, `imu`가 지금 것과 섞이고, 지도는 저절로 돌아오지 않는다. 화면과 `srf bag play`가 시작하기 전에 그렇다고 말한다. 꼭 그 로봇에 해야 하면 재생 뒤에 SLAM을 다시 켜거나, 명령만 재생한다(`--topics`, "명령만").
- 명령까지 모두 녹화된 그대로 나간다. 붙어 있는 로봇은 움직인다.
- 화면에서는 다른 명령처럼 위쪽의 앱 고르개가 정한다. 고른 앱(모두 골랐으면 모두) 가운데 재생을 열 때 붙어 있던 앱에게만 나간다. 나중에 붙은 로봇은 고르개를 바꿀 때까지 아무것도 받지 않고, 진짜 나가는 곳은 시간 막대에 보인다. 이 앱에 바로 붙은 앱만 받는다. 중계하는 앱 너머의 로봇은 받지 않는다. 도는 중에 바꾸면 재생도 따라가며(웹에서는 재생을 연 브라우저의 것만), 빠진 로봇에는 속도 0을 보낸다(녹화된 데이터가 아니라 멈춤 장치다). 화면 자신은 늘 다 받고, 녹화된 앱을 저마다 그 앱으로 보여 준다.
- 네트워크로는 녹화된 앱이 아니라 재생하는 앱이 보낸 것으로 간다. `srf bag play --port`에 붙은 화면은 녹화된 로봇 여럿을 앱 하나로 본다. 로봇을 갈라 보려면 화면에서 파일을 연다.
- 녹화에서도 재생에서도 내용, 시각, 이름은 바꾸지 않는다.

## 재생 조작하기

터미널에서는 맨 아래 두 줄이 지금 어디를 재생하는지 보여 주고, 로그는 그 위로 흐른다. 파일로 넘기면 상태가 바뀔 때와 10초마다 보통 한 줄로 찍힌다.

```text
20261223-134922-G.mcap: 00:26, 11 topics
Listening on 127.0.0.1:9561, security off: any app can connect
▶ Playing  00:06 / 00:26  [███░░░░░░░░░] 25%  1.2x  | 1 app: srf_topic  | 209 msg/s
Space pause · ←→ one message · Shift+←→ 5 s · ↑↓ rate · Ctrl+C quit
```

| 키 | 서비스 (`rosbag2_interfaces/srv/…`) | 하는 일 |
|---|---|---|
| Space | `rosbag2_player/pause`, `resume`, `toggle_paused`, `is_paused` | 멈추고 이어서 재생한다 |
| → | `rosbag2_player/play_next` | 멈춘 채 메시지 하나만 낸다 (재생 중에 누르면 멈춘다) |
| ← | `rosbag2_player/play_previous` | 멈춘 채 마지막 메시지 앞으로: 거기까지 토픽마다의 마지막 값을 낸다. 명령은 빼고. ROS 2에는 없고 우리가 더한 서비스다 |
| Shift+← → | | 5초 뒤로, 앞으로 (`seek`) |
| ↑ ↓ | `rosbag2_player/set_rate`, `get_rate` | 배속 ±0.1 |
| | `rosbag2_player/seek` | 녹화된 시각(초)으로 옮긴다. 그때까지의 마지막 latched 값을 먼저 낸다. 멈춰 있으면 다른 토픽의 마지막 값도 하나씩 내서 화면이 그 순간을 보여 준다 |

- 붙어 있는 로봇의 E-STOP을 사람이 누르면(`hardware/e_stop` 이 true) 재생이 멈춘다. 풀어도 멈춘 채로 있으니, 이어서 재생하려면 Space를 누른다.
- 이름은 ROS 2의 `rosbag2_player`와 같다. 타입은 `srf/bag/rosbag2_interfaces.hpp`에 있다(헤더만 쓰면 되고, 다른 프로세스에서 부르는 쪽은 `register_codecs()`를 한 번 부른다).
- 상태는 latched 토픽 `rosbag2_player/status`로 바뀔 때마다, 그리고 1초마다 나온다(JSON이 든 String: `state`, `time`, `start`, `end`, `rate`, `delay_left`, `loop`, `loops`, `played`). ROS 2에는 이런 토픽이 없다.
- **옮길 때와 `--start-offset`으로 건너뛸 때 명령은 내지 않는다.** 녹화 안에서 자리를 옮긴 것만으로 로봇이 움직이지 않는다. 타입이 Twist이거나, 이름의 낱말(`/`와 `_`로 나눈 것)에 `cmd`, `command`, `goal`, `target`, `setpoint`, `trajectory`, `teleop`, `jog`, `limit`, `initialpose`, `play`, `terminal`이 있으면 명령으로 본다. `status`로 끝나는 이름은 아니다(`srf::bag::is_command`). 이어서 재생할 때와 →로 하나씩 낼 때는 명령도 나간다.
- 멈추거나, 옮기거나, 끝나거나, 닫으면 이번 재생이 낸 속도 토픽에 0을 발행한다. 그래서 로봇이 바로 선다. 팔은 마지막 명령의 자세로 있다.
- 10초보다 짧게 뒤로 가면 Qt와 터미널 뷰어는 재생이 그 시각에 다시 이를 때까지 더 새로운 TF를 쓴다. 그동안 로봇이 나중 자리에 서 있다.
- 옮길 때는 파일의 색인으로 그 자리에 바로 간다. 옛 녹화와 끊긴 녹화에는 색인이 없어 그 시각까지 읽는다. 몇 GB면 몇 초 걸린다.

## 뷰어에서, 도는 App 안에서

[srf-viz](https://github.com/dooboostore-robotics/srf-viz#readme)의 Qt, 터미널 뷰어에는 Bag 패널이 있다: 녹화, 파일 고르기, 재생, 시간 옮기기. 그 뒤에 있는 것은 어느 App이나 띄울 수 있는 노드다. 예를 들어 로봇에 띄우면 로봇의 디스크에 녹화한다.

```cpp
#include "srf/bag/bag_node.hpp"

srf::bag::BagNode bag(context, {.folder = "/data/bags"});
```

| 서비스(String에 JSON, 답에는 `ok`와 `error`) | 하는 일 |
|---|---|
| `bag/list` | 폴더의 녹화들(새것부터)과 남은 디스크 |
| `bag/inspect` `{file}` | 토픽과 수, 그중 바퀴나 팔을 움직이는 것, 살아 있는 토픽과 이름이 같은 것 |
| `bag/open` `{file, only_here, topics, start_offset, paused}`, `bag/close` | 재생한다. 그다음은 위의 `rosbag2_player/*` |
| `bag/record`, `bag/stop_record` | 새 파일 `run-YYYYMMDD-HHMMSS.mcap`에 녹화한다 |

- 무엇을 녹화하고 재생하는지는 latched 토픽 `bag/status`에 있다.
- `folder` 안의 파일만 열 수 있고(`..`나 심볼릭 링크로도 못 나간다), 지우는 서비스는 없다.
- 서비스를 부를 수 있는 App이면 누구나 녹화할 수 있고, `BagNode::choose_apps`로 정한 App들(정하지 않았으면 모두) 가운데 그때 붙어 있는 것에 재생할 수 있다.

## 녹화 여럿을 나란히

파일을 여럿 주면 보통은 나눠 녹화한 하나로 본다. 앞에 이름을 붙이면(`PREFIX/=FILE`) 서로 다른 녹화로 보고 동시에 재생하며, 토픽은 저마다 그 이름 아래에 나온다:

```bash
srf bag play real/=run1.mcap sim/=run2.mcap --port 9000 --config player.yaml   # real/joint_states, sim/joint_states …
```

- 같은 때의 녹화는 시각을 그대로 둔다. 첫 녹화와 때가 겹치지 않는 녹화(다른 날, 또는 0에서 시작하는 시뮬레이션)는 같이 시작하도록 옮긴다. 메시지 안의 시각(`header.stamp`)은 녹화된 그대로다.
- `--topics`와 `--remap`에는 파일 안의 이름을 쓴다. 앞이름은 그 결과 앞에 붙는다.
- ROS 2는 `-i`로 여러 bag을 재생하지만 bag마다 이름을 붙이는 것은 없다.

## 서버로 재생하기

`--port`를 주면 `srf bag play`가 로봇처럼 다른 앱이 붙는 앱이 된다. 첫 앱이 붙으면 시작한다.

```bash
srf bag play run1.mcap --port 9000 --config player.yaml     # player.yaml 의 network.clients: 붙어도 되는 앱
srf bag play run1.mcap --port 9000                          # 네트워크의 누구나 붙는다 (믿을 수 있는 네트워크에서만)
```

- `--host` · `--config` · `--secret-key-file` · `--security`는 `srf app run router`와 같다. 보안은 기본으로 꺼져 있어 네트워크의 어느 앱이나 붙을 수 있고, 명령이 그렇다고 알린다. `--security on`이면 `network.clients`의 앱만 붙고, 적은 앱이 없으면 아무도 붙지 못한다.
- `--port`를 주면 아무 데도 붙지 않는다. `SRF_SERVER`도 보지 않는다. 둘 다 하려면 `--server`를 같이 준다.
- **녹화된 명령도 함께 나간다**(`cmd_vel`, `arm_joint_command` 등). 받은 실물 로봇은 움직인다. 녹화에 명령이 있으면 `srf bag play`가 경고를 찍는다. 실물 로봇이 붙는 곳에서는 `--topics`로 골라 재생한다.

## ROS 2와 같이 쓰기 — `srf_bag_to_ros2`

srf bag은 MCAP이지만 메시지는 SRF 방식으로 인코딩되어 있어서 `ros2 bag play`가 바로 읽지 못한다. ROS 환경에서 빌드한 [ROS 2 다리](https://github.com/dooboostore-robotics/ros2-bridge-srf#readme)(`srf_ros2_bridge` 패키지)의 `srf_bag_to_ros2`가 두 가지 일을 한다:

```bash
# 1) Saved file → ROS 2 bag (rosbag2, mcap, cdr). Then use ros2 bag play / info as usual
srf_bag_to_ros2 run1.mcap [run1_1.mcap ...] -o run1_ros2 [--topics imu,odom]
ros2 bag play run1_ros2

# 2) Replay straight onto ROS 2 topics without converting (original timing ÷ rate, published while reading the file)
srf_bag_to_ros2 run1.mcap --play [--rate 2] [--loop] [--topics imu,odom]
```

- 다리가 지원하는 타입만 바꾼다: TFMessage · LaserScan · Odometry · Imu · JointState · OccupancyGrid · Twist · Path · PoseStamped · PoseWithCovarianceStamped · String · Bool. 나머지(Image · DiagnosticArray · Log · MapMarkers 등)는 건너뛰고 몇 개인지 알려 준다.
- 토픽 이름은 `/` + SRF 토픽 이름이다(namespace 없음). `map`, `tf_static` 같은 latched 토픽은 `transient_local`로 낸다.
- 시각은 파일의 log time이다. 출력 폴더가 이미 있으면 rosbag2가 거절한다(덮어쓰지 않는다).
- 빌드: ROS를 source한 뒤 ros2-bridge-srf 폴더에서 `cmake -S . -B build && cmake --build build --target srf_bag_to_ros2` (`rosbag2_cpp`가 있을 때만 빌드된다).
- 확인한 것: 8초 녹화(메시지 5,482개, 토픽 49개) → 메시지 5,401개, 토픽 35개로 바뀜. `ros2 bag info`에 문제 없음. 두 길 모두 `/imu`가 50.0 Hz(원본과 같음). 건너뛴 것: Image 53 · DiagnosticArray 18 · Log 6 · MapMarkers 4.
- 반대 방향(ROS bag → srf bag)은 지원하지 않는다.

실시간으로 보려면 같은 도구의 `topic` 명령을 쓴다:

```bash
srf topic list            # topics and types
srf topic hz scan         # rate
srf topic echo rosout     # live log (including file:line)
```

## 녹화하는 두 가지 방법

| | 원격 (`srf bag record --server`) | 로봇 프로세스 안 (`Recorder`) |
|---|---|---|
| 코드 고치기 | 없음 | 한 줄 (default-ws에서는 `srf_default_ws_real --record PATH`) |
| 데이터가 가는 길 | 로봇 → PeerNetwork (TCP) → PC의 파일 | 내기 → 엿듣기 → 쓰는 스레드 → 로봇 디스크 |
| 로봇의 부담 | 구독한 토픽을 네트워크로 보내기 | 메시지마다 포인터 하나를 큐에 넣기 (~150 ns, 아래 참고) |
| WiFi가 끊기면 | 그동안은 아무것도 담기지 않는다 | 모두 담긴다 |

### 앱 안에서 녹화하기

```cpp
#include "srf/bag/recorder.hpp"

srf::bag::RecorderOptions bag;
bag.path = "/data/run1.mcap";
bag.topics = {"scan", "odom", "tf", "rosout"};   // empty = everything but secrets

srf_engine::App app(create_nodes, options, srf_engine::extensions(std::make_unique<srf::bag::Recorder>(bag)));
```

```cmake
target_link_libraries(my_robot PRIVATE srf_engine::srf_engine srf::bag)
```

- 다른 옵션: `compress`, 파일을 나누는 `max_bytes`와 `max_duration`(초), 디스크가 느릴 때 쌓아 둘 `max_queue`(메시지 100000개)와 `max_queue_bytes`(메모리의 1/4), `quiet`.
- 노드보다 먼저 시작하므로, 노드를 만드는 동안 나온 `map`, `tf_static`, `robot_description`도 담긴다.
- 메시지를 내는 스레드는 메시지 포인터(`shared_ptr<const T>`)를 큐에 넣기만 한다. 복사, 인코딩, 파일 쓰기는 쓰는 스레드가 한다.
- 쓰기가 실패하면(디스크가 가득 참 등) 녹화만 멈춘다: 오류 로그를 남기고 로봇 앱은 계속 돈다. 까닭은 `Recorder::stats().error`와 `bag/status`(`recording.error`)에 있고 화면이 보여 준다. `bag/stop_record`는 오류로 답하고, `srf bag record`는 1로 끝난다. 그때까지 쓴 것은 읽을 수 있다. 파일을 닫다가 난 실패도 예외를 던지지 않고 이렇게 알린다.
- 쓰는 스레드가 3초 밀리면 한 번 알리고, 쌓아 둘 자리가 차면 **로봇을 막지 않고** 메시지를 버리면서 센다. 토픽마다 버린 수는 파일에도 적고 `srf bag report`가 보여 준다. 닫을 때 한 줄로 알려 준다: `closed run1.mcap: 3060 messages, 1.3 MB, 1 file(s), dropped 0, unsupported 360, never arrived 0 (service and action events: 0)` (`unsupported` = 타입에 codec이 없어서 담지 못한 메시지).

### 앱 안에서 재생하기 — 알고리즘 재현, 회귀 시험

```cpp
#include "srf/bag/player.hpp"

srf::bag::PlayerOptions play;
play.path = "run1.mcap";
play.topics = {"scan", "odom", "tf"};
play.as_fast_as_possible = true;   // don't wait out the time gaps
play.drive_clock = true;           // if the Context uses SimulatedTimeSource, now() and timers follow the recorded time

auto player = std::make_unique<srf::bag::Player>(play);
auto* p = player.get();
srf_engine::App app(make_slam_nodes, sim_time_options, srf_engine::extensions(std::move(player)));
p->wait_finished();
```

다른 옵션: `prefixes`(파일 → 그 토픽들의 앞이름), `rate`, `delay`, `start_offset`, `playback_duration`, `start_paused`, `loop`, `remap`, `paths`(나눈 파일을 한 시간축으로), `start_when`(이것이 true를 돌려줄 때까지 기다림), `quiet`. `pause`, `resume`, `set_rate`, `play_next`, `seek`, `status`는 어느 스레드에서나 부른다. `drive_clock`이면 멈춘 동안 시계도 멈춘다. 시뮬레이션 시간은 되돌릴 수 없어서 `seek`는 앞으로만 가고 `loop`는 거절된다.

노드 코드는 그대로다. 진짜 센서 대신 녹화된 데이터를 받을 뿐이다. inline executor와 시뮬레이션 시간을 쓰면 매번 같은 차례로 돌아 같은 결과가 나오고, 실제 시간보다 빠르다.

## 파일 형식

- MCAP. 레코드: Header, Schema, Channel, Message, Chunk(1 MB쯤, `--compress`면 zstd), Message Index, Chunk Index, Metadata(빠진 것, App, 노드: [위](#녹화에-담기는-것)), DataEnd, Statistics(요약), Footer.
- 1초마다 디스크까지 내려보낸다(`fdatasync`). 조용한 토픽만 녹화할 때도 그렇다. 전원이 끊기면 마지막 1초쯤이 없고 나머지는 그대로 읽힌다. `info`, `play`, `report`가 끊긴 녹화라고 말한다.
- 메시지 본문은 SRF 바이너리(`topic_codec`, 네트워크로 보내는 것과 같은 바이트)이고 `message_encoding = "srf"`다. schema 이름은 SRF 타입 이름(`sensor_msgs/LaserScan` 등)이다.
- 채널 메타데이터에 `srf.kind`, `srf.qos.depth`, `srf.qos.durability`와, 정해져 있으면 `srf.qos.lifespan`, `srf.qos.deadline`을 담는다. 그래서 재생할 때 원래 QoS로 낸다.
- 한 토픽을 여럿이 보내면 보낸 쪽마다 채널이 따로 있고 메타데이터에 `srf.app`, `srf.app_id`, `srf.node`, `srf.node_class`가 들어간다(모르면 뺀다). 그래서 메시지마다 드는 비용이 없다. 읽을 때는 채널이 아니라 토픽 이름으로 읽는다. 재생은 보낸 쪽을 되살리지 않는다: 메시지는 재생하는 App에서 나온다. 예전 녹화에는 이 키가 없고, 전과 똑같이 읽힌다.
- 공식 MCAP 리더(Python `mcap`)가 압축하지 않은 파일, zstd로 압축한 파일, Foxglove로 내보낸 파일의 요약 · 채널 · 메시지를 읽는 것을 확인했다.

## 내가 만든 메시지 타입 녹화하기

녹화 · 재생 · 통신은 토픽 codec 표에 있는 타입만 다룬다(내장: 센서, TF, odom, 지도, 경로, 로그, 파라미터 이벤트 등). 내 타입은 한 번 등록한다:

```cpp
#include <string>

#include "srf_engine/net/topic_codec.hpp"

struct BatteryState { double voltage = 0; double percent = 0; };
SRF_MESSAGE_NAME(BatteryState, "my_robot/BatteryState")   // global scope
```

그리고 함수 안에서, 예를 들면 `main()` 맨 앞에서:

```cpp
srf_engine::net::register_topic_type<BatteryState>(
    64,  // transport ID: one of 64–255 (must match across peers; 1–63 are reserved by SRF)
    [](srf_engine::net::RpcWriter& w, const BatteryState& m) { w.f64(m.voltage); w.f64(m.percent); },
    [](srf_engine::net::RpcReader& r, BatteryState& m) { m.voltage = r.f64(); m.percent = r.f64(); return true; },
    [](std::string& json, const BatteryState& m) {   // optional: for srf bag export
      json += "{\"voltage\":" + std::to_string(m.voltage) + ",\"percent\":" + std::to_string(m.percent) + "}";
    });
```

등록하지 않은 타입은 녹화되지 않고, 닫을 때 `unsupported`로 개수만 나온다.

## 비용

srf-engine의 `srf_perf`에 있던 `intra.publish_deliver_recording`으로 쟀다(이 벤치마크는 그 뒤 srf-engine에서 빠졌고, 숫자는 그때 잰 그대로다). 녹화를 켜면 내기 → 받기가 메시지마다 120–150 ns쯤 늘어난다(Mac, 같은 메시지 객체를 100만 번 내는 가장 나쁜 경우). 초당 약 400만 개를 녹화하는 동안 하나도 버리지 않았다. 로봇의 토픽 속도(수십–수백 Hz)에서는 무시해도 되는 정도다.

1초마다 내려보내는 일은 기록 스레드가 하므로 토픽을 내는 쪽을 막지 않는다. NVMe 디스크의 PC에서 잰 값: 30 KB–1.6 MB면 10 ms쯤, 압축하지 않은 영상 37 MB면 34 ms(길게는 174 ms). SD 카드에서는 재지 않았다. 그 1초치를 카드가 쓰는 데 걸리는 만큼 걸리고, 카드보다 빠른 녹화는 밀려서 메시지를 버린다.

## 주의할 점 · 아직 안 되는 것

- 재생할 때 녹화된 서비스와 goal을 다시 부르기
- 이 프로그램이 타입을 모르는 서비스: 누가 언제 불렀는지는 담지만 내용은 못 담는다
- 원격 녹화(`srf bag record --server`)는 WiFi가 끊긴 동안 아무것도 담지 못한다. 빠짐없이 필요하면 앱 안의 `Recorder`를 쓴다.

## 관련 문서

- [srf 명령 전부](srf-cli_KO.md)
- [앱 사이 통신](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network_KO.md) — 원격 녹화가 어떻게 붙는지
- [엔진 개념](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README_KO.md) — QoS (latched, KEEP_ALL), Extension

## 소스 위치

- [`include/srf/bag/`](../include/srf/bag/) — `mcap.hpp`, `recorder.hpp`, `player.hpp`, `bag_node.hpp`
- [`src/bag/`](../src/bag/) — 구현
- [`src/cli/bag/`](../src/cli/bag/) (`record`, `play`, `info`, `export`, `report`) — `srf bag` 하위 명령. `summary`는 `report`가 재는 것이다
- [`tests/test_bag.cpp`](../tests/test_bag.cpp)
