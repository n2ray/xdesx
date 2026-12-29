package com.termux.x11.screenshare;

import android.content.res.AssetManager;
import android.util.Log;
import java.io.*;
import java.math.BigInteger;
import java.net.*;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.*;

import java.util.*;
import java.util.concurrent.*;
import javax.crypto.*;
import javax.crypto.spec.*;

final class DirectSession implements Closeable {
    final AssetManager assets;
    final InetAddress host;
    final SecureRandom rng=new SecureRandom();
    final Socket control=new Socket();
    private final Socket wake=new Socket();
    private final CountDownLatch stopped=new CountDownLatch(1);
    /** SHA-256 of the Mac's RSA key, once the login has fetched it (MacLan: the same Mac at another address). */
    volatile String serverKey;
    final MacMediaPort video, audio;
    private final AudioReceiver soundReceiver;
    final MediaClock clock = new MediaClock();
    DataInputStream in;
    OutputStream out;
    ControlWriter records;
    private ControlReader incoming;
    java.util.function.Consumer<CursorUpdates.Shape> cursorChanged;
    /** The frame buffer (= the video) in pixels, and the desktop in points: equal at 1x, half for HiDPI. */
    int width,height,pointsW,pointsH;
    /** The codec this connection asks for (ScreenShareSession); configuringMedia: past the login, the media is next. */
    boolean hevc;
    private final int maxDisplayWidth, maxDisplayHeight;
    volatile boolean configuringMedia;
    Cipher pointerCipher;
    KeyframeFeedback feedback;
    private final ScheduledExecutorService probes = Executors.newSingleThreadScheduledExecutor();
    private byte[] pointerEvent(int mask,int x,int y)throws Exception {
        byte[] event=((ByteBuffer)ByteBuffer.allocate(16).position(10)).put((byte)255).put((byte)mask).putShort((short)x).putShort((short)y).array();
        return cat(b(16,0),pointerCipher.doFinal(event));
    }
    void pointer(int mask,int x,int y)throws Exception {
        encrypted(pointerEvent(mask,x,y));
    }
    void wheel(int buttons,int wheel,int x,int y,int points)throws Exception {
        records.sendPairs(pointerEvent(buttons | wheel,x,y), pointerEvent(buttons,x,y), points);
    }
    void key(boolean down,int sym)throws Exception {
        // Apple's server interprets X Alt as Command and X Meta as Option.
        // Convert at the wire boundary, after desktop shortcut translation.
        if (sym == 0xffe9) sym = 0xffe7;
        else if (sym == 0xffea || sym == 0xfe03) sym = 0xffe8;
        byte[] event=ByteBuffer.allocate(16).put((byte)255).put((byte)(down?1:0)).putInt(sym).array();
        encrypted(cat(b(16,0),pointerCipher.doFinal(event)));
    }
    final MacRateTrial rate=new MacRateTrial();

    byte[] displayConfig()throws Exception {
        // One virtual display with one mode. DisplayInfo starts at byte 12 (mprobe.py build_display_config): its
        // largest size at 0x8A/0x8E, the panel's millimetres at 0x82/0x86, the mode count at 0x9A; a mode is the
        // frame buffer's pixels, then the desktop's points (twice: HiDPI), then 60 Hz.
        byte[] d=Arrays.copyOf(asset("display"),12+156+28);
        ByteBuffer buf=ByteBuffer.wrap(d);buf.putShort(2,(short)(d.length-4));
        buf.putShort(12,(short)(d.length-12));buf.putShort(12+154,(short)1);
        buf.putInt(12+138,maxDisplayWidth);buf.putInt(12+142,maxDisplayHeight);
        // The template's 344×194 mm panel in this picture's proportions (same area), so no pixel is taken as oblong
        double area=344.0*194.0, ratio=(double)width/height;
        buf.putFloat(12+0x82,(float)Math.sqrt(area*ratio));buf.putFloat(12+0x86,(float)Math.sqrt(area/ratio));
        buf.position(12+156);buf.putInt(width).putInt(height).putInt(pointsW).putInt(pointsH);
        rate.mode(buf);
        return d;
    }
    DirectSession(android.content.Context context,String h,int w,int sizeY,int dw,int dh,boolean dynamic)throws Exception {
        assets=context.getAssets();width=w;height=sizeY;pointsW=dw;pointsH=dh; host=InetAddress.getByName(h);
        int maxW=w,maxH=sizeY;
        if(dynamic) {
            // These fields describe the panel created at login, not just its first mode.
            // Use the HDMI orientation rather than that of the initial X window.
            android.hardware.display.DisplayManager dm=context.getSystemService(android.hardware.display.DisplayManager.class);
            android.view.Display display=com.termux.x11.TargetDisplay.real(dm);
            android.graphics.Point out=new android.graphics.Point();
            if(display!=null)display.getRealSize(out);
            boolean portrait=out.y>out.x;
            maxW=Math.max(w,portrait?ScreenShareSizing.MAC_SHORT:ScreenShareSizing.MAC_LONG);
            maxH=Math.max(sizeY,portrait?ScreenShareSizing.MAC_LONG:ScreenShareSizing.MAC_SHORT);
        }
        maxDisplayWidth=maxW;maxDisplayHeight=maxH;
        Log.i("XdesxScreenShare","Virtual display limit "+maxW+"x"+maxH+" initial "+w+"x"+sizeY);
        audio=MacMediaPort.open(5900,host);
        try {video=MacMediaPort.open(5901,host);}catch(Exception e){audio.close();throw e;}
        soundReceiver = new AudioReceiver(context, audio, host, clock, () -> {
            Runnable report = audioUnsupported;
            if (report != null) report.run();
        });
    }
    public void close() {
        stopped.countDown();
        probes.shutdownNow();
        try { wake.close(); } catch (IOException ignored) { }
        try { control.close(); } catch (IOException ignored) { }
        audio.close();
        soundReceiver.close();
        video.close();
    }

