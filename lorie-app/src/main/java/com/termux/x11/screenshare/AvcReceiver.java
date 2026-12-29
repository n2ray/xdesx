package com.termux.x11.screenshare;

import android.util.Log;
import java.io.*;
import java.net.*;
import java.nio.ByteBuffer;
import java.security.MessageDigest;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.AtomicInteger;
import javax.crypto.*;
import javax.crypto.spec.*;
import static com.termux.x11.screenshare.DirectSession.*;

final class AvcReceiver {
    /** Consume the first size bytes before returning. HEVC reuses the array for the next picture. */
    interface Sink {void frame(byte[] data,int size,long ns,int flags,long dueNs)throws Exception;}
    private SrtpStream stream;
    private final MediaClock clock;
    private MediaClock.Reports reports;
    private int mediaSsrc;
    long relayTime(long firstPacketNs) {
        return clock.relayVideo(mediaSsrc, (int)stamp, firstPacketNs);
    }
    volatile boolean suspended;
    final TreeMap<Long,byte[]> parts=new TreeMap<>();
    long firstNs, stamp=-1;
    int frames, lost, accepted, meta, idrs, firs;
    boolean haveSsrc;
    byte[] sps,pps;
    private byte[] loggedSps;
    private int seenTypes;
    interface Feedback { void request(int mediaSsrc) throws Exception; }
    Feedback feedback;
    private long nextRecovery, nextKeyframeAsk;
    /** xdesx: set when a decoder was (re)attached; cleared by the next IDR. */
    volatile boolean wantKeyframe;
    private volatile long refreshUntil;
    private long nextRelayAsk;
    private volatile boolean relayRefresh;

    // Coalesce downstream tail, pressure and sender recovery requests. The last
    // request survives the cooldown even if a still Mac sends no new packets.
    void requestRelayRefresh() {
        relayRefresh = true;
        refreshUntil = System.nanoTime() + 1_000_000_000L;
    }

    // A downstream handoff needs a fresh IDR, but the current Mac stream is intact.
    void requestRefresh() { relayRefresh = false; refreshUntil = System.nanoTime() + 500_000_000L; }

    // The Mac may have stopped sending pictures. Service downstream requests on
    // the media reader even when no new RTP arrives to trigger deliver().
    synchronized void refreshIfIdle(long now) throws Exception {
        if (!suspended && haveSsrc && frames > 0 && now < refreshUntil) askKeyframe(now);
    }
    /** HEVC: its access units are assembled here instead (ScreenShareSession sets it before the first packet). */
    volatile HevcPicture hevc;
    /** The last packet's index, to see a packet missing between pictures too (-1: none yet). */
    private long lastIndex = -1;
    private volatile AtomicInteger queueDrops;
    volatile int gaps, reordered, decoderDrops;
    private volatile int epoch, wirePackets, verifiedPackets;
    private volatile boolean keySeen;
    /** Since the media configuration: octets of RTP, when the first arrived, and what SRTP refused. For DETACH. */
    private volatile long bytes, firstPacketNs, sentAtNs;
    private volatile int rejected;
    private volatile int epochFrames;

    /** Pictures delivered since the media configuration. */
    int epoch() { return epoch; }
    int epochFrames() { return epochFrames; }
    private static final AtomicInteger generations=new AtomicInteger();
    private volatile int generation=generations.incrementAndGet();
    int generation() { return generation; }

    String progress() {
        return "epoch="+epoch+" rtp="+wirePackets+" verified="+verifiedPackets+" keyframe="+keySeen;
    }

    /**
     * What this stream got since the last media configuration, for the DETACH line: the packets received, how many
     * of them authenticated, how many it refused, how much they were, when the first one came (ms after the
     * configuration went out) and how many pictures came out of them.
     */
    String received() {
        AtomicInteger drops = queueDrops;
        return "rtp=" + wirePackets + " ok=" + verifiedPackets + " rejected=" + rejected + " bytes=" + bytes
                + " first=" + (firstPacketNs == 0 ? "-" : (firstPacketNs - sentAtNs) / 1000000 + "ms")
                + " frames=" + epochFrames + " keyframe=" + keySeen
                + " | connection gaps=" + gaps + " reordered=" + reordered
                + " queue_drops=" + (drops == null ? 0 : drops.get()) + " decoder_drops=" + decoderDrops;
    }

