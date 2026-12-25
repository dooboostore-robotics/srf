[English](architecture.md) · 한국어

# 구조

> **요약**: 명령 하나 `srf`와 라이브러리 하나 `srf::bag`이다. 명령은 또 하나의 App으로 다른 App에 붙는다. 라이브러리는 MCAP 파일을 쓰고 읽으며, 로봇 앱 안에서도 돌 수 있다. 명령 하나하나가 하는 일은 [srf-cli](srf-cli_KO.md)와 [bag](bag_KO.md)에 있다.

## 부품

```mermaid
flowchart LR
    M["main.cpp<br/>사용법, 나눠 부르기"] --> T["topic/ · param/<br/>service/ · app/"]
    M --> B["bag/"]
    T --> CO["common<br/>주소, 연결"]
    B --> CO
    B --> L["srf::bag"]
    CO --> E["srf-engine"]
    L --> E
    L <--> F[("MCAP 파일")]
```

| 부품 | 코드 | 하는 일 |
|---|---|---|
| 명령 | `src/main.cpp` | 사용법을 찍고, 명령마다 함수 하나를 부른다 |
| 묶음 | `src/cli/topic`, `param`, `service`, `app`, `bag` | 명령마다 파일 하나. 명령은 작은 `srf_engine::App`을 만들어 일을 하고 끝난다 |
| 공통 | `src/cli/common.*` | `--server` 같은 공통 옵션을 읽고, 연결을 기다리고, 원격 토픽 목록을 읽는다 |
| App 찾기 | `src/cli/app/collect.*` | `app list`, `app info`, `app graph`가 쓸 App들을 찾는다 |
| 녹화기 | `Recorder` (`srf/bag/recorder.hpp`) | App의 확장(Extension). 나오는 메시지를 모두 받아 파일에 쓴다 |
| 재생기 | `Player` (`srf/bag/player.hpp`) | App의 확장. 파일의 메시지를 녹화된 시각에 맞춰 다시 낸다 |
| 파일 | `Writer`, `Reader` (`srf/bag/mcap.hpp`) | MCAP 형식, 원하면 zstd 묶음으로 |

`srf bag record`와 `srf bag play`는 스스로 녹화하는 앱과 똑같은 `Recorder`와 `Player`를 쓴다.

## 스레드

- **Recorder**: 메시지를 내는 스레드는 메시지의 포인터를 큐에 넣기만 한다. 쓰는 스레드 하나가 메시지를 인코딩해서 파일에 쓴다.
- **Player**: 스레드 하나가 파일을 읽고, 각 메시지의 시각까지 기다렸다가 낸다. 노드가 다 만들어진 뒤에 시작한다. `pause`, `seek` 등은 그 스레드가 다음에 할 일만 정해 두고 바로 돌아온다.
- **명령들**: 자기 코드는 메인 스레드에서 돈다. 메시지를 받는 일은 엔진이 한다.

## 흐름

녹화:

```mermaid
sequenceDiagram
    participant N as 메시지를 내는 스레드
    participant Q as 큐
    participant W as 쓰는 스레드
    participant F as MCAP 파일
    N->>Q: 메시지의 포인터
    alt max_queue개가 이미 기다린다
        Note over Q: 새것을 버리고 센다
    else
        Q->>W: 기다리는 것 전부
        W->>F: 인코딩한 메시지
    end
    opt max_bytes나 max_duration에 닿았다
        W->>F: 닫고 다음 파일을 연다
        W->>F: 마지막 latched 메시지를 다시 쓴다
    end
    opt 쓰기가 실패한다
        Note over W: 로그를 남기고 녹화를 멈춘다
        Note over N: 앱은 계속 돈다
    end
```

끝날 때는 큐에 남은 것을 먼저 다 쓰고 파일을 닫는다.

재생:

```mermaid
sequenceDiagram
    participant F as MCAP 파일
    participant P as 재생 스레드
    participant S as 구독자들
    loop 메시지마다
        F->>P: 다음 메시지
        alt 고르지 않은 토픽이거나 모르는 타입
            Note over P: 건너뛴다
        else
            Note over P: 그 시각 ÷ rate까지 기다린다
            P->>S: 녹화된 QoS로 낸다
        end
    end
```

`as_fast_as_possible`이면 기다리지 않는다. `drive_clock`이면 메시지를 내기 전에 시뮬레이션 시간을 그 메시지의 시각으로 맞춘다.

## 메시지

이 저장소는 메시지 타입을 새로 정의하지 않는다. [srf-engine](https://github.com/dooboostore-robotics/srf-engine)의 토픽 codec 표에 있는 모든 타입을 녹화하고 재생하며, [내가 만든 타입](bag_KO.md#내가-만든-메시지-타입-녹화하기)도 된다. 파일은 [파일 형식](bag_KO.md#파일-형식)에 적혀 있다.
