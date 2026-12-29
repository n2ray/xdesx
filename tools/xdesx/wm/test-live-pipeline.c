/* Test the actual receiver and wire parser with the upstream mock Android API. */
#define main original_tests
#include "test-live-scene.c"
#undef main

enum Case { WRAP, MOVE, BAD_SLOT, SWITCH_MODE, BREAK_FENCE, DISCONNECT_EARLY, STALL };
static void run_pipe(enum Case what) {
    int pair[2];pthread_t th;
    imports=released=created=removed=commits=copies=placements=opacities=0;
    mock_acquire=-1;unified=false;delay=true;
    assert(!pipe(fence));
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    assert(!pthread_create(&th,NULL,consumer,pair+1));
    int fd=pair[0];expect(fd,LIVE_READY);
    LiveFrame f={.width=640,.height=320,.count=1,
       .items={{1,-15,4,320,200,LIVE_NEW|LIVE_CONTENT,0}},
       .extra={.seq=1,.flags=LIVE_PIPE}};
    AHardwareBuffer_Desc desc={320,200,1,1,2|4|8,320};
    assert(live_write_frame(fd,&f,true,-1));
    for(int i=0;i<3;i++){
        expect(fd,LIVE_READY);
        assert(send(fd,&desc,sizeof(desc),0)==sizeof(desc));
    }
    expect(fd,LIVE_CREDIT);
    f.items[0].flags=LIVE_CONTENT;
    for(unsigned n=1;n<3;n++){
        f.items[0].slot=n;
        f.extra.seq++;
        assert(live_write_frame(fd,&f,true,-1));
        expect(fd,LIVE_CREDIT);
    }
    /* Activation of slot 2 holds the release of slot 1. Slot 0 can be
     * submitted, but we must not grant the next reuse of slot 1 yet. */
    if(what==DISCONNECT_EARLY){shutdown(fd,SHUT_WR);assert(write(fence[1],"r",1)==1);}
    else {
        f.extra.seq++;
        f.items[0].slot=what==BAD_SLOT?1:0;
        if(what==SWITCH_MODE)f.extra.flags=0;
        if(what==MOVE)f.items[0].x=71;
        assert(live_write_frame(fd,&f,true,-1));
        struct pollfd p={.fd=fd,.events=POLLIN};
        assert(!poll(&p,1,18));
        if(what==BREAK_FENCE){close(fence[1]);fence[1]=-1;}
        else if(what!=STALL)assert(write(fence[1],"r",1)==1);
        if(what==WRAP || what==MOVE){
            expect(fd,LIVE_CREDIT);
            for(unsigned i=1;i<=180;i++){
                f.items[0].slot=i%3;f.extra.seq++;
                assert(live_write_frame(fd,&f,true,-1));
                expect(fd,LIVE_CREDIT);
            }
        }
        shutdown(fd,SHUT_WR);
    }
    expect(fd,-1);assert(!pthread_join(th,NULL));close(fd);
    assert(clean==(what==WRAP||what==MOVE||what==DISCONNECT_EARLY));
    assert(imports==3 && released==3 && created==removed);
    close(fence[0]);if(fence[1]>=0)close(fence[1]);
}
static void test_adapt(void) {
    Scene s={0};
    uint64_t now=1000000000;
    assert(!fast_arrivals(&s,now+=16666667));
    for (int i=0;i<3;i++) assert(fast_arrivals(&s,now+=16666667));
    for (int i=0;i<32;i++) assert(!fast_arrivals(&s,now+=16666667));
    for (int i=0;i<10;i++) fast_arrivals(&s,now+=(i%2?8333333:16666667));
    assert(s.hot);
    for (int i=0;i<40;i++) assert(fast_arrivals(&s,now+=8333333));
    for (int i=0;i<4;i++) fast_arrivals(&s,now+=16666667);
    assert(!s.hot);
    for (int i=0;i<5;i++) fast_arrivals(&s,now+=8333333);
    assert(s.hot && !fast_arrivals(&s,now+50000000));
    int pair[2]; pthread_t th;
    imports=released=created=removed=commits=copies=placements=opacities=0;
    delay=false;unified=false;mock_acquire=-1;
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    assert(!pthread_create(&th,NULL,consumer,pair+1));
    int fd=pair[0];expect(fd,LIVE_READY);
    LiveFrame f={.width=640,.height=320,.count=2,
        .items={{1,-15,4,320,200,LIVE_NEW|LIVE_CONTENT,0},
                {2,450,50,240,280,LIVE_NEW|LIVE_CONTENT,0}},
        .extra={.seq=1,.flags=LIVE_PIPE|LIVE_ADAPT}};
    assert(live_write_frame(fd,&f,true,-1));
    for(int k=0;k<2;k++){
        LiveItem p=f.items[k];AHardwareBuffer_Desc d={p.width,p.height,1,1,2|4|8,p.width};
        for(int i=0;i<3;i++){expect(fd,LIVE_READY);assert(send(fd,&d,sizeof(d),0)==sizeof(d));}
    }
    expect(fd,LIVE_CREDIT);
    for(int n=1;n<=120;n++){
        f.extra.seq++;
        for(int i=0;i<2;i++){
            LiveItem *p=&f.items[i];
            p->flags=(i==0 || n%4==0) ? LIVE_CONTENT : 0;
            if (p->flags) p->slot=(p->slot+1)%3;
        }
        if (n==45) f.items[1].x-=50;
        if (n==65) usleep(45000);
        assert(live_write_frame(fd,&f,true,-1));
        expect(fd,LIVE_CREDIT);
    }
    f.extra.flags=LIVE_PIPE; f.extra.seq++;
    f.items[0].flags=f.items[1].flags=0;
    assert(live_write_frame(fd,&f,true,-1));
    shutdown(fd,SHUT_WR);
    expect(fd,-1);assert(!pthread_join(th,NULL));close(fd);
    assert(!clean && imports==6 && released==6 && created==removed && commits>=121);
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    f.extra.flags=LIVE_ADAPT; int acquire;
    assert(live_write_frame(pair[0],&f,true,-1));
    assert(live_read_frame(pair[1],&f,&acquire)<0);
    close(pair[0]);close(pair[1]);
    puts("PASS adaptive hysteresis, cold restart, mixed-rate multi-window reuse, movement and invalid adaptive modes");
}

