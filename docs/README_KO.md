[English](README.md) · 한국어

# SRF 문서

이 저장소의 문서(`srf` 명령과 녹화 라이브러리 `srf::bag`)와, 나머지 문서가 어디 있는지다. 로봇 코드를 한 줄도 고치지 않고 밖에서 붙어 로봇을 **보고, 녹화하고, 부르는** 명령줄 도구다.

```mermaid
flowchart LR
  subgraph PC["내 PC / 노트북"]
    CLI["srf (명령 하나)<br/>topic · param<br/>service · app · bag"]
    FILE[("run1.mcap")]
  end
  subgraph ROBOT["로봇 (SRF 앱, --port 9000)"]
    NODES["노드들<br/>scan · odom · tf · rosout …"]
  end
  CLI <-- "PeerNetwork (TCP)" --> NODES
  CLI -- "bag record" --> FILE
  FILE -- "bag play" --> CLI
  ROBOT -. "UDP 알림 (앱 목록)" .-> CLI
```

## 이 저장소에 있는 것

| 문서 | 내용 |
|---|---|
| [저장소 README](../README_KO.md) | 철학, srf 패밀리, 빠른 시작, 빌드 |
| [srf 명령](srf-cli_KO.md) | `srf` 명령 전부 — `topic list/info/hz/echo/relay`, `param list/get/set`, `service call`, `app list/info/graph/run`, `bag …`, 공통 옵션 |
| [녹화와 재생 (MCAP)](bag_KO.md) | `srf bag` 자세히 — 녹화, 재생, 내보내기, 보고서. 앱 안에서 녹화(`srf::bag::Recorder`)와 재생(`Player`) |
| [구조](architecture_KO.md) | 부품, 스레드, 녹화와 재생이 가는 길 |

그림과 스크린샷은 [`images/`](images/)에 있다.

## 다른 곳에 있는 것

