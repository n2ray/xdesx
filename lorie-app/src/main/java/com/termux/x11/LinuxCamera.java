package com.termux.x11;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.graphics.ImageFormat;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.OutputConfiguration;
import android.hardware.camera2.params.SessionConfiguration;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.hardware.display.DisplayManager;
import android.media.Image;
import android.media.ImageReader;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.FileObserver;
import android.os.Handler;
import android.os.HandlerThread;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import android.util.Range;
import android.util.Size;
import android.view.Display;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileDescriptor;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.util.Collections;

/**
 * The phone's cameras for the Ubuntu session's programs. The guest's xdesk-camera (linux/camera/xdesk-camera.c, which
 * documents the protocol) publishes "Phone back camera" and "Phone front camera" in PipeWire and listens on
 * /tmp/xdesk-camera.sock; this connects there. Only while a Linux program streams a camera does it say "start", and
 * this opens that camera (Camera2, YUV_420_888 at about the size asked for) until "stop", the connection's end or
 * close(). Frames go into a memfd the guest maps, as Android gives them; the guest rotates them upright (the rotation
 * is sent with each frame) and converts them. All camera work is on one thread.
 */
final class LinuxCamera implements AutoCloseable {
    private static final String TAG = "XDesk";
    private static final String SOCK = "xdesk-camera.sock";
    private static final int SLOTS = 3;  // the guest copies a frame out when told; it has two more frames' time
    private final Context context;
    private final File sock;
    private final Runnable ask;
    private final FileObserver observer;
    private final HandlerThread thread = new HandlerThread("xdesk-camera");
    private final Handler handler;
    private final Cam[] cams = { new Cam(0, CameraCharacteristics.LENS_FACING_BACK),
            new Cam(1, CameraCharacteristics.LENS_FACING_FRONT) };
    private LocalSocket socket;
    private boolean asked, retried;
    private volatile boolean closed;

    /** ask: request the permission (XdesxActivity), then call update(). Once per session. */
    LinuxCamera(Context context, File tmp, Runnable ask) {
        this.context = context;
        this.ask = ask;
        sock = new File(tmp, SOCK);
        thread.start();
        handler = new Handler(thread.getLooper());
        // The guest's publisher (re)starts with the session's PipeWire and makes the socket anew
        observer = new FileObserver(tmp, FileObserver.CREATE | FileObserver.MOVED_TO) {
            @Override public void onEvent(int event, String path) {
                if (SOCK.equals(path)) handler.post(LinuxCamera.this::reconnect);
            }
        };
        observer.startWatching();
        handler.post(this::reconnect);
    }

    private void reconnect() {
        retried = false;
        connect();
    }

    /** The permission was answered: open what is wanted. */
    void update() {
        handler.post(() -> {
            for (Cam c : cams) if (c.wantW > 0 && c.device == null) c.open();
        });
    }

    @Override public void close() {
        closed = true;
        observer.stopWatching();
        handler.post(() -> {
            for (Cam c : cams) c.stop();
            if (socket != null) lost(socket);
        });
        // Later: a camera still opening reports onOpened afterwards, which closes it on this thread
        handler.postDelayed(thread::quitSafely, 5000);
    }

    private void connect() {
        if (closed || socket != null) return;
        LocalSocket s = new LocalSocket();
        try {
            s.connect(new LocalSocketAddress(sock.getPath(), LocalSocketAddress.Namespace.FILESYSTEM));
        } catch (IOException e) {
            try { s.close(); } catch (IOException ignored) { }
            // No publisher (yet): its socket's creation calls again. That comes at bind, a moment before it listens
            // (once: a stale socket of a publisher that is gone refuses for good)
            if (!retried && sock.exists()) {
                retried = true;
                handler.postDelayed(this::connect, 500);
            }
            return;
        }
        socket = s;
        Log.i(TAG, "camera publisher connected");
        new Thread(() -> {
            try (BufferedReader in = new BufferedReader(new InputStreamReader(s.getInputStream(), StandardCharsets.US_ASCII))) {
                for (String line; (line = in.readLine()) != null; ) {
                    String l = line;
                    handler.post(() -> command(s, l));
                }
            } catch (IOException ignored) { }
            handler.post(() -> lost(s));
        }, "xdesk-camera-read").start();
    }

    private void lost(LocalSocket s) {
        if (socket != s) return;
        socket = null;
        for (Cam c : cams) c.stop();
        try { s.close(); } catch (IOException ignored) { }
        Log.i(TAG, "camera publisher gone");
        reconnect();  // a restarted publisher whose socket came before this
    }

