# Bridges (bridges)

The SRF engine **knows nothing** about other middleware. Only when you need to connect to another world do you attach a "bridge" that links that world's libraries. If you don't use a bridge, its dependencies stay out of the build.

| Bridge | In one line | Document |
|---|---|---|
| ROS 2 | SRF topics, services, actions ↔ ROS 2 (rviz2, nav2, `ros2 topic` …) | [ros2.md](ros2.md) |

```mermaid
flowchart LR
  subgraph SRF["SRF app (no ROS)"]
    N["nodes"]
  end
  subgraph B["Bridge (links rclcpp)"]
    R["Ros2Bridge<br/>srf::Extension"]
  end
  subgraph ROS["ROS 2 world"]
    RV["rviz2"]
    NV["nav2"]
    CLI["ros2 topic / service"]
  end
  N <-- "same process (Extension)<br/>or PeerNetwork (TCP)" --> R
  R <-- "DDS" --> RV & NV & CLI
```

## When to use it

- To view an SRF robot with existing ROS 2 tools (rviz2, rosbag2, Foxglove's ROS connection)
- To mix ROS 2 packages (nav2 etc.) with SRF nodes
- To keep the robot lightweight without ROS and connect to ROS 2 only on the PC side (standalone process mode)

If you don't need ROS 2, you don't need a bridge. SRF apps connect to each other directly over the [peer network](../peer-network.md); for display there is [viz](../viz/README.md), and for recording [srf bag](../tools/bag.md).

## Related documents

- [ROS 2 bridge in detail](ros2.md)
- [Engine concepts — Extension, topics, QoS](../engine/README.md)
- [Peer network](../peer-network.md)

## Source locations

- `bridges/ros2/` — `srf::ros2_bridge` library, `srf_ros2_bridge_node`, tests
