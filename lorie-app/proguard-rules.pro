-dontobfuscate

# Started by name inside Shizuku's process, nothing in the app calls its constructor.
-keep class com.termux.x11.InjectorService { <init>(...); }
-keep class com.termux.x11.Evdev { native <methods>; }
# The SurfaceControl worker binds by name. Preserve the JNI parameter order in optimized builds.
-keep class com.termux.x11.SurfaceProbe { native <methods>; }
-keep class com.termux.x11.DirectWindow { native <methods>; }
-keep class com.termux.x11.DirectWindow$Frame { void released(int); }

# Started by name through app_process over wireless debugging.
-keep class com.termux.x11.ShellServer { public static void main(java.lang.String[]); }
# libspake2 finds this class and its native methods by name, and reads its fields.
-keep class io.github.muntashirakon.crypto.spake2.** { *; }
# HiddenApiBypass reads the layout of these mirror classes by reflection.
-keep class org.lsposed.hiddenapibypass.** { *; }

# xdesx ships full-desktop Screen Sharing only. Catch accidental reachability from legacy entry points.
-checkdiscard class com.termux.x11.mac.SillTls
-checkdiscard class com.termux.x11.mac.MacDiscovery

# app_process loads this entry point from the installed APK.
-keep class dev.xdesx.mcplab.Research { public static void main(java.lang.String[]); }
-keep class com.termux.x11.AppDisplay {
    static android.content.Context shellContext();
    static int flags(java.lang.String);
}

-keep class dev.xdesx.mcplab.OpenInterface { public static void main(java.lang.String[]); }
