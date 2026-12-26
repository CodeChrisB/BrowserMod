// Self-check of the key repeat timing: cl /nologo /EHsc test_keys.cpp && test_keys
#include "../plugin/key_repeat.h"
#include <cstdio>
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main() {
    KeyRepeat r; int n = 0;
    auto run = [&](int from, int to, bool held) { n = 0; for (int t = from; t < to; t += 10) n += r.due(held, t); return n; };
    CHECK(run(0, 1000, true) == 0);                               // nothing pressed
    r.press('A', 1000); CHECK(run(1000, 1400, true) == 0);        // a tap types once (the press itself)
    CHECK(r.due(true, 1400)); CHECK(!r.due(true, 1490)); CHECK(r.due(true, 1500));
    CHECK(run(1510, 2510, true) == 10);                           // 10 per second
    CHECK(run(2510, 2520, false) == 0); CHECK(run(2520, 4000, true) == 0);  // released: stays off
    r.press('A', 5000); r.press('B', 5300); CHECK(run(5300, 5700, true) == 0 && r.vk == 'B');  // the newest key takes over
    CHECK(r.due(true, 9000)); CHECK(!r.due(true, 9010)); CHECK(r.due(true, 9100));             // hang: no burst
    r.stop(); CHECK(run(9110, 12000, true) == 0);
    puts("ok");
}