    private void startupDelay(int millis) throws IOException, InterruptedException {
        if (stopped.await(millis,TimeUnit.MILLISECONDS)) throw new IOException("screen sharing cancelled");
    }

    byte[] asset(String n)throws IOException{try(InputStream s=assets.open("screenshare/"+n)){ByteArrayOutputStream b=new ByteArrayOutputStream();byte[] buf=new byte[1024];int len;while((len=s.read(buf))!=-1)b.write(buf,0,len);return b.toByteArray();}}
    static byte[] cat(byte[]... parts){ByteArrayOutputStream o=new ByteArrayOutputStream();for(byte[] p:parts)o.write(p,0,p.length);return o.toByteArray();}
    static byte[] b(int... v){byte[] a=new byte[v.length];for(int i=0;i<v.length;i++)a[i]=(byte)v[i];return a;}
    static byte[] str(String s){return s.getBytes(StandardCharsets.UTF_8);}
    static byte[] u16(int i){return b(i>>>8,i);}
    static byte[] u32(int i){return ByteBuffer.allocate(4).putInt(i).array();}
    byte[] random(int n){byte[] v=new byte[n];rng.nextBytes(v);return v;}
    static byte[] hash(String type,byte[]... v)throws Exception{return MessageDigest.getInstance(type).digest(cat(v));}
    static byte[] sha(byte[]... v)throws Exception{return hash("SHA-512",v);}
    static byte[] bytes(ByteBuffer buf,int n)throws IOException{
        if(n<0||n>buf.remaining())throw new IOException("truncated protocol value");
        byte[] a=new byte[n];buf.get(a);return a;
    }
    static int word(ByteBuffer buf){return buf.getShort()&65535;}
    static byte[] read(DataInputStream input,int n)throws IOException{
        if(n<0||n>1<<20)throw new IOException("invalid control length");byte[] v=new byte[n];input.readFully(v);return v;
    }
    byte[] packet()throws IOException{return read(in,in.readInt());}
    static BigInteger num(byte[] b){return new BigInteger(1,b);}
    static byte[] pad(BigInteger n){byte[] v=n.toByteArray(),buf=new byte[512];int l=Math.min(512,v.length);System.arraycopy(v,v.length-l,buf,512-l,l);return buf;}
    static Cipher aes(String mode,int op,byte[] key,byte[] iv)throws Exception{
        Cipher c=Cipher.getInstance("AES/"+mode+"/NoPadding");
        c.init(op,new SecretKeySpec(key,"AES"),iv==null?null:new IvParameterSpec(iv));return c;
    }
    void banner(Socket s)throws Exception{
        DataInputStream d=new DataInputStream(s.getInputStream());byte[] version=read(d,12);
        if(!new String(version,StandardCharsets.US_ASCII).startsWith("RFB "))throw new IOException("invalid RFB banner");
        s.getOutputStream().write(str("RFB 003.889\n"));
        byte[] types=read(d,d.readUnsignedByte());for(byte t:types)if(t==33)return;
        throw new IOException("Mac did not offer SRP/RSA1");
    }
    void encrypted(byte[] msg)throws Exception {
        records.send(msg);
    }
    /** M4 single-display session. The first connection wakes the system sharing service. */
    byte[] start(String username, char[] password, java.util.function.IntConsumer stage) throws Exception {
        stage.accept(ScreenShareSession.STAGE_CONNECT);
        InetSocketAddress server = new InetSocketAddress(host, 5900);
        try (Socket waking = wake) {
            waking.connect(server, 5000);
            waking.setSoTimeout(5000);
            banner(waking);
        }
        startupDelay(1400);
        control.connect(server, 5000);
        control.setTcpNoDelay(true);
        control.setSoTimeout(15000);
        in = new DataInputStream(new BufferedInputStream(control.getInputStream()));
        out = control.getOutputStream();
        banner(control);
        stage.accept(ScreenShareSession.STAGE_LOGIN);
        byte[] wrap = new AppleLogin(this).authenticate(username, password);
        Log.i("XdesxScreenShare", "SRP verified, direct TCP "+control.getLocalAddress()+" -> "+server);
        stage.accept(ScreenShareSession.STAGE_MEDIA);
        try {
            beginDesktop();
            enableRecords(wrap);
        } finally {
            Arrays.fill(wrap, (byte)0);
        }
        startMediaProbes();
        // Allow avconferenced to open its UDP endpoints before advertising the streams.
        startupDelay(5000);
        byte[] receiveKey = random(46);
        configuringMedia = true;
        sendMediaConfiguration(receiveKey);
        ByteBuffer update = ByteBuffer.allocate(10);
        update.put((byte)3).position(6);
        update.putShort((short)0xffff).putShort((short)0xffff);
        records.send(update.array());
        control.setSoTimeout(0);
        Thread monitor = new Thread(this::monitorControl, "screen-sharing-control");
        monitor.setDaemon(true);
        monitor.start();
        return receiveKey;
    }

