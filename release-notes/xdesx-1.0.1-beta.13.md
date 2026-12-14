# xdesx 1.0.1-beta.13

Update the phone and receiver together to test the dedicated Mac audio path.

- Restore receiver audio configuration on automatic reconnect.
- Move Mac AAC-ELD to a separate authenticated UDP stream after path confirmation. Repeat the previous unit when it fits, with TCP fallback.
- Adapt audio headroom to bursts and drain the AAC decoder more promptly.
- Adjust video presentation from measured audio lateness while the independent cursor stays responsive.
- Report cursor UI acknowledgement time, UDP audio recovery and the adaptive sync limit. The ±20 ms goal needs verification on the playback device.
