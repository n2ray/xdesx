package com.termux.x11;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.graphics.ImageFormat;
import android.graphics.SurfaceTexture;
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
import android.os.Handler;
import android.os.HandlerThread;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import android.util.Range;
import android.util.Size;
import android.view.Display;
import android.view.Surface;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileDescriptor;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;

/**
 * The phone's cameras as V4L2 devices for the Ubuntu session's programs: /dev/video0, /dev/video1 and up. Burrow
 * presents the nodes (its src/video.c answers open() and hands the V4L2 calls to the session's camera service), and
 * the service (linux/camera/xdesk-camera.c, which documents the protocol) needs a phone: /tmp/xdesk-camera.sock,
 * which this connects to. Only while a Linux program streams a camera does it say "start", and this opens that
 * camera at about the size asked for until "stop", the connection's end or close().
 *
 * Which cameras, and their names, come from this phone at run time (CameraManager, and the availability callback for
 * one plugged in later): one node per camera, in the order the phone lists them, named by their facing - a phone with
 * one camera, three, or a USB one on a hub works alike, and one with none shows the guest no /dev/video*. What each
 * camera can do comes from its own StreamConfigurationMap. /sys/class/video4linux, which is where a program that
 * enumerates by udev or by sysfs looks, is written here too: the session binds this directory there.
 *
 * Frames go into a memfd the guest maps. When the guest names its format (a fourth word in "start"), the camera
 * writes to the GPU and CameraGl makes each frame exactly as the guest's buffer wants it ("p" lines): the camera HAL
 * then does no CPU conversion. Otherwise, or once GL failed, ImageReader's YUV_420_888 planes go as Android gives
 * them ("f" lines) and the service rotates and converts them. Camera work is on one thread.
 */
final class LinuxCamera implements AutoCloseable {
    private static final String TAG = "XDesk";
    private static final String SOCK = "xdesk-camera.sock";
    private static final int SLOTS = 3;  // the guest copies a frame out when told; it has two more frames' time
    private static final int MAX_SIZES = 16;
    /** What the guest is offered: the camera's own sizes up to 1080p, which is all a webcam conversation uses. */
    private static final int MAX_WIDTH = 1920, MAX_HEIGHT = 1080;
    private final Context context;
    /**
     * How the phone is held, from the accelerometer (0/90/180/270, -1 unknown). The picture follows the hand, not the
     * screen: xdesx keeps its own orientation (a landscape desktop on a phone held any way, or a phone lying flat
     * next to an external screen), and the camera should still be upright for the person in front of it.
     */
    private volatile int held = -1;
    private final android.view.OrientationEventListener orientation;
    private final File sock;
    private final VideoTree tree;
    private final Runnable ask;
    private final HandlerThread thread = new HandlerThread("xdesk-camera");
    private final Handler handler;
    /** The cameras this phone has now, node i = /dev/video i, in the order CameraManager lists them. */
    private final List<Cam> cams = new ArrayList<>();
    private final CameraManager.AvailabilityCallback availability = new CameraManager.AvailabilityCallback() {
        @Override public void onCameraAvailable(String id) { enumerate(); }
        @Override public void onCameraUnavailable(String id) { enumerate(); }
    };
    private LocalSocket socket;
    private boolean asked;
    private boolean noGpu;  // GL failed once in this session: the service converts from then on
    private volatile boolean closed;