    /**
     * Why no picture came out of those numbers, as far as they can tell: nothing arrived (the Mac's negotiator builds
     * its encoder from the offer we sent, so a session it accepts and never feeds is an offer problem), everything
     * arrived and nothing authenticated (the key, or packets of another stream), or RTP that never assembled.
     */
    String noPicture() {
        if (wirePackets == 0) return "no video RTP arrived for this offer";
        if (verifiedPackets == 0) return rejected > 0
                ? "every RTP packet failed SRTP authentication"
                : "RTP arrived, none of it this stream's (another SSRC)";
        return "RTP authenticated but no access unit was complete (missing packets or parameter sets)";
    }

    private void keyframeReceived() {
        refreshUntil = 0;
        if (keySeen) return;
        keySeen=true;
        Log.i("XdesxScreenShare","STREAM first keyframe "+progress());
    }
    private static final long REORDER_NS = 12_000_000L;
    private static final int MAX_PENDING = 96;
    private final TreeMap<Long, Pending> pending = new TreeMap<>();
    private long gapSince;
    private static final class Pending {
        final byte[] packet;
        final long ns;
        final SrtpStream.Payload payload;
        final Sink sink;

        Pending(byte[] packet, long ns, SrtpStream.Payload payload, Sink sink) {
            this.packet=packet;
            this.ns=ns;
            this.payload=payload;
            this.sink=sink;
        }
    }

    private synchronized void drainPending(long now) throws Exception {
        boolean oldestDelivered = false;
        while (!pending.isEmpty()) {
            long next = pending.firstKey();
            if (next > lastIndex + 1 && pending.size() < MAX_PENDING) {
                // A later hole must not inherit the previous one's deadline. Recheck
                // only at a hole, not for each packet in a newly contiguous run.
                if (oldestDelivered) {
                    gapSince = Long.MAX_VALUE;
                    for (Pending p : pending.values()) gapSince = Math.min(gapSince, p.ns);
                    oldestDelivered = false;
                }
                if (now - gapSince < REORDER_NS) break;
            }
            Pending ready = pending.pollFirstEntry().getValue();
            if (ready.ns == gapSince) oldestDelivered = true;
            deliver(ready.packet, ready.ns, ready.payload, ready.sink);
        }
        if (pending.isEmpty()) gapSince = 0;
    }
    AvcReceiver(byte[] seed, MediaClock clock)throws Exception{
        this.clock = clock;
        reports = new MediaClock.Reports(seed);
        stream = new SrtpStream(seed);
        sentAtNs = System.nanoTime();
    }
    synchronized void restart(byte[] key,KeyframeFeedback next, boolean useHevc)throws Exception {
        generation=generations.incrementAndGet();
        if (clock.lowDelay) clock.video.clear();
        epoch++; wirePackets=0; verifiedPackets=0; keySeen=false;
        bytes=0; firstPacketNs=0; rejected=0; epochFrames=0; sentAtNs=System.nanoTime();
        Log.i("XdesxScreenShare","STREAM start epoch="+epoch);
        pending.clear();gapSince=0;
        stream=new SrtpStream(key); reports=new MediaClock.Reports(key);
        feedback=next;parts.clear();stamp=-1;lastIndex=-1;haveSsrc=false;
        nextRelayAsk = 0; relayRefresh = false;
        nextRecovery=nextKeyframeAsk=0;sps=pps=null;seenTypes=0;wantKeyframe=true;
        refreshUntil = 0;
        hevc = useHevc ? new HevcPicture() : null;
    }
    synchronized void hide() {
        generation=generations.incrementAndGet();
        suspended = true;
        pending.clear();gapSince=0;
        parts.clear();
        stamp = -1;
        lastIndex = -1;
    }

