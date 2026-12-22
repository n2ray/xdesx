// Read-only subset of AOSP frameworks/native/libs/gui/aidl/android/gui/ISurfaceComposer.aidl.
// Android 14-17: five declarations precede these two. AIDL method IDs are zero-based.
// Never use this interface with the legacy android.ui.ISurfaceComposer service.
package com.termux.x11;

@Descriptor(value="android.gui.ISurfaceComposer")
interface IPhysicalDisplays {
    long[] getPhysicalDisplayIds() = 5;
    @nullable IBinder getPhysicalDisplayToken(long displayId) = 6;
}
