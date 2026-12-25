[English](README.md) · 한국어

# SRF — Simple Robot Framework

**작고 단순한 부품으로 로봇을 만든다.** C++20이고, 이름은 ROS 2와 같고, 시뮬레이터와 로봇에서 같은 코드가 돈다. 이 저장소는 패밀리의 문이다: `srf` 명령, 녹화, 문서가 있다. [소개 페이지](https://dooboostore-robotics.github.io/package/srf).

![왼쪽: 시뮬레이션 방의 팔 달린 로봇. 오른쪽: 그 로봇이 만드는 지도를 뷰어로 본 것](docs/images/front/hero.jpg)

*왼쪽은 시뮬레이션 방, 오른쪽은 로봇이 지금까지 본 만큼을 뷰어로 본 것. 시뮬레이션.*

| 속을 들여다본다 | 녹화하고 다시 튼다 | 필요한 것만 쓴다 |
|---|---|---|
| `srf topic`, `srf param`, `srf app`이 도는 로봇을 밖에서 보고 바꾼다. 로봇 코드는 건드리지 않는다. | `srf bag`이 한 번 달린 것을 MCAP 파일 하나에 담고, 다시 틀고, 내보낸다. Foxglove에서도 열린다. | 내비게이션, 로봇 팔, 지도, 뷰어, 시뮬레이터, 드라이버가 저마다 [자기 저장소](#srf-패밀리)다. |

## 해 보기: 로봇을 녹화한다

시뮬레이션 로봇을 켜고 6초 동안 녹화한 다음, 안에 무엇이 있는지 본다. 토픽 열둘 가운데 넷만, 칸 사이를 좁혀 옮겼다:

```bash
../srf-simulator/build/srf_simulator --headless --port 9000 --duration 30 &
./build/srf bag record -a --duration 6 -o run1.mcap
./build/srf bag info run1.mcap
```

```text
file:      run1.mcap
size:      830.1 KB
duration:  6.00 s
messages:  1941

topic         type                     count      Hz      size  gaps (>3x median)
imu           sensor_msgs/Imu            601   100.0  188.7 KB  0
scan          sensor_msgs/LaserScan       60    10.0   90.4 KB  0
odom          nav_msgs/Odometry          300    50.0  213.0 KB  0
joint_states  sensor_msgs/JointState     300    50.0   23.7 KB  0
```

여기서 로봇은 이 저장소 옆에 빌드해 둔 [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator/blob/main/README_KO.md#시작하기) 데모다. `srf` 명령은 [시작하기](#시작하기)에서 만든다.

## 무엇이 들어 있나

**누구나 쉽게 다룰 수 있는 단순하고 빠른 로봇 소프트웨어 — 모든 수치는 공개한다.**

SRF는 C++20으로 작성한 로봇 프레임워크다. 노드, 토픽, timer, 서비스, 액션, 파라미터, 좌표 변환(TF)이라는
몇 가지 개념만으로 로봇을 조립하고, 같은 코드를 고치지 않고 시뮬레이터와 실제 하드웨어에서 그대로 실행한다.
코어는 C++ 표준 라이브러리와 zlib, zstd, libsodium만 사용한다.

이 저장소는 SRF 패밀리의 진입점이다. `srf` 명령줄 도구, `srf::bag` 녹화 라이브러리, 그리고 여러 저장소를 하나로 묶어 주는 문서가 들어 있다.

## 흐름

```mermaid
flowchart LR
    R["로봇 앱"] -- "토픽" --> C["srf bag record<br/>또는 앱 안의 Recorder"]
    C --> F[("run1.mcap")]
    F --> P["srf bag play<br/>또는 앱 안의 Player"]
    P -- "토픽" --> A["로봇 · 시뮬레이터<br/>알고리즘"]
    F --> I["srf bag info<br/>export · report"]
    R -- "topic · service<br/>parameter" --> W["srf topic · param<br/>service · app"]
```

짜임 · 스레드 · 녹화가 되는 차례: [architecture](docs/architecture_KO.md).

## 철학

### 1. 단순함
- **개념은 적게.** 노드 · 토픽 · Timer · 서비스 · 액션 · 파라미터 · TF. 이것만으로 부족할 때만 새 개념을 더한다.
- **설정 파일 대신 코드.** 노드 조립, 파라미터 기본값, 플러그인 등록이 모두 C++ 코드 안에 있으므로 컴파일러가 먼저 검사한다.
- **의존성이 적다.** 코어([srf-engine](https://github.com/dooboostore-robotics/srf-engine))는 C++ 표준 라이브러리와 zlib, zstd, libsodium만 쓴다. GUI(Qt)와 웹은 필요할 때만 붙인다.
- **방법은 하나.** 같은 일을 하는 여러 경로를 두지 않는다. 쓰지 않는 코드는 지운다.

### 2. 빠름
- **복사 없음.** 한 프로세스 안에서 publish 한 번은 모든 subscriber가 공유하는 `shared_ptr<const T>` 하나다.
- **불필요한 스레드 없음.** 공유 worker pool 하나만 있으며, 노드나 subscription마다 스레드를 만들지 않는다.
- **필요할 때만 직렬화.** 다른 프로세스가 subscribe한 토픽만 인코딩하고, 한 프레임을 여러 peer가 공유한다.
- **측정한 뒤에 최적화.** 성능 주장에는 측정한 머신과 시나리오를 함께 적는다.

### 3. 쉬움
- **CMake 한 번이면 빌드 끝.** [srf-viz](https://github.com/dooboostore-robotics/srf-viz)와 [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator)를 srf 옆에 두면 뷰어와 시뮬레이터도 함께 빌드되어, 로봇 없이도 바로 무언가를 움직여 볼 수 있다.
- **노드 하나 = 클래스 하나.** `Node`를 상속하고, 생성자에서 subscription과 timer를 만들면 끝이다.
- **lock을 몰라도 된다.** 한 노드의 콜백은 절대 동시에 실행되지 않으므로 노드 멤버를 그대로 써도 된다.
- **결정적인 테스트.** inline executor와 시뮬레이션 시간을 쓰면 같은 입력은 항상 같은 결과를 낸다.

### 4. 투명함
- **조건을 밝힌 수치.** 성능 수치마다 어디서 어떻게 측정했는지 적혀 있다. 벤치마크 프로그램은 srf-engine에서 제거되어, 다시 측정하려면 새로 작성해야 한다.
- **같은 조건에서만 비교.** 같은 머신, 같은 컨테이너, 같은 시나리오 이름. SRF가 지는 항목도 표에 그대로 남겨 둔다.
- **숨은 동작 없음.** 숨은 스레드도, 숨은 복사도, 숨은 설정 파일도 없다. 코드에 쓰인 그대로 동작한다.

## srf 패밀리

| 저장소 | 설명 |
|---|---|
| **srf** (이 저장소) | `srf` 명령(`topic` · `param` · `service` · `app` · `key` · `bag`), `srf::bag` 녹화/재생 라이브러리, 패밀리 문서 |
| [srf-engine](https://github.com/dooboostore-robotics/srf-engine) | 코어 라이브러리 `srf_engine::srf_engine`: 노드, 토픽 + QoS, executor, 파라미터, 서비스, 액션, PeerNetwork, 진단 — 노드를 작성하려면 여기서 시작한다 |
| [srf-nav](https://github.com/dooboostore-robotics/srf-nav) | 내비게이션 `srf_nav::srf_nav`: Nav2 스타일 스택(costmap, planner, controller, behavior, BT navigator), navigator, velocity smoother, collision monitor, frontier 탐색, nav2 메시지; 뷰어용 내비게이션 · SLAM · 지도 편집 패널 |
| [srf-manipulation](https://github.com/dooboostore-robotics/srf-manipulation) | 로봇 팔 `srf_manipulation::srf_manipulation`: MoveIt 스타일 planning(move_group, kinematics, planner, execution), arm servo, URDF arm chain, moveit 메시지; Qt · 웹 뷰어용 manipulator 패널 |
| [srf-tf](https://github.com/dooboostore-robotics/srf-tf) | 좌표 변환 `srf_tf::srf_tf`: TF buffer, listener와 broadcaster, robot_state_publisher(URDF → TF), tf_echo; 뷰어의 TF 축 · 로봇 모델 표시 |
| [srf-localization](https://github.com/dooboostore-robotics/srf-localization) | 위치 추정 `srf_localization::srf_localization`: 바퀴 odometry(diff_drive_odometry)와 odometry + IMU EKF; 뷰어의 odometry · 지나온 길 표시 |
| [srf-cartographer](https://github.com/dooboostore-robotics/srf-cartographer) | 2D SLAM `srf_cartographer::srf_cartographer`: 확률 격자에 대한 scan matching, `map → odom` TF, mapping / localization 모드 |
| [srf-map](https://github.com/dooboostore-robotics/srf-map) | 지도 `srf_map::srf_map`: nav2 지도 파일(map_io), map server / saver / catalog 노드와 map_marker 노드(이름 붙은 마커와 keepout / speed 구역, `markers.yaml`); 뷰어의 지도 레이어와 마커 패널 |
| [srf-control](https://github.com/dooboostore-robotics/srf-control) | 하드웨어 제어 `srf_control::srf_control`(ros2_control 방식): 하드웨어 인터페이스, 읽기 · 쓰기 루프, controller manager, joint state broadcaster, trajectory · forward command · diff drive controller |
| [srf-mux](https://github.com/dooboostore-robotics/srf-mux) | Command mux `srf_mux::srf_mux`: 여러 속도 명령(`twist_mux`) · 팔 관절 명령(`joint_state_mux`) 중 우선순위가 가장 높고 살아 있는 것 하나만 내보낸다 |
| [srf-teleop](https://github.com/dooboostore-robotics/srf-teleop) | 사람이 몰기 `srf_teleop::srf_teleop`: 손으로 움직이는 로봇을 다른 로봇이 따라 하기 (`leader_follower`), 뷰어 plugin `teleop` · `teleop_drone` (web · Qt · 터미널) |
| [srf-imu](https://github.com/dooboostore-robotics/srf-imu) | IMU 합치기 `srf_imu::srf_imu`: IMU 여럿을 `imu/data` 하나로 (`imu_merge`) |
| [srf-lidar](https://github.com/dooboostore-robotics/srf-lidar) | 2D 라이다 합치기 `srf_lidar::srf_lidar`: 라이다 여럿의 스캔을 `merged/scan` 하나로 (`lidar_merge`) |
| [srf-point-cloud](https://github.com/dooboostore-robotics/srf-point-cloud) | 점구름 노드 `srf_point_cloud::srf_point_cloud`: 여러 센서의 점구름을 하나로 (`point_cloud_merge`) |
| [srf-point-cloud-reconstruction](https://github.com/dooboostore-robotics/srf-point-cloud-reconstruction) | 3D 재구성 `srf_point_cloud_reconstruction::srf_point_cloud_reconstruction`: 카메라 점구름과 TF로 만드는 TSDF 표면, 바닥 위 물체를 마커로, Gaussian splat |
| [srf-scheduler](https://github.com/dooboostore-robotics/srf-scheduler) | 스케줄러 `srf_scheduler::srf_scheduler`: cron 시각에 String 액션으로 goal을 보낸다("매일 9시에 재활용품 분류하기"); 작업과 실행 기록은 파일에 저장된다; 뷰어의 스케줄러 패널 |
| [srf-system-agent](https://github.com/dooboostore-robotics/srf-system-agent) | 로봇 OS 위에서 도는 노드 `srf_system_agent::srf_system_agent`: `diagnostics`로 머신 상태(CPU, RAM, 온도, GPU), 웹 · Qt 뷰어용 `system/command`와 PTY 터미널 |
| [srf-viz](https://github.com/dooboostore-robotics/srf-viz) | 네트워크로 로봇에 붙는 뷰어: Qt(3D/2D), 웹(브라우저), 터미널(SSH), 진단 패널. 코어는 장면만 그리고, 위 라이브러리마다 자기 패널과 지도 레이어를 플러그인으로 붙인다 |
| [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator) | 같은 로봇 코드를 실행하는 바닥 평면 시뮬레이터(월드, 로봇, 센서, ground truth 뷰) |
| [srf-twin](https://github.com/dooboostore-robotics/srf-twin) | srf-simulator 위의 디지털 트윈 `srf_twin::srf_twin`: 센서로 만든 지도를 시뮬레이터의 월드로, calibration, 진짜 로봇을 따라 하는 mirror |
| [srf-gym](https://github.com/dooboostore-robotics/srf-gym) | Python 패키지 `srf_gym`: 시뮬레이터에서 학습할 때 쓰는 도구 |
| [data-studio](https://github.com/dooboostore-robotics/data-studio) | 로봇 학습 데이터에 라벨을 달고 고르는 로컬 웹 앱 |
| [ros2-bridge-srf](https://github.com/dooboostore-robotics/ros2-bridge-srf) | 선택 사항인 ROS 2 브리지(rviz2, nav2, `ros2 topic`), ROS 환경에서만 빌드된다 |
| [opencr-srf](https://github.com/dooboostore-robotics/opencr-srf) · [lds03-srf](https://github.com/dooboostore-robotics/lds03-srf) · [realsense-srf](https://github.com/dooboostore-robotics/realsense-srf) · [picam-srf](https://github.com/dooboostore-robotics/picam-srf) · [iphone-srf](https://github.com/dooboostore-robotics/iphone-srf) · [android-srf](https://github.com/dooboostore-robotics/android-srf) | 하드웨어 드라이버: ROBOTIS OpenCR 보드(+ 펌웨어), LDS-03 라이다, Intel RealSense D400 카메라, Raspberry Pi 카메라, 아이폰, 안드로이드 폰 |
| [srf-examples](https://github.com/dooboostore-robotics/srf-examples) | 위의 모든 저장소를 submodule로 가져오는 완성된 로봇 워크스페이스 |

## 시작하기

여기서는 `srf` 명령과 `srf::bag`만 따로 빌드한다. 시뮬레이터에서 로봇 전체가 돌아가는 모습을 보려면 [srf-examples 시작하기](https://github.com/dooboostore-robotics/srf-examples/blob/main/README_KO.md#시작하기)를 따라 한다.

블록을 순서대로 복사한다. 각 블록은 macOS와 깨끗한 Ubuntu 24.04, 26.04 머신에서 적힌 그대로 실행해 보았다.

### 1. 사전 준비

CMake 3.25 이상, C++20 컴파일러, git, zlib, zstd, libsodium.

**macOS** — Xcode Command Line Tools(컴파일러, git, zlib)와 [Homebrew](https://brew.sh):

```bash
xcode-select --install
brew install cmake zstd libsodium
```

**Ubuntu 24.04 / 26.04**:

```bash
sudo apt update && sudo apt install -y build-essential cmake git zlib1g-dev libzstd-dev libsodium-dev
```

macOS에서는 Apple Clang 21(Xcode 27) + CMake 3.28, GCC 13 + CMake 3.28(Ubuntu 24.04), GCC 15 + CMake 4.2(Ubuntu 26.04)로 테스트했다.

### 2. 소스 받기

```bash
git clone https://github.com/dooboostore-robotics/srf.git && cd srf
```

### 3. Configure

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
```

srf에는 [srf-engine](https://github.com/dooboostore-robotics/srf-engine)이 필요하다. 이 저장소 옆에 체크아웃이 있으면(`../srf-engine` 또는 `-DSRF_ENGINE_DIR=/path`) 그것을 쓰고, 없으면 첫 configure 때 GitHub에서 내려받으므로(`-DSRF_ENGINE_GIT_TAG=main`) 네트워크가 필요하다. 빌드를 빠르게 하려면 `-G Ninja`를 붙인다(`brew install ninja` / `sudo apt install ninja-build`).

### 4. 빌드

```bash
cmake --build build -j 4
```

### 5. 테스트

```bash
ctest --test-dir build --output-on-failure
```

`100% tests passed, 0 tests failed out of 2`가 보여야 한다(`srf_bag_tests`와 엔진의 `srf_engine_tests`).

### 6. 실행해 보기

```bash
./build/srf --help
```

하위 명령 목록이 나온다 — `bag record / play / info / export / report`, `topic list / hz / info / echo / relay`, `param list / get / set`, `service call`, `app list / info / graph / run / server`, `key new / show`. `--server HOST:PORT`로 실행 중인 App을 가리킨다(`--port 9000`으로 띄운 [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator/blob/main/README_KO.md#시작하기) 데모가 한 예다). `srf`를 `PATH`에 넣으려면: `cmake --install build --prefix ~/.local` (→ `~/.local/bin/srf`).

### 7. 내 프로젝트에서 쓰기

로봇 프로세스 안에서 녹화하려면 `srf::bag`을 링크한다. CMake의 FetchContent를 쓰는 경우(프로젝트에 이미 `srf_engine::srf_engine`이 없으면 srf-engine도 함께 받아진다):

```cmake
cmake_minimum_required(VERSION 3.25)
project(my_robot LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)

include(FetchContent)
set(SRF_BUILD_TOOLS OFF)   # 라이브러리만, srf 명령은 빼고
FetchContent_Declare(srf GIT_REPOSITORY https://github.com/dooboostore-robotics/srf.git GIT_TAG main GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(srf)

add_executable(my_robot main.cpp)
target_link_libraries(my_robot PRIVATE srf::bag)
```

또는 `libs/` 아래에 git submodule로 나란히 두는 방법도 있다([srf-examples](https://github.com/dooboostore-robotics/srf-examples)가 이렇게 한다). 엔진을 먼저 추가한다:

```bash
git submodule add https://github.com/dooboostore-robotics/srf-engine.git libs/srf-engine
git submodule add https://github.com/dooboostore-robotics/srf.git libs/srf
```

```cmake
add_subdirectory(libs/srf-engine)
add_subdirectory(libs/srf)
target_link_libraries(my_robot PRIVATE srf::bag)
```

`GIT_TAG main`은 최신 커밋을 따라간다. 빌드를 재현 가능하게 하려면 커밋 해시로 고정한다.

### 8. 문제 해결

- **`CMake 3.25 or higher is required`** — CMake가 너무 오래되었다(Ubuntu 22.04에는 3.22가 들어 있다). [Kitware의 APT 저장소](https://apt.kitware.com/)나 `pip install cmake`로 새 버전을 설치한다.
- **첫 configure가 `srf_engine`에서 멈추거나 실패함** — GitHub에서 srf-engine을 clone하는 중이다. 네트워크/프록시를 확인하거나, 이 저장소 옆에 직접 clone한 뒤(`git clone https://github.com/dooboostore-robotics/srf-engine.git ../srf-engine`) 다시 configure한다.
- **`Could not find ZSTD_LIBRARY`** (또는 `ZSTD_INCLUDE_DIR`) — `zstd`(macOS) / `libzstd-dev`(Ubuntu)를 설치하고 다시 configure한다.
- **`srf topic …` / `srf app list`가 아무것도 찾지 못함** — 듣고 있는 App이 없다. 먼저 서버 포트를 지정해 앱을 실행한다. `topic`, `param`, `service`, `bag`은 `--server`(기본값 `127.0.0.1:9000`)에 붙고, `app list / info / graph`는 `--server`가 없으면 2초(`--seconds`) 동안 네트워크에서 App을 찾는다.
- **컴파일러나 CMake 버전을 바꾼 뒤 이상한 오류가 남** — 새 빌드 디렉터리로 configure하거나 `build/`를 지운다.
- **빌드 중 머신이 극도로 느려지거나 컴파일러가 강제 종료됨** — 기본 Makefile generator에서 숫자 없는 `-j`는 모든 컴파일 작업을 한꺼번에 시작한다. 그래서 여기 빌드 명령은 `-j 4`를 쓴다. 코어와 RAM이 더 많다면(작업당 약 1 GB) 숫자를 올리거나, 알아서 적당한 숫자를 고르는 `-G Ninja`로 configure한다.

## 전체 스택 워크스페이스 빌드

[srf-nav](https://github.com/dooboostore-robotics/srf-nav), [srf-manipulation](https://github.com/dooboostore-robotics/srf-manipulation), [srf-viz](https://github.com/dooboostore-robotics/srf-viz), [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator) 중 일부나 전부가 srf 옆에 있으면(`../srf-nav`, `../srf-manipulation`, `../srf-viz`, `../srf-simulator` 또는 `-DSRF_NAV_DIR=` / `-DSRF_MANIPULATION_DIR=` / `-DSRF_VIZ_DIR=` / `-DSRF_SIMULATOR_DIR=`) 같은 빌드에서 그것들도 함께 빌드한다 — 전체 스택을 빌드 디렉터리 하나로: `build/nav/srf_nav_tests`, `build/manipulation/srf_manipulation_tests`, `build/viz/web/srf_viz_web`, `build/viz/tui/srf_viz_tui`, `build/simulator/srf_simulator`. 옵션: `SRF_BUILD_TOOLS`(`srf` 명령, 기본값 ON), `SRF_BUILD_TESTS`, `SRF_SANITIZE=thread|address|undefined`.

## srf 명령

로봇 코드를 고치지 않고 밖에서 로봇을 관찰하고, 호출하고, 녹화하는 실행 파일 하나다(`ros2 topic` / `ros2 bag`을 본떴다). PeerNetwork로 듣고 있는 SRF 앱이라면 어디에나 붙는다.

```bash
srf topic list        --server 192.168.0.10:9000      # 토픽과 타입
srf topic hz scan     --server 192.168.0.10:9000      # 주기
srf topic info -v scan --server 192.168.0.10:9000     # 발행자, 구독자, QoS, 버린 수
srf topic echo rosout --server 192.168.0.10:9000      # 실시간 로그
srf topic echo imu --once                            # 메시지 내용을 YAML로 (모든 타입, --field a.b면 그 필드만)
srf topic relay scan scan2                           # 돌고 있는 토픽을 다른 이름으로 다시 발행
srf param set lds03 enable_scan false                # 노드의 파라미터, enable_<topic>은 토픽을 끄고 켠다
srf service call prompt/submit "put the can in"      # String 요청/응답 서비스
srf app list                                         # 네트워크의 App과 그 너머의 App
srf app info pak                                     # App 하나: 토픽, 서비스, 연결, 시계
srf app graph                                        # App들의 연결, 토픽을 내는 App
srf app run router --relay-filter viz                # 로봇과 viz를 잇되 로봇끼리는 잇지 않는다 ('/viz.*/' = 이름 전체에 맞는 regex)
```

recycling-ws 시뮬레이터에 대고 돌린 결과:

```text
$ srf topic hz scan --server 127.0.0.1:9000
scan: 10.01 Hz  (min 98.4 ms, max 100.8 ms, n=10)
scan: 9.99 Hz  (min 99.4 ms, max 100.8 ms, n=10)
scan: 10.00 Hz  (min 99.4 ms, max 100.4 ms, n=10)
```

`--server`의 기본값은 `$SRF_SERVER`, 없으면 `127.0.0.1:9000`이다. `--server auto`는 찾은 App이 하나뿐일 때 거기에 붙는다. 목록에 있는 App만 받는 App에는 `--secret-key-file FILE --server-public-key KEY`를 쓴다(열쇠는 `srf key new FILE`로 만든다). 모든 명령과 옵션: [docs/srf-cli.md](docs/srf-cli_KO.md).

## 녹화 (srf::bag)

```bash
srf bag record -a -o run1.mcap --server 192.168.0.10:9000 # 녹화 (MCAP, 로봇 터미널은 빼고)
srf bag info run1.mcap                                   # 길이, 토픽, 개수
srf bag play run1.mcap --server 127.0.0.1:9000            # 재생
srf bag play run1.mcap --remap scan:=scan_old            # 다른 이름으로 재생
srf bag play run1.mcap --port 9000 --config player.yaml  # 앱들이 로봇에 붙듯 재생기에 붙는다
srf bag export run1.mcap --format csv -o out/            # 내보내기 (jsonl / csv / foxglove)
srf bag report run1.mcap                                 # 어디가 이상한가 (-o page.html: 그래프까지)
```

```text
$ srf bag info run1.mcap        # recycling-ws 시뮬레이터 6 초
file:      run1.mcap
size:      737.3 KB
start:     2026-12-24 21:10:03
duration:  5.79 s
messages:  1572

topic                                type                                   count        Hz
odom                                 nav_msgs/Odometry                        194      33.5
tf                                   tf2_msgs/TFMessage                      1320     228.0
scan                                 sensor_msgs/LaserScan                     58      10.0
```

파일은 표준 MCAP이므로 `mcap` CLI와 Foxglove에서도 열린다. 대신 로봇 프로세스 안에서 녹화하려면(WiFi가 끊겨도 잃는 데이터가 없다) `srf_engine::App`에 `srf::bag::Recorder` 확장을 추가하고 `srf::bag`을 링크한다. 자세한 내용은 [docs/bag.md](docs/bag_KO.md)에 있다.

## 디렉터리 구성

```
include/srf/bag/   srf::bag public headers — mcap.hpp, recorder.hpp, player.hpp
src/bag/           srf::bag implementation (MCAP writer/reader, Recorder, Player)
src/main.cpp       the srf command entry point: usage and dispatch to src/cli/
src/cli/           the srf sub-commands — common.*, topic/, param/, service/, app/, key/, bag/
tests/             srf_bag_tests
docs/              docs for this repo + the family index
```

## 문서

[docs/README.md](docs/README_KO.md) — srf 명령과 녹화, 그리고 다른 모든 저장소 문서의 목록(엔진 가이드, 내장 노드, 뷰어, 시뮬레이터, ROS 2 브리지).

## 라이선스

[MIT](LICENSE)