    private void command(LocalSocket s, String line) {
        if (socket != s || closed) return;
        String[] w = line.split(" ");
        try {
            Cam c = cams[Integer.parseInt(w[1])];
            if (w[0].equals("start")) c.start(Integer.parseInt(w[2]), Integer.parseInt(w[3]));
            else if (w[0].equals("stop")) c.stop();
        } catch (RuntimeException e) {
            Log.w(TAG, "camera publisher said " + line, e);
        }
    }

    private void send(String line, FileDescriptor fd) throws IOException {
        if (socket == null) throw new IOException("no publisher");
        if (fd != null) socket.setFileDescriptorsForSend(new FileDescriptor[] { fd });
        try {
            socket.getOutputStream().write(line.getBytes(StandardCharsets.US_ASCII));
        } finally {
            if (fd != null) socket.setFileDescriptorsForSend(null);
        }
    }

    private final class Cam {
        final int index, facing;
        int wantW, wantH;
        int generation;  // callbacks of a camera opened before the last stop() find it changed
        CameraDevice device;
        CameraCaptureSession session;
        ImageReader reader;
        FileChannel shm;
        FileDescriptor shmFd;
        long slot;
        int failures;
        int next, sensor;
        final Runnable retry = this::open;

        Cam(int index, int facing) {
            this.index = index;
            this.facing = facing;
        }

        void start(int w, int h) {
            stop();
            wantW = w;
            wantH = h;
            if (context.checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) open();
            else if (!asked) {
                asked = true;
                ask.run();
            }
        }

        void stop() {
            wantW = wantH = 0;
            release();
        }

        private void release() {
            generation++;
            handler.removeCallbacks(retry);
            if (session != null) session.close();
            if (device != null) {
                device.close();
                Log.i(TAG, "camera " + index + " off");
            }
            if (reader != null) reader.close();
            closeShm();
            session = null;
            device = null;
            reader = null;
        }

        /** The guest keeps its own mapping until the next "buf". FileOutputStream(fd) does not own the memfd. */
        private void closeShm() {
            if (shm != null) try { shm.close(); } catch (IOException ignored) { }
            if (shmFd != null) try { Os.close(shmFd); } catch (ErrnoException ignored) { }
            shm = null;
            shmFd = null;
        }

        /** Failed while still wanted (another app has the camera, Android refused it in the background): again soon. */
        private void failed(String what, Exception e) {
            // Retried for as long as a program streams (the other app may let go); said in full only the first time
            if (failures++ == 0) Log.w(TAG, "camera " + index + ": " + what, e);
            else Log.i(TAG, "camera " + index + ": " + what + " again (" + failures + ")");
            int w = wantW, h = wantH;
            release();
            wantW = w;
            wantH = h;
            if (w > 0) handler.postDelayed(retry, 2000);
        }

        void open() {
            if (wantW == 0 || device != null || closed) return;
            if (context.checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) return;
            CameraManager cm = context.getSystemService(CameraManager.class);
            try {
                String id = null;
                CameraCharacteristics ch = null;
                for (String i : cm.getCameraIdList()) {
                    ch = cm.getCameraCharacteristics(i);
                    Integer f = ch.get(CameraCharacteristics.LENS_FACING);
                    if (f != null && f == facing) {
                        id = i;
                        break;
                    }
                }
                if (id == null) {
                    Log.w(TAG, "camera " + index + ": none faces that way");
                    return;
                }
                Integer so = ch.get(CameraCharacteristics.SENSOR_ORIENTATION);
                sensor = so != null ? so : 0;
                StreamConfigurationMap map = ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
                Size size = pick(map.getOutputSizes(ImageFormat.YUV_420_888), wantW, wantH);
                Range<Integer> fps = pickFps(ch.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES));
                final int gen = generation;
                reader = ImageReader.newInstance(size.getWidth(), size.getHeight(), ImageFormat.YUV_420_888, 3);
                reader.setOnImageAvailableListener(r -> frame(r, gen), handler);
                Log.i(TAG, "camera " + index + " (" + id + ") on at " + size + " for " + wantW + "x" + wantH + ", " + fps + " fps");
                cm.openCamera(id, new CameraDevice.StateCallback() {
                    @Override public void onOpened(CameraDevice d) {
                        if (gen != generation) {
                            d.close();
                            return;
                        }
                        device = d;
                        configure(d, fps, gen);
                    }
                    // Also before onOpened, when device is not yet set
                    @Override public void onDisconnected(CameraDevice d) {
                        d.close();
                        if (gen == generation) failed("disconnected", null);
                    }
                    @Override public void onError(CameraDevice d, int error) {
                        d.close();
                        if (gen == generation) failed("error " + error, null);
                    }
                }, handler);
            } catch (CameraAccessException | RuntimeException e) {  // SecurityException: in the background without the type
                failed("open", e);
            }
        }

