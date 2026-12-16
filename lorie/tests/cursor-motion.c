// Host regression: cc -std=c11 cursor-motion.c -o cursor-motion && ./cursor-motion
#define _DEFAULT_SOURCE
#include "../src/main/cpp/lorie/cursor-motion.h"
#include <assert.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

struct position {
    uint32_t x, y;
    volatile uint8_t moved;
};

static void publish(struct position *p, uint32_t i) {
    assert(lorieStorePosition(&p->x, &p->y, i, 2 * i));
    lorieMarkCursor(&p->moved);
}

static void take(struct position *p, uint32_t i) {
    assert(lorieClaimCursor(&p->moved));
    assert(__atomic_load_n(&p->x, __ATOMIC_RELAXED) == i);
    assert(__atomic_load_n(&p->y, __ATOMIC_RELAXED) == 2 * i);
    assert(!lorieClaimCursor(&p->moved));
}

int main(void) {
    assert(lorieCursorCanSkip(0, 0, 100, 0));
    assert(!lorieCursorCanSkip(1, 0, 100, 0));  // erase the cursor
    assert(!lorieCursorCanSkip(0, 1, 100, 0));  // show it again
    assert(!lorieCursorCanSkip(0, 0, 200, 0));  // zoom can pan
    assert(!lorieCursorCanSkip(0, 0, 100, 250)); // keyboard can pan

    struct position *p = mmap(NULL, sizeof(*p), PROT_READ | PROT_WRITE,
                              MAP_SHARED | MAP_ANON, -1, 0);
    assert(p != MAP_FAILED);
    assert(!lorieStorePosition(&p->x, &p->y, 0, 0));
    publish(p, 1);
    assert(!lorieStorePosition(&p->x, &p->y, 1, 2));
    take(p, 1);
    lorieMarkCursor(&p->moved); // couldn't get the frame permit, put it back
    take(p, 1);

    int start[2], done[2];
    assert(!pipe(start) && !pipe(done));
    pid_t producer = fork();
    assert(producer >= 0);
    char signal = 1;
    if (!producer) {
        close(start[1]);
        close(done[0]);
        for (int i = 1; i <= 1000; i++) {
            assert(read(start[0], &signal, 1) == 1);
            publish(p, 3 * i);
            publish(p, 3 * i + 1);
            assert(write(done[1], &signal, 1) == 1);
        }
        _exit(0);
    }
    close(start[0]);
    close(done[1]);
    for (int i = 1; i <= 1000; i++) {
        publish(p, 3 * i - 1);
        take(p, 3 * i - 1);  // renderer has sampled the old point
        assert(write(start[1], &signal, 1) == 1);
        assert(read(done[0], &signal, 1) == 1); // two moves while it draws
        assert(lorieCursorPending(&p->moved));
        take(p, 3 * i + 1);  // the last point survives without further damage
    }
    int status;
    assert(waitpid(producer, &status, 0) == producer);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    return 0;
}
