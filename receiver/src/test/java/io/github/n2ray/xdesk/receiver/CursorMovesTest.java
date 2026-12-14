package io.github.n2ray.xdesk.receiver;

import java.util.ArrayList;
import java.util.Arrays;
import org.junit.Test;
import static org.junit.Assert.*;

public class CursorMovesTest {
    @Test public void acknowledgeOnlyThePositionAppliedOnTheUiThread() {
        ArrayList<Integer> events = new ArrayList<>();
        CursorMoves m = new CursorMoves((x, y, shown) -> events.add((int)x));
        Runnable task = m.update(1, 0, true, () -> events.add(11));
        assertNull(m.update(2, 0, true, () -> events.add(22)));
        task.run();
        assertEquals(Arrays.asList(2,22), events);
    }

    @Test public void burstKeepsLastPositionAndHonorsBoundaries() {
        ArrayList<Integer> positions = new ArrayList<>();
        CursorMoves m = new CursorMoves((x, y, shown) -> positions.add(shown ? (int)x : -1));
        Runnable first = m.update(0, 0, true);
        for (int i = 1; i <= 1000; i++) assertNull(m.update(i, 0, true));
        Runnable hide = m.update(0, 0, false);
        Runnable show = m.update(1, 0, true);
        m.barrier();
        Runnable next = m.update(2, 0, true);
        first.run();
        hide.run();
        show.run();
        assertNull(m.update(3, 0, true));
        next.run();
        m.update(4, 0, true).run();
        assertEquals(Arrays.asList(1000, -1, 1, 3, 4), positions);
    }
}
