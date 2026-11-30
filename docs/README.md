# Cereb documentation

| | |
|---|---|
| [guides/](guides/) | How to do things: getting started, configuring, each mode, CAN, OTA, troubleshooting |
| [architecture.md](architecture.md) | How Cereb works: roles and modes, data paths, firmware structure |
| [protocol.md](protocol.md) | Radio packets and the Hub's USB framing (source of truth: `firmware/include/config.h`) |
| [boards.md](boards.md) | The carrier board's circuit, supported boards, pins |
| [wireless-can.md](wireless-can.md) | Wireless CAN: design and measurements |
| [broadcast-streams.md](broadcast-streams.md) | Which radio traffic is broadcast vs unicast, and why |
| [roadmap.md](roadmap.md) | Planned work, and the record of the RS-485 and CAN work |
| [history/](history/) | The original specification, bring-up notes, measurements, past analyses |

## History

| | |
|---|---|
| [original-spec.md](history/original-spec.md) | The spec Cereb was built from; its section numbers are the ones code comments cite |
| [bring-up-notes.md](history/bring-up-notes.md) | How each part was brought up, root causes of past bugs |
| [measurements.md](history/measurements.md) | Latency, delivery, congestion and throughput results |
| [latency-improvement.md](history/latency-improvement.md) | The crowded-room latency analysis (2026-10) behind broadcast streams |

The spec was once one file, `Cereb_spec.md`; its sections are now in
[architecture.md](architecture.md) (same numbers, current content),
[history/original-spec.md](history/original-spec.md) (as written), [boards.md](boards.md) (§2,
§6.7), [protocol.md](protocol.md) (§4) and the history notes (§3.4.1, §4.1.1, §4.2.x results, §7).
