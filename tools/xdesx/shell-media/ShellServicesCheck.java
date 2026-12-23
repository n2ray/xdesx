package com.termux.x11;
import android.os.*;
import android.graphics.Point;
import android.view.IWindowManager;

/** Fresh emulator only. Exercises system services without installing an app or moving a task. */
public final class ShellServicesCheck {
    public static void main(String[] args) throws Exception {
        Looper.prepareMainLooper();
        Class.forName("android.app.ActivityThread").getMethod("systemMain").invoke(null);
        IWindowManager wm = DensityOverride.windowManager();
        Point screen = new Point();
        wm.getBaseDisplaySize(0, screen);
        if (screen.x <= 0 || screen.y <= 0 || wm.getBaseDisplayDensity(0) <= 0
                || wm.getInitialDisplayDensity(0) <= 0) throw new AssertionError("display query");
        System.out.println("PASS physical dimensions and density");
        android.app.IActivityTaskManager tasks = TaskMover.taskManager();
        if (TaskMover.allRoots(tasks).isEmpty() || TaskMover.onDisplay(tasks, 0).isEmpty())
            throw new AssertionError("root tasks");
        if (android.app.ActivityThread.getPackageManager().getActivityInfo(
                new android.content.ComponentName("com.android.settings", "com.android.settings.Settings"),
                0L, 0) == null) throw new AssertionError("activity info");
        System.out.println("PASS root tasks, default display and package lookup");
        XdesxTaskWatch watch = new XdesxTaskWatch(new XdesxWindowRecents());
        watch.add(0, new IXdesxWindowListener.Stub() {
            @Override public void editorRequested(int display, long pressedAt) { throw new AssertionError("unsolicited keyboard"); }
            @Override public void taskEnded(int id) { throw new AssertionError("default display empty"); }
        });
        checkRouting();
        ShellClipboard clips = new ShellClipboard();
        clips.watch(() -> {
            try {
                if (!"sample".equals(clips.text())) return;
                clips.unwatch();
                if (!clips.lend("temporary") || clips.text() != null) throw new AssertionError("sensitive");
                clips.giveBack();
                if (!"sample".equals(clips.text())) throw new AssertionError("restore");
                clips.lend("temporary");
                clips.setText("new");
                clips.giveBack();
                if (!"new".equals(clips.text())) throw new AssertionError("intervening copy");
                System.out.println("PASS clipboard listener, sensitive filtering, restore, intervening copy");
                // Ignore unrelated foreground events until every other assertion has run.
                watch.gameFrontChanged(() -> {
                    watch.clear();
                    System.out.println("PASS task foreground event and unregister");
                    System.exit(0);
                });
                android.content.Intent intent = new android.content.Intent(android.provider.Settings.ACTION_SETTINGS)
                        .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK);
                int result = tasks.startActivityAsUser(null, "com.android.shell", null, intent, null, null,
                        null, 0, 0, null, android.app.ActivityOptions.makeBasic().setLaunchDisplayId(0).toBundle(), 0);
                if (result < 0) throw new AssertionError("settings launch " + result);
            } catch (Exception ex) { throw new AssertionError(ex); }
        });
        clips.setText("sample");
        new Handler(Looper.getMainLooper()).postDelayed(() -> { throw new AssertionError("callback timeout"); },5500);
        Looper.loop();
    }

    private static boolean speakerType(Object device) throws ReflectiveOperationException {
        return (int) device.getClass().getMethod("getType").invoke(device)
                == android.media.AudioDeviceInfo.TYPE_BUILTIN_SPEAKER;
    }

    private static void checkRouting() throws Exception {
        android.media.AudioManager manager = AppDisplay.shellContext().getSystemService(android.media.AudioManager.class);
        android.media.audiopolicy.AudioProductStrategy policy = AudioRouter.mediaStrategy();
        java.lang.reflect.Method get = android.media.AudioManager.class.getMethod("getPreferredDevicesForStrategy",
                android.media.audiopolicy.AudioProductStrategy.class);
        if (!((java.util.List<?>) get.invoke(manager, policy)).isEmpty()) throw new AssertionError("AVD has an override");
        android.media.AudioDeviceInfo speaker = java.util.Arrays.stream(
                manager.getDevices(android.media.AudioManager.GET_DEVICES_OUTPUTS))
                .filter(d -> d.getType() == android.media.AudioDeviceInfo.TYPE_BUILTIN_SPEAKER)
                .findFirst().orElseThrow(AssertionError::new);
        java.util.List<android.media.AudioDeviceAttributes> outputs =
                java.util.Collections.singletonList(new android.media.AudioDeviceAttributes(speaker));
        for (boolean freshProcess : new boolean[]{false, true}) {
            if (AudioRouter.setRole(policy.getId(), outputs) != 0) throw new AssertionError("role selection");
            try {
                // AudioManager tracks service-level overrides. Read the underlying policy for a direct role change.
                java.util.List<android.media.AudioDeviceAttributes> devices = new java.util.ArrayList<>();
                int status = android.media.AudioSystem.getDevicesForRoleAndStrategy(policy.getId(),
                        android.media.AudioSystem.DEVICE_ROLE_PREFERRED, devices);
                if (status != 0 || devices.size() != 1 || !speakerType(devices.get(0)))
                    throw new AssertionError("role read: " + status + " " + devices);
            } finally {
                if (!Integer.valueOf(0).equals(AudioRouter.clearRole(policy.getId(), freshProcess ? null : outputs)))
                    throw new AssertionError("role clear");
            }
            java.util.List<android.media.AudioDeviceAttributes> remaining = new java.util.ArrayList<>();
            android.media.AudioSystem.getDevicesForRoleAndStrategy(policy.getId(),
                    android.media.AudioSystem.DEVICE_ROLE_PREFERRED, remaining);
            if (!remaining.isEmpty()) throw new AssertionError("role restore");
        }
        System.out.println("PASS fallback audio role selection, reset and restart recovery");
        AudioRouter router = new AudioRouter();
        try {
            for (int i = 0; i < 2; i++) {
                String err = router.set(android.media.AudioDeviceInfo.TYPE_BUILTIN_SPEAKER, "");
                if (err != null) throw new AssertionError(err);
                java.util.List<?> selected = (java.util.List<?>) get.invoke(manager, policy);
                if (selected.size() != 1 || (int) selected.get(0).getClass().getMethod("getType").invoke(selected.get(0))
                        != android.media.AudioDeviceInfo.TYPE_BUILTIN_SPEAKER) throw new AssertionError("speaker selection");
            }
        } finally {
            String err = router.clear(false);
            if (err != null) throw new AssertionError(err);
        }
        if (!((java.util.List<?>) get.invoke(manager, policy)).isEmpty()) throw new AssertionError("restore");
        // A service restart loses the router object but not the system preference.
        String err = router.set(android.media.AudioDeviceInfo.TYPE_BUILTIN_SPEAKER, "");
        if (err != null) throw new AssertionError(err);
        try {
            AudioRouter restarted = new AudioRouter();
            if (restarted.clear(false) != null || ((java.util.List<?>) get.invoke(manager, policy)).isEmpty())
                throw new AssertionError("normal clear touched another session");
            if (restarted.clear(true) != null || !((java.util.List<?>) get.invoke(manager, policy)).isEmpty())
                throw new AssertionError("stale preference");
        } finally {
            if (!((java.util.List<?>) get.invoke(manager, policy)).isEmpty()) router.clear(false);
        }
        System.out.println("PASS select twice, restore, recover stale media strategy " + policy.getId());
    }
}