    /** ask: request the permission (XdesxActivity), then call update(). Once per session. */
    LinuxCamera(Context context, File tmp, Runnable ask) {
        this.context = context;
        this.ask = ask;
        sock = new File(tmp, SOCK);
        tree = new VideoTree(tmp);
        thread.start();
        orientation = new android.view.OrientationEventListener(context) {
            @Override public void onOrientationChanged(int deg) {
                if (deg == ORIENTATION_UNKNOWN) return; // lying flat: keep the last
                int q = ((deg + 45) / 90 % 4) * 90;
                int away = Math.abs(((deg - held) % 360 + 540) % 360 - 180); // degrees from the current quarter
                if (held < 0 || away > 60) held = q; // 15° past the halfway point before it turns
            }
        };
        handler = new Handler(thread.getLooper());
        handler.post(() -> {
            CameraManager cm = context.getSystemService(CameraManager.class);
            if (cm != null) cm.registerAvailabilityCallback(handler::post, availability);
            enumerate();
        });
        // No FileObserver here: LinuxMic watches this directory, and two FileObservers on one path share one inotify
        // watch (the second replaced the first's mask and took its events: the microphone never turned on). Until
        // the publisher's socket answers, connect() tries again every 2 s.
        handler.post(this::connect);
    }

    /** The permission was answered: open what is wanted. */
    void update() {
        handler.post(() -> {
            for (Cam c : cams) if (c.wantW > 0 && c.device == null) c.open();
        });
    }

    /** The accelerometer only while a camera streams. */
    private void holdWatch(boolean on) {
        if (on && orientation.canDetectOrientation()) orientation.enable(); else orientation.disable();
    }

    @Override public void close() {
        holdWatch(false);
        closed = true;
        handler.post(() -> {
            CameraManager cm = context.getSystemService(CameraManager.class);
            if (cm != null) cm.unregisterAvailabilityCallback(availability);
            for (Cam c : cams) c.stop();
            if (socket != null) lost(socket);
        });
        // Later: a camera still opening reports onOpened afterwards, which closes it on this thread
        handler.postDelayed(thread::quitSafely, 5000);
    }