    // These controls run on ScreenShareSession's serial input executor.
    void resizeDisplay(ScreenShareSizing size)throws Exception {
        // The Mac stops sending audio while it replaces the display. Retire
        // the old mixer and its inbox before that gap, not after an underrun.
        if (clock.lowDelay) soundReceiver.suspend();
        width=size.videoW;height=size.videoH;pointsW=size.desktopW;pointsH=size.desktopH;
        records.send(displayConfig());
    }

    void resumeMedia(AvcReceiver receiver)throws Exception {
        byte[] key=random(46);
        try {
            synchronized(receiver) {
                sendMediaConfiguration(key);
                receiver.restart(key,feedback,hevc);
            }
            requestFullUpdate();
        } finally {Arrays.fill(key,(byte)0);}
    }

    private boolean mediaPaused;
    private java.util.concurrent.ScheduledFuture<?> mediaProbe;

    // Run on the serial control executor. Reusing the current display mode stops the
    // Mac media streams. A fresh media offer resumes them on the authenticated socket.
    void setMediaPaused(boolean paused,AvcReceiver receiver) throws Exception {
        if (mediaPaused==paused || receiver==null) return;
        mediaPaused=paused;
        if (paused) {
            mediaProbe.cancel(false);
            receiver.hide();
            soundReceiver.suspend();
            records.send(displayConfig());
        } else {
            startMediaProbes();
            resumeMedia(receiver);
        }
    }

    /** The sound's numbers for the DETACH line (ScreenShareSession): packets, refusals, octets, first packet's time. */
    int underruns() { return soundReceiver.underruns; }

    String audioReceived() {
        return soundReceiver.received();
    }

    void hidePicture(AvcReceiver receiver) {
        // The same-size display reconfiguration stops audio as well as video on M4.
        if (receiver != null) receiver.hide();
    }

    void showPicture(AvcReceiver receiver) throws Exception {
        if (receiver == null) return;
        receiver.suspended = false;
        receiver.wantKeyframe = true;
        if (clock.lowDelay) receiver.requestRefresh();
        requestFullUpdate();
    }

    /** xdesx: a non-incremental framebuffer update request, as start() sends (a fallback when no IDR comes). */
    void requestFullUpdate() throws Exception {
        ByteBuffer update = ByteBuffer.allocate(10);
        update.put((byte)3);
        update.position(6);
        update.putShort((short)0xffff).putShort((short)0xffff);
        records.send(update.array());
    }

    private void beginDesktop() throws Exception {
        out.write(0xc1);
        read(in, 20); // dimensions and pixel format
        read(in, in.readInt()); // desktop name
        out.write(asset("viewer"));
        out.write(displayConfig());
        out.write(asset("encodings"));
    }

    static final class InitialUpdateException extends IOException {
        InitialUpdateException(int type) { super("expected initial framebuffer update, got type " + type); }
    }