    synchronized void packet(byte[] p,int n,long ns,Sink sink)throws Exception{
        // Track authenticated sequence rollovers while hidden so a long detach can resume.
        if (n >= 2 && (p[1] & 255) == 200) {
            reports.accept(p, n, clock.video);
            return;
        }
        if (n < 22 || (p[0]&0xc0)!=0x80) return;
        if (++wirePackets==1) Log.i("XdesxScreenShare","STREAM first candidate RTP epoch="+epoch);
        bytes += n;
        if (firstPacketNs == 0) firstPacketNs = ns;
        SrtpStream.Payload payload = stream.open(p, n);
        rejected = stream.rejected;
        if (payload == null) return;
        if (++verifiedPackets==1) Log.i("XdesxScreenShare","STREAM first authenticated RTP epoch="+epoch);
        if (suspended) return;
        long index = payload.index;
        if (index <= lastIndex) return;
        if (lastIndex >= 0 && index != lastIndex + 1) {
            if (pending.isEmpty()) gapSince = ns;
            pending.putIfAbsent(index, new Pending(p, ns, payload, sink));
        } else {
            if (!pending.isEmpty()) reordered++;
            deliver(p, ns, payload, sink);
        }
        drainPending(ns);
    }

    private void deliver(byte[] p,long ns,SrtpStream.Payload payload,Sink sink)throws Exception {
        long index = payload.index;
        byte[] pay = payload.data;
        // xdesx: a packet missing (over Tailscale or a busy Wi-Fi UDP loses some) breaks every picture after it until
        // the next IDR, and the Mac sends one rarely for a still screen: the picture smeared for a long time. A gap
        // asks for one, and nothing is shown until it comes (ScreenShareSession skips non-IDR pictures meanwhile).
        // An older packet (reordered) is no gap
        if (lastIndex >= 0 && index > lastIndex + 1) {
            gaps++;
            if (!wantKeyframe) Log.i("XdesxScreenShare", "packets missing (" + (index - lastIndex - 1) + "): keyframe asked");
            wantKeyframe = true;
        }
        if (index > lastIndex) lastIndex = index;
        ByteBuffer h = ByteBuffer.wrap(p);
        mediaSsrc = h.getInt(8);
        if (pay.length == 0) return;
        int nal = pay[0] & 31;
        if (hevc == null && (seenTypes & (1 << nal)) == 0) {
            seenTypes |= 1 << nal;
            Log.i("XdesxScreenShare", "RTP payload type=" + (p[1]&127) + " first NAL type=" + nal
                    + " size=" + pay.length + " FU type=" + (nal==28 && pay.length>1 ? pay[1]&31 : -1));
        }
        if (hevc == null && accepted < 5 && nal == 28 && pay.length > 1) Log.i("XdesxScreenShare", "FU flags=" + (pay[1]&255)
                + " marker=" + (p[1] < 0) + " seq=" + (index&65535));
        if (frames == 0 && feedback != null) {
            if (nextRecovery == 0) nextRecovery = ns + 1000000000L;
            if (ns >= nextRecovery) {
                feedback.request(h.getInt(8));
                firs++;
                Log.i("XdesxScreenShare", "FIR sent (no picture yet)");
                nextRecovery = ns + 1000000000L;
            }
        } else if (wantKeyframe || refreshUntil != 0) {
            long now = System.nanoTime();
            if (wantKeyframe || now < refreshUntil) askKeyframe(now);
        }
        accepted++;
        haveSsrc = true;
        long ts=Integer.toUnsignedLong(h.getInt(4));
        if(stamp!=ts&&!parts.isEmpty())flush(sink);
        if(parts.isEmpty())firstNs=ns;
        stamp=ts;parts.put(index,pay);
        // The marker ends the access unit, unless a fragment is still open (H.264 FU-A 28, HEVC FU 49 without its E bit)
        boolean complete = hevc != null ? ((pay[0] >> 1) & 63) != 49 || (pay.length >= 3 && (pay[2] & 64) != 0)
                : nal != 28 || (pay.length >= 2 && (pay[1] & 64) != 0);
        if ((p[1] & 128) != 0 && complete) flush(sink);
    }

