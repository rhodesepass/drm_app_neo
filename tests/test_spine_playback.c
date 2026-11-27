#include "spine/spine_playback.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

int main(void) {
    spine_playback_t s;
    spine_playback_config_t c = {.duration={9,2,17,18}, .speed=1,
        .special_cooldown=30, .special_probability=1};
    assert(!spine_playback_init(&s,&c,100,123));
    assert(s.action==SPINE_START);
    assert(!spine_playback_step(&s,101,true) && s.pending);
    assert(spine_playback_step(&s,102,true) && s.action==SPINE_INTERACT);
    assert(s.interactions==1 && !s.pending);
    assert(!spine_playback_step(&s,110,true) && s.started==102);
    assert(spine_playback_step(&s,120,false) && s.action==SPINE_IDLE);
    assert(!spine_playback_step(&s,129,false));
    assert(!spine_playback_step(&s,147,false));
    assert(!spine_playback_step(&s,150,false));
    assert(spine_playback_step(&s,156,false) && s.action==SPINE_SPECIAL);
    assert(spine_playback_step(&s,157,true) && s.action==SPINE_INTERACT);
    assert(!spine_playback_step(&s,158,true) && s.interactions==2);
    assert(spine_playback_step(&s,175,false) && s.action==SPINE_IDLE);
    assert(!spine_playback_step(&s,174,true));
    assert(!spine_playback_step(&s,NAN,true));

    c.duration[SPINE_START]=0; c.special_cooldown=0;
    assert(!spine_playback_init(&s,&c,0,0) && s.action==SPINE_IDLE);
    assert(!spine_playback_step(&s,8.99,false));
    assert(spine_playback_step(&s,9,false) && s.action==SPINE_SPECIAL);
    assert(spine_playback_step(&s,26,false) && s.action==SPINE_IDLE);
    assert(!spine_playback_step(&s,26.1,false));
    assert(spine_playback_step(&s,100000,false) && s.transitions==3);

    c.special_probability=0;
    assert(!spine_playback_init(&s,&c,0,321));
    for (int i=0;i<1000;i++) assert(!spine_playback_step(&s,i*9.,false));
    assert(s.action==SPINE_IDLE);
    c.duration[SPINE_SPECIAL]=c.duration[SPINE_INTERACT]=0;
    c.special_probability=1;
    assert(!spine_playback_init(&s,&c,0,123));
    assert(!spine_playback_step(&s,18,true) && s.action==SPINE_IDLE);

    c.duration[SPINE_INTERACT]=18; c.speed=2; c.special_cooldown=30;
    assert(!spine_playback_init(&s,&c,0,42));
    assert(spine_playback_time(&s,5)==10);
    assert(spine_playback_time(&s,50)==100);
    assert(spine_playback_step(&s,5,true));
    assert(spine_playback_time(&s,9)==8);
    assert(spine_playback_step(&s,14,false) && s.special_after==44);
    c.duration[SPINE_IDLE]=0;
    assert(spine_playback_init(&s,&c,0,1)==-1);
    c.duration[SPINE_IDLE]=9; c.special_probability=NAN;
    assert(spine_playback_init(&s,&c,0,1)==-1);
    puts("PASS: startup, deferred tap, no restart, special cooldown/boundaries, missing actions, skipped cycles, speed");
    return 0;
}
