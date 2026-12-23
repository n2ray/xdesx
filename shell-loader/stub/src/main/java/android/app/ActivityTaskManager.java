package android.app;

/** Compile-only platform result. The framework supplies the actual task info. */
public class ActivityTaskManager {
    public static class RootTaskInfo {
        public int displayId;
        public int requestedVisibleTypes;
    }
}
