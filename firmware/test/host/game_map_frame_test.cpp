#include "game_map_frame.h"
#include <cassert>
#include <cstdio>

static GameMapFrame mapFrame{};
static uint8_t out[1024];
static void check(uint8_t value) {
    assert(mapFrame.copy(out));
    for (auto b: out) assert(b == value);
}
static void first(uint8_t *p) {
    assert(!mapFrame.copy(out));
    memset(p, 1, 1024);
}
static void redraw(uint8_t *p) {
    check(1);
    memset(p, 2, 512);
    check(1);
    memset(p+512, 2, 512);
}
int main() {
    assert(!mapFrame.copy(out));
    mapFrame.update(0xfffffff0u, first);
    check(1);
    mapFrame.turn(1000);
    check(1);
    mapFrame.update(1000, redraw);
    check(2);
    for(unsigned t=1010; t<1100; t+=10) {
        mapFrame.turn(t);
        mapFrame.update(t, first);
        check(2);
    }
    mapFrame.turn(3000);
    mapFrame.turn(3100);
    check(2);
    mapFrame.turn(3200);
    assert(!mapFrame.copy(out));
    mapFrame.update(3201, first);
    check(1);
    puts("complete frames during redraw, stalls, rollover, menu and re-entry");
}
