// songtest.cpp - rdssong.hpp alone: when does the song come from the RDS instead of the HD?
#include "rdssong.hpp"
#include <cstdio>

static int bad = 0;
static void check(bool got, bool want, const char *what) {
    printf("%s  %s\n", got == want ? "ok  " : "FAIL", what);
    if (got != want) bad++;
}
// Feeds the rule from t to 'to' in 0.1 s steps; returns its last answer.
static bool run(rdssong::RdsSong &r, double &t, double to, bool analog, bool tagged) {
    bool a = r.active();
    for (; t < to; t += 0.1) a = r.tick(t, analog, tagged);
    return a;
}
int main() {
    { rdssong::RdsSong r; double t = 0;
      check(run(r, t, 60, false, true), false, "HD playing: never");
      check(run(r, t, 74, true, true), false, "analog for 14 s: not yet");
      check(run(r, t, 76, true, true), true, "analog for 16 s: yes");
      check(run(r, t, 90, true, false), true, "no tag between songs: stays (not back to the HD's old song)");
      check(run(r, t, 90.2, false, true), false, "HD back: ends at once"); }
    { rdssong::RdsSong r; double t = 0; bool ever = false;
      for (int i = 0; i < 20; i++) { ever |= run(r, t, t + 11, true, true); ever |= run(r, t, t + 2, false, true); }
      check(ever, false, "HD fading in and out every few seconds: never flips"); }
    { rdssong::RdsSong r; double t = 0;
      check(run(r, t, 60, true, false), false, "a station that never tags a song: never");
      check(run(r, t, 61, true, true), true, "its first tag: yes");
      r.newTune(); t = 0;
      check(run(r, t, 30, true, false), false, "a new tune forgets the old station's tags"); }
    { rdssong::RdsSong r; double t = 0; run(r, t, 10, true, true); t += 60;
      check(run(r, t, t + 10, true, true), false, "demodulator off for a minute: the wait starts again"); }
    printf(bad ? "%d FAILED\n" : "all passed\n", bad);
    return bad ? 1 : 0;
}
