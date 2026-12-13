# xdesx 1.0.1-beta.1

Test build for wireless Android displays on trusted local networks. Install xdesx.apk on the
phone and xdesx-receiver.apk on the TV box or tablet. Android requires matching app signatures
for an in-place update. Do not remove an existing installation if Android rejects the update.

The phone and receiver automatically negotiate low-latency H.264 over UDP. Audio, controls,
pairing and Mac passthrough keep their TCP paths. Older clients stay on TCP. This build keeps
the existing resolution and encoder targets. Optional XOR repair consumes extra bandwidth.

For an A/B comparison, use the same phone, display mode and network. Check the phone log for
"UDP video ready" and the receiver log for "UDP frames=" after disconnect. Compare text, scrolling,
pointer response, audio and reconnects. Block UDP to confirm that TCP resumes on a key frame.
No end-to-end latency improvement has been measured yet.
