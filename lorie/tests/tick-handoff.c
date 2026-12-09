// Host regression test: cc -std=c11 tick-handoff.c -o tick-handoff && ./tick-handoff
//
// Present's MSC/UST pair is built out of this hand-off, and the pair is one thing: an MSC stamped with a vsync it
// does not count is a clock two clients can disagree about. The callback and the redraw run on different threads;
// this test holds them apart on purpose.
//
//   1. the two-word hand-off the committed code had (publish a stamp, bump a count; the redraw takes the count and
//      then reads the stamp) produces a mismatched pair when the callback lands between the two reads - the bug,
//      made deterministic;
//   2. the hand-off here does not, in the same schedule, nor with a single publish torn in half, nor with a reader
//      chasing a writer that never stops;
//   3. and every tick taken is counted exactly once.
#include "../src/main/cpp/lorie/tick-handoff.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>

// The hand-off as the committed code had it, spelled out: tickUst = vsync; ticksPending++ in the callback, and
// __atomic_exchange_n(&ticksPending, 0) followed by tickUst in the redraw.
typedef struct {
    uint32_t pending;
    uint64_t stamp;
} two_words;

static void two_word_publish(two_words *h, uint64_t ust) {
    h->stamp = ust;
    h->pending++;   // __atomic_add_fetch
}

// One redraw, up to the point where it reads the stamp; the test decides what runs in between.
static unsigned two_word_take_count(two_words *h) {
    unsigned ticks = h->pending;
    h->pending = 0;   // the exchange
    return ticks;
}

static void test_two_word_race(void) {
    two_words h = {0};
    unsigned ticks;
    uint64_t ust;

    two_word_publish(&h, 1000);
    ticks = two_word_take_count(&h);     // one tick pending, counted
    two_word_publish(&h, 2000);          // the callback, before the redraw reads the stamp
    ust = h.stamp;                       // and now it reads the stamp of the *other* tick
    assert(ticks == 1 && ust == 2000);

    // One MSC, stamped with a vsync it does not count; tick 2000's own MSC reports it again.
    two_word_publish(&h, 3000);
    unsigned next = two_word_take_count(&h);
    uint64_t next_ust = h.stamp;
    assert(next == 2 && next_ust == 3000);
    printf("two words: msc += 1 at %llu us (its tick was 1000), then msc += %u at %llu us\n",
           (unsigned long long) ust, next, (unsigned long long) next_ust);
}

static void test_handoff_same_schedule(void) {
    LorieTickHandoff h = {0};
    uint64_t ust;
    unsigned ticks;

    // The callback publishes tick 1000, then tick 2000, before the redraw runs at all: the redraw counts both,
    // at the vsync of the last - one pair, not a count from here and a stamp from there.
    lorieTickPublish(&h, 1000);
    lorieTickPublish(&h, 2000);
    ticks = lorieTickTake(&h, 99999, &ust);
    assert(ticks == 2 && ust == 2000);

    // The callback publishes *during* a redraw: the redraw either sees both ticks or only the first, and in
    // either case the stamp it reports is the last one it counted.
    lorieTickPublish(&h, 3000);
    uint32_t seq = h.seq;
    h.seq = seq + 1;                 // what lorieTickPublish does first...
    h.produced++;                    // ...and then, in the middle, this
    // This is the state a reader must never read through: produced moved, the stamp has not, and the odd
    // sequence number is how it knows to read again.
    assert((__atomic_load_n(&h.seq, __ATOMIC_ACQUIRE) & 1) != 0);
    h.last = 4000;
    __atomic_store_n(&h.seq, seq + 2, __ATOMIC_RELEASE);
    ticks = lorieTickTake(&h, 99999, &ust);
    assert(ticks == 2 && ust == 4000);
    printf("one pair: msc += 2 at %llu us, then msc += %u at %llu us (a publish in between: %u)\n",
           (unsigned long long) 2000ull, ticks, (unsigned long long) ust, h.seq);
}

// A redraw with nothing queued moves the clock on the moment it ran.
static void test_idle(void) {
    LorieTickHandoff h = {0};
    uint64_t ust;
    unsigned ticks = lorieTickTake(&h, 7777, &ust);
    assert(ticks == 1 && ust == 7777);
    lorieTickPublish(&h, 6000);
    ticks = lorieTickTake(&h, 99999, &ust);
    assert(ticks == 1 && ust == 6000);
    printf("idle -> %llu us, then one tick -> %llu us\n", (unsigned long long) 7777ull,
           (unsigned long long) ust);
}

// The two threads, flat out: the callback publishes as fast as it can, the redraw takes as slowly as the
// scheduler lets it. Every pair the redraw produces is checked.
#define ROUNDS 2000000

typedef struct {
    LorieTickHandoff handoff;
} shared;

static void *publisher(void *arg) {
    LorieTickHandoff *h = arg;

    for (uint32_t i = 1; i <= ROUNDS; i++)
        lorieTickPublish(h, 1000000ull + i);
    return NULL;
}

static void test_threads(void) {
    static shared s;
    pthread_t thread;
    uint64_t last_ust = 0;
    unsigned long long counted = 0;
    int takes = 0;

    assert(pthread_create(&thread, NULL, publisher, &s.handoff) == 0);
    for (;;) {
        uint64_t ust;
        unsigned ticks = lorieTickTake(&s.handoff, 42, &ust);

        // A redraw with ticks queued reports the vsync of a tick it counted - never one still pending, and never
        // the same vsync twice: that is the mismatched pair the two-word hand-off made.
        if (ust != 42) {
            assert(ust > last_ust);
            last_ust = ust;
            counted += ticks;
        }
        takes++;
        if (counted == ROUNDS)
            break;
    }
    pthread_join(thread, NULL);
    printf("threads: %d redraws, %llu MSCs for %d ticks\n", takes, counted, ROUNDS);
}

int main(void) {
    test_two_word_race();
    test_handoff_same_schedule();
    test_idle();
    test_threads();
    printf("ok\n");
    return 0;
}