    // Called inline by the video sink. A missing decoder input breaks the reference chain
    // just like packet loss. A still desktop may send no more packets to trigger a request.
    void decoderDropped() {
        generation=generations.incrementAndGet();
        decoderDrops++;
        wantKeyframe=true;
        try {
            askKeyframe(System.nanoTime());
        } catch (Exception e) {
            Log.w("XdesxScreenShare","keyframe request after decoder drop",e);
        }
    }

    private void askKeyframe(long ns) throws Exception {
        if (feedback==null || ns<nextKeyframeAsk) return;
        // A missing upstream reference still uses the short loss-recovery interval.
        if (relayRefresh && !wantKeyframe && ns < nextRelayAsk) return;
        nextRelayAsk = ns + 700_000_000L;
        // Consume before the send. A concurrent request during I/O must remain armed.
        relayRefresh = false;
        refreshUntil = 0;
        feedback.request(mediaSsrc);
        firs++;
        nextKeyframeAsk = ns + 250_000_000L;
        Log.i("XdesxScreenShare","FIR sent (picture shown again or reference lost)");
    }

    void parameters(byte[] p){
        if(p.length<90)return;
        ByteBuffer b=ByteBuffer.wrap(p);
        int end=b.getInt(4)+4;
        if(end>p.length||end<90)return;
        for(int at=90;at+8<=end;){
            int size=b.getInt(at);
            if(size<8||size>end-at)return;
            if(b.getInt(at+4)==0x61766343 && size>=15){
                b.position(at+13);b.limit(at+size);
                for(int type:new int[]{7,8}){
                    if(!b.hasRemaining())return;
                    int count=b.get()&(type==7?31:255);
                    while(count-->0){
                        if(b.remaining()<2)return;
                        int len=word(b);if(len<1||len>b.remaining())return;
                        byte[] unit=new byte[len];b.get(unit);
                        if((unit[0]&31)==type){if(type==7)sps=unit;else pps=unit;}
                    }
                }
                return;
            }
            at+=size;
        }
    }
    void flush(Sink sink)throws Exception{
        if(parts.lastKey()-parts.firstKey()+1!=parts.size()){lost++;parts.clear();wantKeyframe=true;return;}
        if (hevc != null) {
            HevcPicture h = hevc;
            boolean complete = h.assemble(parts.values());
            parts.clear();
            if (!complete) { lost++; wantKeyframe = true; return; }
            if (h.key) { keyframeReceived(); idrs++; wantKeyframe = false; }
            if (h.slice && !wantKeyframe) {
                sink.frame(h.bytes(), h.size(), firstNs, h.key ? 1 : 0,
                        clock.presentAt(mediaSsrc, (int) stamp, System.nanoTime()));
                frames++;
                epochFrames++;
            }
            return;
        }
        List<byte[]> units=new ArrayList<>();
        boolean complete=avcUnits(units);
        parts.clear();
        if (!complete) { lost++; wantKeyframe=true; return; }
        ByteArrayOutputStream pic=new ByteArrayOutputStream();
        boolean idr=false;
        for(byte[] u:units){
            int t=u[0]&31;
            if(t==7){sps=u;continue;}if(t==8){pps=u;continue;}
            if(t==5)idr=true;
            pic.write(b(0,0,0,1));pic.write(u);
        }
        if (idr) {
            if (sps==null || pps==null) { wantKeyframe=true; return; }
            keyframeReceived();
            idrs++;
            wantKeyframe=false;
        }
        if(pic.size()>0 && !wantKeyframe && sps!=null && pps!=null && (frames>0||idr)){
            byte[] data=pic.toByteArray();
            if (idr && Log.isLoggable("XdesxFrame",Log.DEBUG) && !Arrays.equals(sps,loggedSps)) {
                loggedSps=sps.clone();
                if(sps.length<=512) Log.d("XdesxFrame","avcSps="+android.util.Base64.encodeToString(sps,android.util.Base64.NO_WRAP));
            }
            if(idr)data=cat(b(0,0,0,1),sps,b(0,0,0,1),pps,data);
            sink.frame(data,data.length,firstNs,idr?1:0,clock.presentAt(mediaSsrc,(int)stamp,System.nanoTime()));frames++;epochFrames++;
        }
    }

