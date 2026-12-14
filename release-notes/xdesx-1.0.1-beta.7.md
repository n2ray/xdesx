# xdesx 1.0.1-beta.7

Install both Beta 7 apps for the extended negotiation window. Keep using a trusted network because control and audio still use plaintext TCP.

- Mac fullscreen stays on the current TCP picture stream while confirming UDP. A delayed keyframe can trigger another refresh without disabling Moonlight. Repeated network failures still allow compatibility mode.
- The receiver checks pending pictures as well as decode time. It can discard an old queue on a fresh independent frame, with a cooldown and a separate limit for stalled inputs. A quiet Mac desktop can request its final picture without a continuous refresh loop.
- The receiver targets a 20 ms audio track and a 30 ms total budget where hardware permits. A verified idle desktop tolerates a short heartbeat interruption.
- The Moonlight switch on the receiver applies at the next connection. Compare both modes at the same resolution and workload. Actual display rate and input latency depend on the receiver and network.