static void test_elastic(void) {
    int pair[2];pthread_t th;
    imports=released=created=removed=commits=copies=placements=opacities=0;
    delay=false;unified=false;mock_acquire=-1;
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    assert(!pthread_create(&th,NULL,consumer,pair+1));
    int fd=pair[0];expect(fd,LIVE_READY);
    LiveFrame f={.width=640,.height=320,.count=2,
        .items={{1,-15,4,320,200,LIVE_NEW|LIVE_CONTENT,0},
                {2,450,50,240,280,LIVE_NEW|LIVE_CONTENT,0}},
        .extra={.seq=1,.flags=LIVE_PIPE|LIVE_ADAPT|LIVE_ELASTIC}};
    bool dual=false,have[2][3]={{false}};
    unsigned added=0,trimmed=0;
    for(int n=0;n<150;n++){
        if(n==40 || n==90) usleep(48000);
        for(int i=0;i<2;i++) {
            LiveItem *p=&f.items[i];
            if (n) {
                int drop=p->slot==2 ? 1 : 2;
                if(dual && have[i][drop]) {have[i][drop]=false;trimmed++;}
                p->flags=(i==0 || n%17==0) ? LIVE_CONTENT : 0;
                if (p->flags) p->slot=live_next_slot(p->slot,3,dual);
            }
        }
        f.extra.seq++;
        assert(live_write_frame(fd,&f,true,-1));
        for(int i=0;i<2;i++) {
            LiveItem p=f.items[i];
            if(have[i][p.slot]) continue;
            AHardwareBuffer_Desc d={p.width,p.height,1,1,2|4|8,p.width};
            expect(fd,LIVE_READY);
            assert(send(fd,&d,sizeof(d),0)==sizeof(d));
            have[i][p.slot]=true;added++;
        }
        uint8_t ack;assert(recv(fd,&ack,1,0)==1);
        assert(ack==LIVE_PAIR || ack==LIVE_CREDIT);
        dual=ack==LIVE_PAIR;
        if(!n || n==40 || n==90)assert(dual);
        if(n==16)assert(added==4);
    }
    assert(trimmed>=2 && added>=8);
    f.extra.seq++;f.items[0].flags=LIVE_CONTENT;f.items[1].flags=0;
    assert(live_write_frame(fd,&f,true,-1)); /* deliberately repeat current slot */
    shutdown(fd,SHUT_WR);
    expect(fd,-1);assert(!pthread_join(th,NULL));close(fd);
    assert(!clean && imports==added && released==added && created==removed);
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    f.extra.flags=LIVE_ELASTIC|LIVE_PIPE; int acq;
    assert(live_write_frame(pair[0],&f,true,-1));
    assert(live_read_frame(pair[1],&f,&acq)<0);
    close(pair[0]);close(pair[1]);
    puts("PASS elastic allocation, serial drain, pinned third image, regrowth, stale slot, invalid lease, balanced release");
}

#include "../../../lorie/src/main/cpp/lorie/xdesx-idle.h"

static void test_idle(void) {
    XdesxIdle s={0};
    xdesxExported(&s, 1000000000);
    xdesxExported(&s, 1800000000);
    XdesxIdle original=s;
    xdesxKeyDown(&original, 2050000000, false);
    assert(!xdesxTakeIdle(&original,2051000000));
    xdesxKeyDown(&s,2050000000,true);
    assert(xdesxTakeIdle(&s,2051000000));
    assert(!xdesxTakeIdle(&s,2052000000));
    xdesxExported(&s,2053000000);
    xdesxKeyDown(&s,2300000000,true);
    assert(!xdesxTakeIdle(&s,2301000000));
    xdesxKeyDown(&s,3100000000,true);
    assert(!xdesxTakeIdle(&s,3150000000));
    xdesxKeyDown(&s,4000000000ULL,true);
    xdesxExported(&s,4001000000ULL);
    assert(!xdesxTakeIdle(&s,4002000000ULL));
}

int main(void){
    test_idle();
    signal(SIGPIPE,SIG_IGN);alarm(15);test_elastic();test_adapt();
    for(int i=WRAP;i<=STALL;i++){run_pipe(i);printf("case %d pass\n",i);}
    puts("PASS cyclic reuse, geometry drain, malformed slot, mode switch, failed release, disconnect, 1200 ms timeout");
    return 0;
}
