package com.termux.x11.screenshare;

/** Three quick reversals with meaningful travel in the displayed picture. */
final class CursorShake {
    private long lastTravel = -1, firstTurn = -1, previousTurn = -1;
    private float anchorX, anchorY, lastDx, lastDy;

    void reset() { lastTravel = firstTurn = previousTurn = -1; }

    boolean move(float x, float y, float minimumTravel, long now) {
        if (lastTravel < 0 || now - lastTravel > 200) {
            reset();
            lastTravel = now;
            anchorX = x;
            anchorY = y;
            lastDx = lastDy = 0;
            return false;
        }
        float dx = x - anchorX, dy = y - anchorY;
        float length2 = dx * dx + dy * dy;
        if (length2 < minimumTravel * minimumTravel) return false;
        float dot = dx * lastDx + dy * lastDy;
        boolean turn = dot < 0 && 4 * dot * dot >= length2 * (lastDx * lastDx + lastDy * lastDy);
        lastTravel = now;
        anchorX = x;
        anchorY = y;
        lastDx = dx;
        lastDy = dy;
        if (!turn) return false;
        boolean shake = firstTurn >= 0 && now - firstTurn <= 400;
        firstTurn = previousTurn;
        previousTurn = now;
        if (!shake) return false;
        reset();
        return true;
    }
}
