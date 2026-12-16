# xdesx 1.0.2-beta.3

Save your Ubuntu work before installing xdesx.apk over beta.2. The update restarts the desktop and keeps the existing Ubuntu installation. The Android receiver protocol is unchanged.

- Draw the latest mouse movement even when it arrives during rendering. Avoid repainting a static desktop for hidden pointer motion when the viewport stays fixed.
- Load visible launcher icons first and reuse scaled icons. Update task titles and icons without rebuilding unrelated buttons.
- Keep the panel responsive while reading phone notifications. Reuse text insertion coordinates during window moves and skip unchanged wallpaper, layout and status updates.
- Reduce synchronous X11 queries during composition. On supported drivers, wake the desktop on GPU completion while keeping the existing readiness checks and a timer fallback.
- Adapt the wireless video sender to 90 and 120 Hz displays.
- Return cancellation when Escape closes Ubuntu’s file chooser. Existing installations pick up the GTK fix once the signed package is available in their APT index.

Please check launcher search, grouped windows, input methods, fullscreen video, hardware decoding and background recovery. This build retains the beta.2 Burrow runtime and the existing browser sandbox configuration.
