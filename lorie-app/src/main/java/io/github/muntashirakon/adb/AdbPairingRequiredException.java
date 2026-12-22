// Adapted from libadb-android 3.1.1 for the xdesx loopback client. See LICENSES/libadb/README.md.
package io.github.muntashirakon.adb;

public class AdbPairingRequiredException extends Exception {
    public AdbPairingRequiredException(String message) {
        super(message);
    }
}