    private void enableRecords(byte[] wrap) throws Exception {
        int type = in.readUnsignedByte();
        for (int bells = 0; type == 2 && bells < 8; bells++) type = in.readUnsignedByte();
        if (type != 0) throw new InitialUpdateException(type);
        in.readUnsignedByte(); // RFB padding is unspecified.
        int rectangles = in.readUnsignedShort();
        for (int i = 0; i < rectangles; i++) {
            ByteBuffer r = ByteBuffer.wrap(read(in, 8));
            int kind = in.readInt();
            // What the Mac made of the display asked for (桌面缩放 checks: a mode it refused shows here)
            Log.i("XdesxScreenShare", "initial rect " + kind + " at " + word(r) + "," + word(r) + " size " + word(r) + "x" + word(r));
            if (kind == 1010 || kind == 1011) {
                read(in, in.readUnsignedShort());
                continue;
            }
            if (kind != 1103) throw new IOException("unexpected initial encoding "+kind);
            read(in, 4);
            byte[] material = aes("ECB", Cipher.DECRYPT_MODE, wrap, null).doFinal(read(in, 32));
            incoming = new ControlReader(in, material);
            records = new ControlWriter(out, material);
            pointerCipher = aes("ECB", Cipher.ENCRYPT_MODE, Arrays.copyOf(material,16), null);
            Arrays.fill(material, (byte)0);
            ByteBuffer toggle = ByteBuffer.allocate(8);
            toggle.putShort((short)0x1200).putShort((short)2).putInt(0x00010000);
            out.write(toggle.array());
            byte[] encodings = asset("encodings");
            ByteBuffer advertised = ByteBuffer.allocate(encodings.length + 4);
            advertised.put(encodings).putInt(1104);
            advertised.putShort(2, (short)(advertised.getShort(2) + 1));
            records.send(advertised.array());
            return;
        }
        throw new IOException("server did not advertise a record key");
    }

    private void startMediaProbes() {
        DatagramPacket a = new DatagramPacket(new byte[1], 1, host, 5900);
        DatagramPacket v = new DatagramPacket(new byte[1], 1, host, 5901);
        mediaProbe=probes.scheduleWithFixedDelay(() -> {
            try {
                audio.send(a);
                video.send(v);
            } catch (IOException error) {
                if (!control.isClosed()) close();
            }
        }, 0, 100, TimeUnit.MILLISECONDS);
    }

    // Single-display form of Rootshell TransportSession's MIT media configuration.
    private void sendMediaConfiguration(byte[] receiveKey) throws Exception {
        MediaOffer profile = new MediaOffer(asset("media-profile.json"));
        profile.hevc = hevc;
        // What the Mac is being offered, once per configuration: the acceptance check reads it, and a Mac that
        // encodes something else than this is then visible without a decoder log.
        Log.i("XdesxScreenShare", "OFFER " + profile.summary(width, height));
        byte[] sound = profile.create(false, Integer.toUnsignedLong(rng.nextInt()), width, height);
        int viewerSsrc = rng.nextInt();
        byte[] sendKey = random(46);
        byte[] picture = profile.create(true, Integer.toUnsignedLong(viewerSsrc), width, height);
        feedback = new KeyframeFeedback(sendKey, viewerSsrc, video, host);
        int length = 0xdc + sound.length + picture.length;
        if (length > 65535) throw new IOException("media configuration too large");
        ByteBuffer config = ByteBuffer.allocate(length);
        config.put((byte)0x1c).put((byte)0).putShort((short)(length - 4));
        config.putShort((short)3).putInt(7);
        config.putShort((short)sound.length).putShort((short)picture.length);
        config.position(0x14);
        UUID id = UUID.randomUUID();
        config.putLong(id.getMostSignificantBits()).putLong(id.getLeastSignificantBits());
        byte[] audioReceiveKey = random(46);
        config.put(random(46)).put(audioReceiveKey).put(sound);
        config.put(sendKey).put(receiveKey).put(picture);
        try {
            records.send(config.array());
            soundReceiver.setKey(audioReceiveKey);
        } finally {
            Arrays.fill(audioReceiveKey, (byte) 0);
        }
    }

    volatile java.util.function.Consumer<String> clipboardChanged;
    /** Told once when the Mac's sound cannot be played (AudioReceiver): the user is to hear of it. */
    volatile Runnable audioUnsupported;

    /** The Mac ended the session itself (a clean end of the connection), not the network between. */
    volatile boolean macEnded;

    private void monitorControl() {
        CursorUpdates updates = new CursorUpdates();
        try {
            while (!control.isClosed()) {
                ByteBuffer b = incoming.next();
                if (!b.hasRemaining()) continue;
                java.util.function.Consumer<String> listener = clipboardChanged;
                switch (b.get(0)) {
                    case 0x14:
                        if (listener != null && b.remaining() >= 8 && b.getShort(6) == 2)
                            records.send(b(0x0b,0,0,0,0,0,0,0));
                        break;
                    case 0x1f:
                        String text = MacPasteboard.receive(b, incoming);
                        if (listener != null && text != null) listener.accept(text);
                        break;
                    case 0:
                        updates.read(b, incoming, cursorChanged);
                        break;
                }
            }
        } catch (IOException closed) {
            if (!control.isClosed()) macEnded = closed instanceof EOFException;
            if (!control.isClosed()) Log.i("XdesxScreenShare", "Control reader ended", closed);
        } finally {
            close();
        }
    }
}
