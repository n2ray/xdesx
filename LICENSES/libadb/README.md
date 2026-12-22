# Local Android wireless debugging client

The source in lorie-app/src/main/java/io/github/muntashirakon/adb is adapted from
[libadb-android 3.1.1](https://github.com/MuntashirAkon/libadb-android/tree/3.1.1).
The original notices and license texts are included here. The upstream tag archive
has SHA-256 3afbe40b278ddea4480ebb8e7b707404f827d8e41b383e12f4b1b0b82dab1d84.

xdesx keeps the Android 11+ client, discovery, packet framing, streams and pairing.
It removes remote hosts, legacy token signing, generic service dispatch and the shared
TLS context. AdbTls and AdbTlsProbe are xdesx code. All supported Android versions
use Bouncy Castle's lightweight TLS 1.3 client and public exporter. Only the
org.bouncycastle.tls package of bctls is built into the client, alongside
bcprov and bcutil. The JSSE provider is not installed or bundled. See the
[Bouncy Castle license](../BouncyCastle.txt).

Pairing authenticates with the TLS-bound
pairing code. Reconnection requires a TLS upgrade and continuity of the public
key across the two sockets. A peer can present its own key on both connections,
so shell caller verification remains necessary. The handshake never establishes
persistent trust in a newly discovered key. No local keys or certificates are included.

When updating, review upstream pairing, TLS, discovery and packet handling changes.
Keep the existing Android key files compatible and rerun the loopback tests.
