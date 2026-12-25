English · [한국어](architecture_KO.md)

# Architecture

> **Summary**: One command, `srf`, and one library, `srf::bag`. The command attaches to an App as one more App; the library writes and reads MCAP files and can also run inside a robot app. What each command does is in [srf-cli](srf-cli.md) and [bag](bag.md).

## Parts

```mermaid
flowchart LR
    M["main.cpp<br/>usage, dispatch"] --> T["topic/ · param/<br/>service/ · app/"]
    M --> B["bag/"]
    T --> CO["common<br/>address, connection"]
    B --> CO
    B --> L["srf::bag"]
    CO --> E["srf-engine"]
    L --> E
    L <--> F[("MCAP file")]
```

| Part | Code | What it does |
|---|---|---|
| command | `src/main.cpp` | Prints the usage and calls one function per command |
| groups | `src/cli/topic`, `param`, `service`, `app`, `bag` | One file per command; a command makes a small `srf_engine::App`, does its work and ends |
| common | `src/cli/common.*` | Reads `--server` and the other shared options, waits for the connection, reads the list of remote topics |
| Apps | `src/cli/app/collect.*` | Finds the Apps for `app list`, `app info` and `app graph` |
| recorder | `Recorder` (`srf/bag/recorder.hpp`) | Extension of an App: takes every published message and writes it to a file |
| player | `Player` (`srf/bag/player.hpp`) | Extension of an App: publishes the messages of a file again, at the recorded times |
| file | `Writer`, `Reader` (`srf/bag/mcap.hpp`) | The MCAP format, optionally in zstd chunks |

`srf bag record` and `srf bag play` use the same `Recorder` and `Player` as an app that records itself.

## Threads

- **Recorder**: the publishing thread only puts a pointer to the message into a queue. One writer thread encodes the messages and writes the file.
- **Player**: one thread reads the file, waits for the time of each message and publishes it. It starts after the nodes have been created. `pause`, `seek` and the others only set what that thread does next, so they return at once.
- **The commands**: their own code runs on the main thread; receiving messages is the engine's work.

## Flow

Recording:

```mermaid
sequenceDiagram
    participant N as publishing thread
    participant Q as queue
    participant W as writer thread
    participant F as MCAP file
    N->>Q: pointer to the message
    alt max_queue messages are waiting
        Note over Q: drop the new one, count it
    else
        Q->>W: everything that is waiting
        W->>F: encoded message
    end
    opt max_bytes or max_duration reached
        W->>F: close, open the next file
        W->>F: last latched messages again
    end
    opt writing fails
        Note over W: log it, stop recording
        Note over N: the app runs on
    end
```

At the end the writer first writes what is still in the queue, then closes the file.

Replay:

```mermaid
sequenceDiagram
    participant F as MCAP file
    participant P as player thread
    participant S as subscribers
    loop every message
        F->>P: next message
        alt topic not chosen, or type not known
            Note over P: skip it
        else
            Note over P: wait until its time ÷ rate
            P->>S: publish with the recorded QoS
        end
    end
```

With `as_fast_as_possible` it does not wait; with `drive_clock` it sets the simulated time to that of each message first.

## Messages

This repository defines no message type. It records and replays every type of the topic codec table of [srf-engine](https://github.com/dooboostore-robotics/srf-engine), including [your own](bag.md#recording-your-own-message-types). The file is described in [File format](bag.md#file-format).
