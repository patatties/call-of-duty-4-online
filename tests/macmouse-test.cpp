// Test for the even in-game mouse motion on a Mac (src/mod/macmouse_motion.h). Windows build:
//   i686-w64-mingw32-clang++ -std=c++17 -static -DNOMINMAX -I src tests/macmouse-test.cpp -o t.exe && t.exe
#include <cstdio>

#include "mod/macmouse_motion.h"

using namespace macmouse;

struct Turn {
    double worst;  // largest deviation of one frame's motion from the average, %
    double late;   // the view behind the hand on average, ms
    int still;     // frames without motion
    int lost;      // motion that never came, px
};

// A steady turn of 1200 pixels a second for 10 s with a mouse that reports every `every` ms, `fps` frames a second of which the
// first starts at `frameAt`. bundled: like macOS 27, one event per refresh of a 60 Hz display with the stamp of its first report
// and the position after its last. plain: the motion as it comes. putBackEvery > 0: so often the pointer goes back to the middle
// while the hand moves, and the driver throws away the event that began before that.
Turn turnModel(bool plain, double every, bool bundled, double fps, double frameAt, double putBackEvery = 0.0) {
    static Motion m;
    m.reset();
    Turn r = {};
    unsigned seed = 1;
    auto upTo = [&seed](double most) {
        seed = seed * 1103515245u + 12345u;
        return ((seed >> 16) % 1000) * 0.001 * most;
    };
    const double speed = 1.2, last = 10000.0;
    double report = every, arrive = 0.0, stamp = 0.0, warp = -1.0, nextWarp = putBackEvery > 0.0 ? 2000.0 : 1e18;
    int at = 0, before = 0, n = 0, got = 0, waiting = 0, refresh = 0;
    bool have = false, fromMiddle = false;
    for (int f = 0;; f++) {
        double start = frameAt + f * 1000.0 / fps + upTo(1.0), now = start + 1.5;
        if (start > last + 200.0) break;
        for (;;) {
            if (!have) {  // the next event
                double close = bundled ? 0.0 : report;
                while (bundled && (close = refresh * 1000.0 / 60.0 + 4.3) < report) refresh++;
                stamp = std::floor(report);
                for (; report <= close && report <= last; report += every) at = (int)(report * speed);
                arrive = close + 3.0 + upTo(0.6);
                have = true;
            }
            if (arrive > now || (report > last && at == before)) break;
            have = false;
            if (stamp <= warp) continue;
            if (plain) waiting += at - before;
            else m.push(stamp + 5000000.0, arrive, at - before, 0, fromMiddle);
            fromMiddle = false;
            before = at;
        }
        int dx = waiting, dy = 0;
        waiting = 0;
        if (!plain) m.take(start, &dx, &dy);
        got += dx;
        if (now > nextWarp) {
            nextWarp += putBackEvery;
            warp = m.putBack = now;
            before = (int)(std::floor(now / every) * every * speed);  // where the pointer was
            fromMiddle = true;
        }
        if (now > 1500.0 && now < last - 100.0) {
            n++;
            if (dx == 0) r.still++;
            r.worst = max(r.worst, 100.0 * std::fabs(dx * fps / (1000.0 * speed) - 1.0));
            r.late += now - got / speed;
        }
    }
    r.late /= n;
    r.lost = at - got;
    return r;
}

int main() {
    int wrong = 0;
    // {report every ms, bundled per refresh, fps, start of the first frame, most deviation of a frame in %, most ms behind the hand}
    const struct { double every; bool bundled; double fps, frameAt, worst, late; } turns[] = {
        {8.0, true, 60, 9.0, 16, 17},   {8.0, true, 60, 6.0, 16, 32},  {1.0, true, 60, 9.0, 11, 10},
        {1.0, true, 60, 6.0, 11, 26},   {11.25, true, 60, 9.0, 36, 21}, {16.0, true, 60, 9.0, 41, 26},
        {8.0, false, 60, 9.0, 16, 16},  {1.0, false, 60, 9.0, 11, 8},  {8.0, true, 300, 0.7, 1e9, 32},
        {8.0, false, 300, 0.7, 1e9, 16},
    };
    for (auto& c : turns) {
        Turn t = turnModel(false, c.every, c.bundled, c.fps, c.frameAt);
        const bool good = t.worst <= c.worst && t.late <= c.late && t.still == 0 && t.lost == 0;
        std::printf("%s every %5.2f ms%s, %3.0f fps: deviation %3.0f%%, %4.1f ms behind, %d still, %d lost\n", good ? "ok  " : "FOUT", c.every,
                    c.bundled ? " bundled" : "        ", c.fps, t.worst, t.late, t.still, t.lost);
        wrong += !good;
    }
    // the pointer put back in the middle every 0.6 s while the hand moves
    Turn back = turnModel(false, 8.0, true, 60, 9.0, 610.0);
    const bool backGood = back.worst < 75.0 && back.still == 0 && std::abs(back.lost) < 25;
    std::printf("%s put back while moving: deviation %.0f%%, %d still, %d of 12000 px lost\n", backGood ? "ok  " : "FOUT", back.worst, back.still, back.lost);
    wrong += !backGood;

    // The pointer: put back in the middle at 300, one event from before that still comes; then motion against an edge.
    static Pointer p;
    RECT area = {0, 0, 1000, 600};
    const POINT to[] = {{280, 0}, {300, 5}, {320, 10}, {520, 303}, {545, 306}, {999, 306}, {1010, 306}, {1012, 306}};
    int x = 0, y = 0, fromMiddle = 0;
    for (int i = 0; i < 8; i++) {
        if (i == 2) {
            p.middle = {500, 300};
            p.back = 1;
        }
        bool first;
        POINT d = p.motion(to[i], i, area, &first);
        x += d.x;
        y += d.y;
        if (first) fromMiddle += i;
    }
    const bool pointerGood = x == 320 + 45 + 454 + 11 + 13 && y == 10 + 6 && !p.back && fromMiddle == 3;
    std::printf("%s pointer: %d, %d from the middle at %d\n", pointerGood ? "ok  " : "FOUT", x, y, fromMiddle);
    wrong += !pointerGood;
    return wrong ? 1 : 0;
}