    // A timestamp boundary can cut a picture short without a hole in the sequence numbers.
    // Validate the entire access unit before treating any slice as a recovery point.
    private boolean avcUnits(List<byte[]> units) throws IOException {
        ByteArrayOutputStream fu=null;
        int fuType=0;
        for (byte[] p:parts.values()) {
            if (p.length==0) return false;
            int t=p[0]&31;
            if ((p[0]&128)!=0 && p.length>=12 && ByteBuffer.wrap(p).getInt(8)==0x61766331) {
                meta++;
                parameters(p);
                continue;
            }
            if (fu!=null && t!=28) return false;
            if (t==24) {
                ByteBuffer v=ByteBuffer.wrap(p);
                v.get();
                if (!v.hasRemaining()) return false;
                while (v.hasRemaining()) {
                    if (v.remaining()<2) return false;
                    int n=word(v);
                    if (n==0 || n>v.remaining()) return false;
                    units.add(bytes(v,n));
                }
            } else if (t==28) {
                if (p.length<3) return false;
                int type=p[1]&31;
                if ((p[1]&128)!=0) {
                    if (fu!=null) return false;
                    fu=new ByteArrayOutputStream();
                    fuType=type;
                    fu.write((p[0]&224)|type);
                }
                if (fu==null || type!=fuType) return false;
                fu.write(p,2,p.length-2);
                if ((p[1]&64)!=0) {
                    units.add(fu.toByteArray());
                    fu=null;
                }
            } else if (t>0 && t<24) units.add(p);
        }
        return fu==null;
    }

    static final class Incoming {
        final byte[] data; final long time;
        Incoming(byte[] data,long time){this.data=data;this.time=time;}
    }
    static final class Reader implements AutoCloseable {
        final ArrayBlockingQueue<Incoming> packets=new ArrayBlockingQueue<>(4096);
        final MacMediaPort port;
        volatile boolean closed;
        final AtomicInteger overflows = new AtomicInteger();
        Reader(MacMediaPort port){
            this.port=port;
            port.receiver=(buffer,length,time)->{
                if(length>=22 && !packets.offer(new Incoming(Arrays.copyOf(buffer,length),time)))overflows.incrementAndGet();
            };
        }
        public void close(){closed=true;port.receiver=null;}
    }
    void run(Reader reader,int seconds,Sink sink)throws Exception{
        queueDrops=reader.overflows;
        long end=System.nanoTime()+15_000_000_000L;
        boolean started=false;
        while(!reader.closed && reader.port.available() && (suspended || System.nanoTime()<end)){
            if (suspended) end = Long.MAX_VALUE;
            long waitNs;
            synchronized(this) {
                waitNs=pending.isEmpty()?150_000_000L:Math.max(0,REORDER_NS-(System.nanoTime()-gapSince));
            }
            Incoming p=reader.packets.poll(waitNs,TimeUnit.NANOSECONDS);
            if (p == null) {
                drainPending(System.nanoTime());
                if (refreshUntil != 0) refreshIfIdle(System.nanoTime());
                continue;
            }
            packet(p.data,p.data.length,p.time,sink);
            if(!started&&haveSsrc){end=seconds>0?p.time+seconds*1_000_000_000L:Long.MAX_VALUE;started=true;}
        }
        if(!parts.isEmpty())flush(sink);
        Log.i("XdesxScreenShare","DIRECT access_units="+frames+" accepted="+accepted+" incomplete="+lost+" unauthenticated="+stream.rejected
                +" decoder_drops="+decoderDrops+" queue_drops="+reader.overflows+" descriptions="+meta+" sps="+(sps!=null)+" pps="+(pps!=null)+" idrs="+idrs+" firs="+firs+" gaps="+gaps+" reordered="+reordered);
        if(frames==0)throw new IOException("no decodable " + (hevc==null?"H.264":"HEVC") + " frames: " + noPicture());
    }
}
