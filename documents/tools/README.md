# Tools

Command-line tools that attach from outside to **watch, record and call** a robot without changing a single line of robot code.

| Document | Summary |
|---|---|
| [srf-cli.md](srf-cli.md) | The full `srf` command — `topic list/hz/echo`, `service call`, `discover`, `bag …`, common options |
| [bag.md](bag.md) | `srf bag` in depth — MCAP record, replay, export and report; in-app recording (`srf::bag::Recorder`) and replay (`Player`) |

```mermaid
flowchart LR
  subgraph PC["My PC / laptop"]
    CLI["srf (one command)<br/>topic · service · bag · discover"]
    FILE[("run1.mcap")]
  end
  subgraph ROBOT["Robot (SRF app, --port 9000)"]
    NODES["Nodes<br/>scan · odom · tf · rosout …"]
  end
  CLI <-- "PeerNetwork (TCP)" --> NODES
  CLI -- "bag record" --> FILE
  FILE -- "bag play" --> CLI
  ROBOT -. "UDP announce (discover)" .-> CLI
```

## Related docs

- [Peer networking](../peer-network.md) — how `srf` attaches to a robot (TCP, token, auto-discovery)
- [Engine concepts](../engine/README.md) — topics · services · QoS
- [Viewers (viz)](../viz/README.md) — when you want to see it on screen

## Source location

- `tools/srf/` — the `srf` executable (`main.cpp`, `common.*`, `topic/`, `service/`, `bag/`)
- `tools/srf/bag/` — the record/replay library `srf::bag`
