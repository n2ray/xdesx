// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import java.nio.ByteBuffer;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;

public final class CaptureQueueCheck {
    public static void main(String[] args) throws Exception {
        CaptureQueue<String> q = new CaptureQueue<>();
        ByteBuffer encoder = ByteBuffer.allocateDirect(5);
        encoder.put(new byte[]{1, 2, 3, 4, 5}).position(1).limit(4);
        q.offer(encoder, 1, false, null);
        assert q.format() == null;
        q.offer(encoder, 40_000, true, "avc");
        assert encoder.position() == 1 && encoder.limit() == 4;
        encoder.put(1, (byte) 99);
        q.offer(encoder, 73_333, false, null);
        q.offer(encoder, 73_333, false, null);
        q.close();
        q.offer(encoder, 74_444, true, "hevc");
        CaptureQueue.Frame first = q.take(0);
        assert q.format().equals("avc") && first.key && first.timeUs == 0;
        assert first.data.remaining() == 3 && first.data.get() == 2;
        CaptureQueue.Frame second = q.take(0);
        assert !second.key && second.timeUs == 33_333 && second.data.get() == 99;
        assert q.take(0).timeUs == 33_334 && q.take(0) == null;

        CaptureQueue<String> slowDisk = new CaptureQueue<>();
        int count = 0;
        while (slowDisk.offer(encoder, count, count == 0, "avc")) {
            count++;
            assert count <= 90;
        }
        assert slowDisk.closed() && slowDisk.overflow();
        for (int i = 0; i < count; i++) assert slowDisk.take(0).timeUs == i;
        assert slowDisk.take(0) == null;
        CaptureQueue<String> large = new CaptureQueue<>();
        assert !large.offer(ByteBuffer.allocate(12 * 1024 * 1024 + 1), 0, true, "avc");
        assert large.take(0) == null;

        CaptureQueue<String> lost = new CaptureQueue<>();
        FutureTask<CaptureQueue.Frame> waiting = new FutureTask<>(() -> lost.take(5000));
        new Thread(waiting).start();
        lost.close();
        assert waiting.get(1, TimeUnit.SECONDS) == null;
        CaptureQueue<String> missingKey = new CaptureQueue<>();
        assert missingKey.take(1) == null && missingKey.closed();
        for (boolean closeFirst : new boolean[]{true, false}) {
            CaptureLease<String> lease = new CaptureLease<>("display", 10);
            lease.rendered(10);
            lease.request();
            lease.rendered(11);
            if (closeFirst) lease.closed(true);
            else lease.rendered(10);
            assert !lease.ready();
            if (closeFirst) lease.rendered(10);
            else lease.closed(true);
            assert lease.ready();
            lease.cancel();
            assert !lease.ready();
        }
        CaptureLease<String> aborted = new CaptureLease<>("old", 9);
        aborted.request();
        aborted.closed(false);
        aborted.rendered(9);
        assert !aborted.ready();
        CaptureLease<String> late = new CaptureLease<>("other", 9);
        late.closed(true);
        late.request();
        late.rendered(9);
        assert !late.ready();
        System.out.println("Desktop capture queue and XRender lease OK");
    }
}