        private void configure(CameraDevice d, Range<Integer> fps, int gen) {
            try {
                d.createCaptureSession(new SessionConfiguration(SessionConfiguration.SESSION_REGULAR,
                        Collections.singletonList(new OutputConfiguration(reader.getSurface())), handler::post,
                        new CameraCaptureSession.StateCallback() {
                            @Override public void onConfigured(CameraCaptureSession s) {
                                if (gen != generation) {
                                    s.close();
                                    return;
                                }
                                session = s;
                                try {
                                    CaptureRequest.Builder b = d.createCaptureRequest(CameraDevice.TEMPLATE_RECORD);
                                    b.addTarget(reader.getSurface());
                                    if (fps != null) b.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, fps);
                                    s.setRepeatingRequest(b.build(), null, handler);
                                    failures = 0;
                                } catch (CameraAccessException | RuntimeException e) {
                                    failed("request", e);
                                }
                            }
                            @Override public void onConfigureFailed(CameraCaptureSession s) {
                                if (gen == generation) failed("configure", null);
                            }
                        }));
            } catch (CameraAccessException | RuntimeException e) {
                failed("session", e);
            }
        }

        private void frame(ImageReader r, int gen) {
            Image img = r.acquireLatestImage();
            if (img == null) return;
            try {
                if (gen != generation || socket == null) return;
                Image.Plane[] p = img.getPlanes();
                ByteBuffer y = p[0].getBuffer(), u = p[1].getBuffer(), v = p[2].getBuffer();
                int yl = y.remaining(), ul = u.remaining(), vl = v.remaining();
                // ponytail: U and V of a semi-planar frame overlap and are written each in full (a quarter more than
                // needed); one interleaved write when the copy shows in a profile
                long need = (yl + ul + vl + 4095L) & ~4095L;
                if (shm == null || slot < need) {
                    closeShm();
                    shmFd = Os.memfd_create("xdesk-camera", OsConstants.MFD_CLOEXEC);
                    shm = new FileOutputStream(shmFd).getChannel();
                    Os.ftruncate(shmFd, SLOTS * need);
                    send("buf " + index + " " + SLOTS * need + "\n", shmFd);
                    slot = need;
                }
                long off = (next++ % SLOTS) * slot;
                write(y, off);
                write(u, off + yl);
                write(v, off + yl + ul);
                send("f " + index + " " + off + " " + img.getWidth() + " " + img.getHeight() + " " + rotation() + " "
                        + p[0].getRowStride() + " " + yl + " " + (yl + ul) + " " + p[1].getRowStride() + " "
                        + p[1].getPixelStride() + "\n", null);
            } catch (ErrnoException | IOException | RuntimeException e) {
                Log.w(TAG, "camera " + index + " frame", e);
                closeShm();  // a half-made one is not used again
                if (socket != null) lost(socket);
            } finally {
                img.close();
            }
        }

        private void write(ByteBuffer b, long pos) throws IOException {
            while (b.hasRemaining()) pos += shm.write(b, pos);
        }

        /** Clockwise degrees that turn the sensor's picture upright for the way the phone's screen is turned now. */
        private int rotation() {
            Display d = context.getSystemService(DisplayManager.class).getDisplay(Display.DEFAULT_DISPLAY);
            int screen = d != null ? d.getRotation() * 90 : 0;
            return facing == CameraCharacteristics.LENS_FACING_FRONT ? (sensor + screen) % 360 : (sensor - screen + 360) % 360;
        }
    }

    /** The smallest size covering w x h in the same shape, else the smallest covering it, else the largest; the guest scales. */
    static Size pick(Size[] sizes, int w, int h) {
        Size same = null, cover = null, largest = null;
        for (Size s : sizes) {
            long area = (long) s.getWidth() * s.getHeight();
            if (largest == null || area > (long) largest.getWidth() * largest.getHeight()) largest = s;
            if (s.getWidth() < w || s.getHeight() < h) continue;
            if (cover == null || area < (long) cover.getWidth() * cover.getHeight()) cover = s;
            if ((long) s.getWidth() * h == (long) s.getHeight() * w
                    && (same == null || area < (long) same.getWidth() * same.getHeight())) same = s;
        }
        return same != null ? same : cover != null ? cover : largest;
    }

    /** Up to 30 fps, allowed to drop to 15 in the dark rather than stay dark; null: the template's own. */
    private static Range<Integer> pickFps(Range<Integer>[] ranges) {
        Range<Integer> best = null;
        if (ranges == null) return null;
        for (Range<Integer> r : ranges) {
            if (r.getUpper() != 30 || r.getLower() < 15) continue;
            if (best == null || r.getLower() < best.getLower()) best = r;
        }
        return best;
    }
}