| 저장소 | 문서 |
|---|---|
| [srf-engine](https://github.com/dooboostore-robotics/srf-engine/blob/main/README_KO.md) | [엔진 안내서](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/README_KO.md) (노드 · 토픽과 QoS · executor · TF · 파라미터 · 서비스 · 액션 · 로그) · [앱 사이 통신](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/peer-network_KO.md) |
| | [내장 노드](https://github.com/dooboostore-robotics/srf-engine/blob/main/docs/nodes/README_KO.md) (어떤 노드가 어느 저장소에 있는지) |
| [srf-nav](https://github.com/dooboostore-robotics/srf-nav/blob/main/README_KO.md) | [내비게이션 (nav2)](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/nav2/README_KO.md) (costmap · planner · controller · behavior · BT navigator) · [navigator](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/navigator_KO.md) · [velocity_smoother](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/velocity_smoother_KO.md) · [collision_monitor](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/collision_monitor_KO.md) · [frontier_explorer](https://github.com/dooboostore-robotics/srf-nav/blob/main/docs/frontier_explorer_KO.md) |
| [srf-manipulation](https://github.com/dooboostore-robotics/srf-manipulation/blob/main/README_KO.md) | [팔 계획 (moveit)](https://github.com/dooboostore-robotics/srf-manipulation/blob/main/docs/moveit/README_KO.md) (move_group · 기구학 · planner · controller) · 팔 서보 · 팔 체인 |
| [srf-map](https://github.com/dooboostore-robotics/srf-map/blob/main/README_KO.md) | [map_server](https://github.com/dooboostore-robotics/srf-map/blob/main/docs/map_server_KO.md) · [map_saver](https://github.com/dooboostore-robotics/srf-map/blob/main/docs/map_saver_KO.md) · [map_catalog](https://github.com/dooboostore-robotics/srf-map/blob/main/docs/map_catalog_KO.md) · [map_marker](https://github.com/dooboostore-robotics/srf-map/blob/main/docs/map_marker_KO.md) · [map_io](https://github.com/dooboostore-robotics/srf-map/blob/main/docs/map_io_KO.md) |
| [srf-cartographer](https://github.com/dooboostore-robotics/srf-cartographer/blob/main/README_KO.md) | 2D SLAM |
| [srf-localization](https://github.com/dooboostore-robotics/srf-localization/blob/main/README_KO.md) | [diff_drive_odometry](https://github.com/dooboostore-robotics/srf-localization/blob/main/docs/diff_drive_odometry_KO.md) · [ekf](https://github.com/dooboostore-robotics/srf-localization/blob/main/docs/ekf_KO.md) |
| [srf-tf](https://github.com/dooboostore-robotics/srf-tf/blob/main/README_KO.md) | [robot_state_publisher](https://github.com/dooboostore-robotics/srf-tf/blob/main/docs/robot_state_publisher_KO.md) · [tf_echo](https://github.com/dooboostore-robotics/srf-tf/blob/main/docs/tf_echo_KO.md) |
| [srf-control](https://github.com/dooboostore-robotics/srf-control/blob/main/README_KO.md) | [하드웨어 제어](https://github.com/dooboostore-robotics/srf-control/blob/main/docs/control_KO.md) · [joint_state_broadcaster](https://github.com/dooboostore-robotics/srf-control/blob/main/docs/joint_state_broadcaster_KO.md) |
| [srf-mux](https://github.com/dooboostore-robotics/srf-mux/blob/main/README_KO.md) | [twist_mux](https://github.com/dooboostore-robotics/srf-mux/blob/main/docs/twist_mux_KO.md) |
| [srf-drone-swarm](https://github.com/dooboostore-robotics/srf-drone-swarm/blob/main/README_KO.md) | — |
| [srf-teleop](https://github.com/dooboostore-robotics/srf-teleop/blob/main/README_KO.md) | [leader_follower](https://github.com/dooboostore-robotics/srf-teleop/blob/main/docs/leader_follower_KO.md) |
| [srf-imu](https://github.com/dooboostore-robotics/srf-imu/blob/main/README_KO.md) | [imu_merge](https://github.com/dooboostore-robotics/srf-imu/blob/main/docs/imu_merge_KO.md) |
| [srf-lidar](https://github.com/dooboostore-robotics/srf-lidar/blob/main/README_KO.md) | [lidar_merge](https://github.com/dooboostore-robotics/srf-lidar/blob/main/docs/lidar_merge_KO.md) |
| [srf-point-cloud](https://github.com/dooboostore-robotics/srf-point-cloud/blob/main/README_KO.md) | [point_cloud_merge](https://github.com/dooboostore-robotics/srf-point-cloud/blob/main/docs/point_cloud_merge_KO.md) |
| [srf-point-cloud-reconstruction](https://github.com/dooboostore-robotics/srf-point-cloud-reconstruction/blob/main/README_KO.md) | point cloud에서 3D 표면, 물체, 스플랫 만들기 |
| [srf-scheduler](https://github.com/dooboostore-robotics/srf-scheduler/blob/main/README_KO.md) | cron 스케줄러 |
| [srf-system-agent](https://github.com/dooboostore-robotics/srf-system-agent/blob/main/README_KO.md) | 컴퓨터 상태, 명령, 터미널 |
| [srf-viz](https://github.com/dooboostore-robotics/srf-viz/blob/main/README_KO.md) | 뷰어: [웹](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/web_KO.md) · [Qt 플러그인](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/qt-plugins_KO.md) · [터미널 (TUI)](https://github.com/dooboostore-robotics/srf-viz/blob/main/docs/tui_KO.md) |
| [srf-simulator](https://github.com/dooboostore-robotics/srf-simulator/blob/main/README_KO.md) | 월드 · 로봇 · 센서 · 바뀌지 않는 스냅샷 · 참값 화면 · 화면 없이 돌리기 |
| [srf-twin](https://github.com/dooboostore-robotics/srf-twin/blob/main/README_KO.md) | 시뮬레이터 위의 디지털 트윈 |
| [srf-gym](https://github.com/dooboostore-robotics/srf-gym/blob/main/README_KO.md) | 시뮬레이터 안에서 학습하는 도구 |
| [opencr-srf](https://github.com/dooboostore-robotics/opencr-srf/blob/main/README_KO.md) · [lds03-srf](https://github.com/dooboostore-robotics/lds03-srf/blob/main/README_KO.md) · [realsense-srf](https://github.com/dooboostore-robotics/realsense-srf/blob/main/README_KO.md) · [picam-srf](https://github.com/dooboostore-robotics/picam-srf/blob/main/README_KO.md) · [iphone-srf](https://github.com/dooboostore-robotics/iphone-srf/blob/main/README_KO.md) · [android-srf](https://github.com/dooboostore-robotics/android-srf/blob/main/README_KO.md) | 하드웨어 드라이버 |
| [data-studio](https://github.com/dooboostore-robotics/data-studio/blob/main/README_KO.md) | 로봇 학습 데이터: 라벨과 데이터셋 · [세션 형식](https://github.com/dooboostore-robotics/data-studio/blob/main/docs/session-format_KO.md) |
| [ros2-bridge-srf](https://github.com/dooboostore-robotics/ros2-bridge-srf#readme) | ROS 2 다리 — 토픽, 서비스, 액션 ↔ rviz2 · nav2 · `ros2` CLI |
| [srf-examples](https://github.com/dooboostore-robotics/srf-examples/blob/main/README_KO.md) | 완성된 로봇 워크스페이스 |

## 문서 규칙

- **코드가 진실이다**: 파라미터 이름, 기본값, 토픽, 서비스는 코드(`declare_parameter`, `create_service` …)에서 그대로 옮긴다. 코드가 바뀌면 같은 커밋에서 문서도 고친다.
- **쉽게, 그림으로**: 한 줄 요약 → 언제 쓰나 → 그림(Mermaid) → 동작 → 인터페이스 표 → 쓰는 예 → 주의할 점과 한계 → 관련 문서 → 소스 위치.
- **문서는 저장소마다 자기 것을 둔다**: `docs/` 폴더(와 `README.md`)에. 저장소 안의 링크는 상대 경로로, 저장소 사이의 링크는 GitHub 전체 주소로 건다.