    /**
     * The cameras this phone has now: one node each, named by their facing, and what each can give. A camera plugged
     * in or out reaches the guest at once - the guest asks the service, which this tells - and /sys with it.
     */
    private void enumerate() {
        if (closed) return;
        CameraManager cm = context.getSystemService(CameraManager.class);
        if (cm == null) return;
        List<Cam> found = new ArrayList<>();
        try {
            for (String id : cm.getCameraIdList()) {
                CameraCharacteristics ch = cm.getCameraCharacteristics(id);
                StreamConfigurationMap map = ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
                if (map == null) continue;
                Size[] sizes = map.getOutputSizes(ImageFormat.YUV_420_888);
                if (sizes == null || sizes.length == 0) continue;
                Integer facing = ch.get(CameraCharacteristics.LENS_FACING);
                Integer sensor = ch.get(CameraCharacteristics.SENSOR_ORIENTATION);
                found.add(new Cam(found.size(), id, facing == null ? -1 : facing, sensor == null ? 0 : sensor,
                        offered(sizes), pickFps(ch.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES))));
            }
        } catch (CameraAccessException | RuntimeException e) {
            Log.w(TAG, "cannot list the cameras", e);
            return;
        }
        // The same cameras as before: nothing to do. This is the common case - Android's availability callback fires
        // for our own open (the camera is in use), and rebuilding here stopped and reopened the camera a program was
        // streaming: it opened in a loop at the HAL, never got a capture session, and no frame ever came.
        boolean same = found.size() == cams.size();
        for (int i = 0; same && i < found.size(); i++) same = found.get(i).id.equals(cams.get(i).id);
        if (same) return;
        // Named by their facing, and numbered when several share one, in the phone's own order
        int[] count = new int[4], seen = new int[4];
        for (Cam c : found) count[c.kind()]++;
        for (Cam c : found) c.name = c.base + (count[c.kind()] > 1 ? " " + (++seen[c.kind()]) : "");
        // What the programs already asked for survives a hot-plug, by name: the node numbers may move
        for (Cam c : found) {
            for (Cam old : cams)
                if (old.name.equals(c.name)) {
                    c.wantW = old.wantW;
                    c.wantH = old.wantH;
                    c.format = old.format;
                }
        }
        for (Cam old : cams) old.stop();
        cams.clear();
        cams.addAll(found);
        List<String> names = new ArrayList<>();
        for (Cam c : cams) names.add(c.name);
        tree.write(names);
        sendInventory();
        for (Cam c : cams) if (c.wantW > 0) c.open();
    }

    /**
     * The sizes to offer: the camera's own, up to 1080p, with 1280x720 first when it has it (the size a browser picks
     * for a conversation, and the default this device answers with), then the largest, each once.
     */
    private static Size[] offered(Size[] sizes) {
        List<Size> list = new ArrayList<>();
        for (Size s : sizes)
            if (s.getWidth() <= MAX_WIDTH && s.getHeight() <= MAX_HEIGHT && !list.contains(s)) list.add(s);
        list.sort(Comparator.comparingLong((Size s) -> (long) s.getWidth() * s.getHeight()).reversed());
        Size preferred = new Size(1280, 720);
        if (list.remove(preferred)) list.add(0, preferred);
        return list.subList(0, Math.min(list.size(), MAX_SIZES)).toArray(new Size[0]);
    }

    /** What the guest can open, and what each node is, with the sizes it can give: the camera service keeps both. */
    private void sendInventory() {
        StringBuilder lines = new StringBuilder("cameras ").append(cams.size()).append('\n');
        for (Cam c : cams) {
            lines.append("cam ").append(c.index);
            for (int i = 0; i < c.sizes.length; i++)
                lines.append(i == 0 ? ' ' : ',').append(c.sizes[i].getWidth()).append('x').append(c.sizes[i].getHeight());
            lines.append(' ').append(c.name).append('\n');
        }
        try {
            send(lines.toString(), null);
        } catch (IOException e) {
            Log.i(TAG, "camera service not connected yet: the inventory goes when it is");
        }
    }

    private void connect() {
        if (closed || socket != null) return;
        LocalSocket s = new LocalSocket();
        try {
            s.connect(new LocalSocketAddress(sock.getPath(), LocalSocketAddress.Namespace.FILESYSTEM));
        } catch (IOException e) {
            try { s.close(); } catch (IOException ignored) { }
            // No publisher (yet), or one restarting: try again
            handler.postDelayed(this::connect, 2000);
            return;
        }
        socket = s;
        Log.i(TAG, "camera service connected: " + cams.size() + " cameras");
        sendInventory();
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
        Log.i(TAG, "camera service gone");
        reconnect();  // a restarted service whose socket came before this
    }

    private void reconnect() {
        if (closed) return;
        handler.postDelayed(this::connect, 2000);
    }

    private void command(LocalSocket s, String line) {
        if (socket != s || closed) return;
        String[] w = line.split(" ");
        try {
            int i = Integer.parseInt(w[1]);
            if (i < 0 || i >= cams.size()) return;
            Cam c = cams.get(i);
            if (w[0].equals("start")) c.start(Integer.parseInt(w[2]), Integer.parseInt(w[3]), w.length > 4 ? w[4] : null);
            else if (w[0].equals("stop")) c.stop();
        } catch (RuntimeException e) {
            Log.w(TAG, "camera service said " + line, e);
        }
    }

    private void send(String line, FileDescriptor fd) throws IOException {
        if (socket == null) throw new IOException("no camera service");
        if (fd != null) socket.setFileDescriptorsForSend(new FileDescriptor[] { fd });
        try {
            socket.getOutputStream().write(line.getBytes(StandardCharsets.US_ASCII));
        } finally {
            if (fd != null) socket.setFileDescriptorsForSend(null);
        }
    }

    private final class Cam {
        final int index, facing, sensor;
        final String id, base;
        String name;  // the base, numbered when several cameras share a facing
        final Size[] sizes;
        final Range<Integer> fps;
        int wantW, wantH;
        String format;  // the guest's ("NV12", "I420", "YUY2"); null: the device names none
        int generation;  // callbacks of a camera opened before the last stop() find it changed
        CameraDevice device;
        CameraCaptureSession session;
        ImageReader reader;
        CameraGl gpu;
        Surface target;  // reader's or gpu's
        FileChannel shm;
        FileDescriptor shmFd;
        long slot;
        int failures;
        int next;
        final Runnable retry = this::open;

        Cam(int index, String id, int facing, int sensor, Size[] sizes, Range<Integer> fps) {
            this.index = index;
            this.id = id;
            this.facing = facing;
            this.sensor = sensor;
            this.sizes = sizes;
            this.fps = fps;
            this.base = facing == CameraCharacteristics.LENS_FACING_BACK ? "Phone back camera"
                    : facing == CameraCharacteristics.LENS_FACING_FRONT ? "Phone front camera"
                    : facing == CameraCharacteristics.LENS_FACING_EXTERNAL ? "USB camera" : "Camera";
            this.name = base;
        }

        /** What the camera faces, as one number: back, front, external, or neither. */
        int kind() {
            return facing == CameraCharacteristics.LENS_FACING_BACK ? 0
                    : facing == CameraCharacteristics.LENS_FACING_FRONT ? 1
                    : facing == CameraCharacteristics.LENS_FACING_EXTERNAL ? 2 : 3;
        }

        void start(int w, int h, String fmt) {
            // The same stream, asked for again (a program reconnecting, the service repeating itself): this camera is
            // already opening or open with it. Closing and reopening it here is what the owner heard as a click.
            if (w == wantW && h == wantH && (device != null || target != null) &&
                    (fmt == null ? format == null : fmt.equals(format)))
                return;
            stop();
            wantW = w;
            wantH = h;
            format = fmt;
            if (context.checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) open();
            else if (!asked) {
                asked = true;
                ask.run();
            }
        }

        void stop() {
            wantW = wantH = 0;
            release();
            boolean any = false;
            for (Cam c : cams) any |= c.wantW > 0;
            if (!any) holdWatch(false);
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
            if (gpu != null) gpu.release();  // closes the memfd's descriptor it was given
            closeShm();
            session = null;
            device = null;
            reader = null;
            gpu = null;
            target = null;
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
            // target: opening already (update() on the permission's answer while openCamera is under way)
            if (wantW == 0 || device != null || target != null || closed) return;
            if (context.checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) return;
            holdWatch(true);
            CameraManager cm = context.getSystemService(CameraManager.class);
            if (cm == null) return;
            try {
                CameraCharacteristics ch = cm.getCameraCharacteristics(id);
                StreamConfigurationMap map = ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
                if (map == null) {
                    failed("no stream configuration", null);
                    return;
                }
                final int gen = generation;
                Size size = null;
                int bytes = noGpu ? 0 : CameraGl.bytes(wantW, wantH, format);
                if (bytes > 0) {
                    size = pick(map.getOutputSizes(SurfaceTexture.class), wantW, wantH);
                    newShm((bytes + 4095L) & ~4095L);
                    FileDescriptor fd = shmFd;
                    shmFd = null;
                    closeShm();  // the channel only: the descriptor is CameraGl's now, it closes it
                    try {
                        gpu = new CameraGl(size, wantW, wantH, format, fd, slot, SLOTS, this::rotation,
                                off -> handler.post(() -> packed(gen, off)),
                                e -> handler.post(() -> {
                                    if (gen != generation) return;
                                    noGpu = true;
                                    failed("GPU conversion (the service converts from now on)", e);
                                }));
                        target = gpu.surface();
                    } catch (Exception e) {  // GL's own failure comes wrapped (ExecutionException), or a timeout
                        noGpu = true;
                        gpu = null;  // frame() makes a memfd for the planes
                        Log.w(TAG, "camera " + index + ": no GPU conversion, the service converts", e);
                    }
                }
                if (gpu == null) {
                    size = pick(map.getOutputSizes(ImageFormat.YUV_420_888), wantW, wantH);
                    reader = ImageReader.newInstance(size.getWidth(), size.getHeight(), ImageFormat.YUV_420_888, 3);
                    reader.setOnImageAvailableListener(r -> frame(r, gen), handler);
                    target = reader.getSurface();
                }
                Log.i(TAG, "camera " + index + " (" + id + ", " + name + ") on at " + size + " for " + wantW + "x" + wantH
                        + " " + (gpu != null ? format + " made on the GPU" : "from YUV_420_888") + ", " + fps + " fps");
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
            } catch (CameraAccessException | ErrnoException | IOException | RuntimeException e) {
                // SecurityException: in the background without the type
                failed("open", e);
            }
        }

        private void configure(CameraDevice d, Range<Integer> fps, int gen) {
            try {
                d.createCaptureSession(new SessionConfiguration(SessionConfiguration.SESSION_REGULAR,
                        Collections.singletonList(new OutputConfiguration(target)), handler::post,
                        new CameraCaptureSession.StateCallback() {
                            @Override public void onConfigured(CameraCaptureSession s) {
                                if (gen != generation) {
                                    s.close();
                                    return;
                                }
                                session = s;
                                try {
                                    // Preview, as Chrome's own Android capture: RECORD turned on the HAL's video
                                    // processing (stabilisation, noise reduction) at 63% CPU for a video call
                                    CaptureRequest.Builder b = d.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
                                    b.addTarget(target);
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
                if (shm == null || slot < need) newShm(need);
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

        /** A ring of SLOTS slots of need bytes each, handed to the guest */
        private void newShm(long need) throws ErrnoException, IOException {
            closeShm();
            shmFd = Os.memfd_create("xdesk-camera", OsConstants.MFD_CLOEXEC);
            shm = new FileOutputStream(shmFd).getChannel();
            Os.ftruncate(shmFd, SLOTS * need);
            send("buf " + index + " " + SLOTS * need + "\n", shmFd);
            slot = need;
        }

        /** CameraGl made a frame at off: the guest copies it as it is */
        private void packed(int gen, long off) {
            if (gen != generation || socket == null) return;
            try {
                send("p " + index + " " + off + " " + wantW + " " + wantH + " " + format + "\n", null);
            } catch (IOException e) {
                Log.w(TAG, "camera " + index + " frame", e);
                lost(socket);
            }
        }

        private void write(ByteBuffer b, long pos) throws IOException {
            while (b.hasRemaining()) pos += shm.write(b, pos);
        }

        /** Clockwise degrees that turn the sensor's picture upright for the way the phone's screen is turned now. */
        private int rotation() {
            int h = held, screen;
            if (h >= 0) screen = (360 - h) % 360; // as Display.getRotation counts it: opposite to the hand's turn
            else {
                Display d = context.getSystemService(DisplayManager.class).getDisplay(Display.DEFAULT_DISPLAY);
                screen = d != null ? d.getRotation() * 90 : 0;
            }
            return facing == CameraCharacteristics.LENS_FACING_FRONT ? (sensor + screen) % 360 : (sensor - screen + 360) % 360;
        }
    }

    /** The smallest size covering w x h in the same shape, else the smallest covering it, else the largest; the service scales. */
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

    /**
     * Up to 30 fps, allowed to drop as far as the camera lets it in the dark, as a webcam does: the phone offered
     * nothing between [25, 30] and its slower ranges, and 1/25 s left a dim room black. Null: the template's own.
     */
    private static Range<Integer> pickFps(Range<Integer>[] ranges) {
        Range<Integer> best = null;
        if (ranges == null) return null;
        for (Range<Integer> r : ranges) {
            if (r.getUpper() != 30) continue;
            if (best == null || r.getLower() < best.getLower()) best = r;
        }
        return best;
    }
}
