package io.github.n2ray.xdesk.input;

/** Speed of a point over the last 100 ms, from a ring of samples: a VelocityTracker without allocation or Android. */
final class Velocity {
    private static final int SIZE = 16;
    private static final long WINDOW_MS = 100;
    private final long[] t = new long[SIZE];
    private final float[] x = new float[SIZE], y = new float[SIZE];
    private int head, n;
    private float vx, vy;

    void clear() {
        n = 0;
        head = 0;
    }

    void add(long time, float px, float py) {
        head = (head + 1) % SIZE;
        t[head] = time;
        x[head] = px;
        y[head] = py;
        if (n < SIZE) n++;
    }

    /** Pixels per second; afterwards read with x() and y(). Zero when there is too little to go on. */
    void compute() {
        vx = vy = 0;
        if (n < 2) return;
        long now = t[head];
        int oldest = head;
        for (int i = 1; i < n; i++) {
            int k = (head - i + SIZE) % SIZE;
            if (now - t[k] > WINDOW_MS) break;
            oldest = k;
        }
        long dt = now - t[oldest];
        if (dt <= 0) return;
        vx = (x[head] - x[oldest]) * 1000f / dt;
        vy = (y[head] - y[oldest]) * 1000f / dt;
    }

    /** Fit the last 80 ms of motion including lift. Drop a stationary hold and attenuate a short pause. */
    void atRelease(long now, float px, float py) {
        vx = vy = 0;
        if (n < 2 || now < t[head] || now - t[head] >= 65) return;
        long gap = now - t[head];
        // Repeated reports with unchanged coordinates must not hide time spent stationary.
        for (int i = 0; i < n; i++) {
            int k = (head - i + SIZE) % SIZE;
            if (Math.abs(x[k] - px) > .01f || Math.abs(y[k] - py) > .01f) break;
            gap = now - t[k];
        }
        if (gap >= 65) return;
        if (now > t[head]) add(now, px, py);
        double weight = 0, time = 0, xx = 0, yy = 0, tt = 0, tx = 0, ty = 0;
        for (int i = 0; i < n; i++) {
            int k = (head - i + SIZE) % SIZE;
            double dt = t[k] - now;
            if (dt < -80) break;
            double w = 1 + dt / 100;
            weight += w; time += w * dt; tt += w * dt * dt;
            double dx = x[k] - px, dy = y[k] - py;
            xx += w * dx; yy += w * dy; tx += w * dt * dx; ty += w * dt * dy;
        }
        double variance = weight * tt - time * time;
        if (variance <= 0) return;
        double fade = Math.min(1.0, (65 - gap) / 40.0);
        vx = (float) (1000 * fade * (weight * tx - time * xx) / variance);
        vy = (float) (1000 * fade * (weight * ty - time * yy) / variance);
    }

    float x() { return vx; }
    float y() { return vy; }
}
