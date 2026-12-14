# xdesx 1.0.1-beta.12

Update both apps for Mac audio passthrough. Older receivers keep the phone audio path. Select receiver audio and open the Mac desktop fullscreen to test passthrough.

- Forward Mac AAC-ELD directly during confirmed fullscreen projection with receiver audio selected. Return to phone audio if the decoder cannot keep up.
- Use Mac sender reports and receiver playback timing to align sound and picture. Pointer interaction takes priority over video scheduling.
- Reduce excess audio buffering after eight quiet seconds and gradually correct queue drift before dropping blocks.
- Report estimated audio lateness, absolute error and the share of rendered frames within 20 ms. Physical screen and speaker latency still need a device test.
