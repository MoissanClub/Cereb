# Cereb documentation

| | |
|---|---|
| [quickstart/](quickstart/) | Short step-by-step pages, one per goal: wireless + lerobot, leader → follower, USB servo adapter, the Hub as the PC's WiFi, SO-101 teach and replay, the LEAP Hand crawl, updating, a diagnostics report |
| [guides/](guides/) | How to do things: getting started, configuring, each mode, CAN, OTA, troubleshooting |
| [architecture.md](architecture.md) | How Cereb works: roles and modes, data paths, firmware structure |
| [protocol.md](protocol.md) | Radio packets and the Hub's USB framing (source of truth: `firmware/include/config.h`) |
| [boards.md](boards.md) | Supported boards and their pins; the v1 prototype's TTL circuit |
| [../hardware/](../hardware/README.md) | Carrier board designs (KiCad), carrier v2's circuit |
| [wireless-can.md](wireless-can.md) | Wireless CAN: design and measurements |
| [broadcast-streams.md](broadcast-streams.md) | Which radio traffic is broadcast vs unicast, and why |
| [roadmap.md](roadmap.md) | Planned work, and the record of the RS-485 and CAN work |
| [history/](history/) | The original specification, bring-up notes, measurements, past analyses |
| [../CHANGELOG.md](../CHANGELOG.md) | What changed in each firmware version |

## History

| | |
|---|---|
| [original-spec.md](history/original-spec.md) | The spec Cereb was built from; its section numbers are the ones code comments cite |
| [bring-up-notes.md](history/bring-up-notes.md) | How each part was brought up, root causes of past bugs |
| [measurements.md](history/measurements.md) | Latency, delivery, congestion and throughput results |
| [latency-improvement.md](history/latency-improvement.md) | The crowded-room latency analysis (2026-10) behind broadcast streams |

Code comments cite the original spec's § numbers: [architecture.md](architecture.md) keeps them,
except §2 and §6.7 ([boards.md](boards.md)) and §4 ([protocol.md](protocol.md)).
