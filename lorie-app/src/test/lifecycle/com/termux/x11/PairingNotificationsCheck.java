package com.termux.x11;

import static com.termux.x11.PairingNotifications.Action.*;

public final class PairingNotificationsCheck {
    private static void expect(PairingNotifications.Action actual, PairingNotifications.Action expected) {
        if (actual != expected) throw new AssertionError(actual + " instead of " + expected);
    }

    public static void main(String[] args) {
        checkConcurrentRequests();
        PairingNotifications first = new PairingNotifications();
        expect(first.next(false, false, false), NONE);
        first.showPage(true);
        expect(first.next(false, false, true), REQUEST);
        expect(first.next(false, false, true), NONE);
        first.permissionAnswered();
        expect(first.next(true, true, true), NONE); // Preflight must not launch developer options.
        first.open();
        expect(first.next(true, true, true), START);
        expect(first.next(true, true, true), NONE);

        PairingNotifications denied = new PairingNotifications();
        denied.showPage(true);
        expect(denied.next(false, false, true), REQUEST);
        denied.permissionAnswered();
        expect(denied.next(false, false, true), NONE); // Stay on the form, no unsolicited Settings jump.
        denied.open();
        expect(denied.next(false, false, true), ENABLE_APP); // Still offer a way forward on the first tap.

        PairingNotifications explicit = new PairingNotifications();
        explicit.showPage(false); // Existing key, Shizuku, or already offered.
        expect(explicit.next(false, false, true), NONE);
        explicit.open();
        expect(explicit.next(false, true, true), REQUEST);
        explicit.permissionAnswered(); // Denied or empty result, even if the OEM reports app notifications on.
        expect(explicit.next(false, true, true), ENABLE_APP);
        explicit.visitingSettings(ENABLE_APP);
        expect(explicit.next(true, true, true), NONE);
        explicit.settingsReturned();
        expect(explicit.next(false, true, true), NONE); // No loop when returning without enabling.
        explicit.open();
        expect(explicit.next(false, false, true), ENABLE_APP);
        explicit.visitingSettings(ENABLE_APP);
        explicit.settingsReturned();
        expect(explicit.next(true, true, false), ENABLE_CHANNEL);
        explicit.visitingSettings(ENABLE_CHANNEL);
        explicit.settingsReturned();
        expect(explicit.next(true, true, true), START);
        explicit.settingsReturned();
        expect(explicit.next(true, true, true), NONE);

        PairingNotifications race = new PairingNotifications();
        race.showPage(true);
        expect(race.next(false, false, true), REQUEST);
        race.open();
        expect(race.next(true, true, true), NONE);
        race.permissionAnswered();
        expect(race.next(true, true, true), START);
        race.open();
        expect(race.next(true, false, true), ENABLE_APP);
        race.visitingSettings(ENABLE_APP);
        race.showPage(false); // A later page must not inherit the previous button press.
        race.settingsReturned();
        expect(race.next(true, true, true), NONE);
        race.open();
        expect(race.next(true, true, false), ENABLE_CHANNEL);
        race.visitingSettings(ENABLE_CHANNEL);
        race.settingsReturned();
        expect(race.next(true, true, false), NONE);
    }

    private static void checkConcurrentRequests() {
        StringBuilder shown = new StringBuilder();
        RuntimePermissions queue = new RuntimePermissions((permissions, code) ->
            shown.append(code).append(String.join("+", permissions)).append(" "));
        queue.request(731, "notify");
        queue.request(734, "mic");
        queue.request(735, "camera");
        queue.request(734, "mic");
        queue.request(733, "coarse", "fine");
        queue.answered(735); // Unrelated result cannot release the current dialog.
        if (!queue.busy() || !shown.toString().equals("731notify ")) throw new AssertionError(shown);
        queue.answered(731); // Also runs when the system returned no grant results.
        queue.answered(731);
        if (!shown.toString().equals("731notify 734mic ")) throw new AssertionError(shown);
        queue.answered(734);
        queue.answered(735);
        queue.answered(733);
        if (queue.busy() || !shown.toString().equals("731notify 734mic 735camera 733coarse+fine "))
            throw new AssertionError(shown);

        StringBuilder ran = new StringBuilder();
        queue.request(734, "mic");
        queue.network("wireless", () -> ran.append("denied"), 736, "lan");
        queue.answered(734);
        queue.answered(736);
        queue.networkResult(false);
        if (ran.length() != 0 || queue.busy()) throw new AssertionError("ran after denial");
        queue.network("mac", () -> ran.append("mac"), 736, "lan");
        queue.network("mac", () -> ran.append("duplicate"), 736, "lan");
        queue.network("ssh", () -> ran.append("ssh"), 736, "lan");
        queue.answered(736);
        queue.networkResult(true);
        queue.networkResult(true);
        if (!"macssh".equals(ran.toString()) || !shown.toString().endsWith("734mic 736lan 736lan "))
            throw new AssertionError(shown + " ran " + ran);
    }
}
