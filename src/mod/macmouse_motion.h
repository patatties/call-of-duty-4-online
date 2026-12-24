// Even mouse motion for the in-game mouse on a Mac (macmouse.cpp). The same code as CoD2-Online (its FIXES 44), where it was measured and
// approved. No game or Wine in here, so tests/macmouse-test.cpp can check it on any PC.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace macmouse {

using std::max;
using std::min;

// ---------------------------------------------------------------- even motion
// The moves do not come one by one. On macOS 27 the game gets them once per refresh of the display: one event for all reports of
// the mouse since the last one, with the time stamp of the FIRST report and the position after the LAST. At 125 reports a second
// and 60 fps that is 2, 2, 3, 2 ... reports per frame, so a perfectly steady turn is uneven on the screen. And when a frame asks
// just before the event comes it gets nothing, and the next one double.
//
// What an event says for certain: just before its time stamp the pointer was where the event before it left it. These points are
// the way of the hand. The way after the newest point is an estimate: the speed so far says when the last position was reached,
// and the next event corrects it. Each frame gets the way up to its own time minus `behind`, just enough that the way is known
// by then. That is learned from the last events; at 60 fps the view is 3 to 5 ms later than with the plain motion.
// Nothing is lost, and only a put-back makes something up. Events that do come one by one work in the same way.
constexpr double REST_MS = 40.0;        // no event for longer than this: the hand rests
constexpr double REACH_MS = 25.0;       // so long the motion goes on by itself after a put-back
constexpr double MAX_BEHIND_MS = 20.0;
constexpr LONG RING = 1024;             // events between two frames
constexpr int POINTS = 64, OVERS = 64;  // powers of 2

struct Motion {
    // ---- from the hook thread to the game's thread
    struct Event { double arrived, stamp; int dx, dy; bool fromMiddle; };
    Event ev[RING];
    volatile LONG head, tail;

    // ---- the game's thread only
    struct Point { double t, end, x, y; };  // at `t` the hand left (x, y), at `end` it was at the next point
    Point way[POINTS];
    int points;
    double x, y, end, arrived;        // the last event: the position after it, when that was reached, when the event came
    double vx, vy;                    // the speed before it, pixels per ms
    double soonest, latest;           // learned: the next time stamp, seen from the arrival of an event
    double offNow, offBefore, since;  // from the clock of the time stamps to ours
    double behind, over;              // `over`: how far this frame went past the known way
    double overs[OVERS];
    int overCount;
    double frameAt, clock, period, wobble;  // the times of the frames, evened out
    int misses;
    double until, outX, outY;         // the way was given to the game up to here
    double putBack;                   // when the pointer was put back in the middle; 0 = the first event after that has come

    void reset() {
        std::memset((void*)this, 0, sizeof(*this));
        offNow = offBefore = 1e18;
        since = arrived = until = -1e18;
        latest = 8.0;
        behind = 3.0;
        period = 1000.0 / 60.0;
        over = -1e18;
    }

    // The mouse comes (back) into the game: motion from before does not count. What was learned stays.
    void start() {
        tail = head;
        points = 0;
        x = y = outX = outY = vx = vy = putBack = 0.0;
        arrived = until = over = -1e18;
    }

    // One event: `stamp` is its own time (whole ms on another clock), `now` when it arrived. false = no room.
    bool push(double stamp, double now, int dx, int dy, bool fromMiddle) {
        LONG h = head;
        if (h - tail >= RING) return false;
        Event e = {now, stamp, dx, dy, fromMiddle};
        ev[h & (RING - 1)] = e;
        MemoryBarrier();
        head = h + 1;
        return true;
    }

    Point& point(int i) { return way[i & (POINTS - 1)]; }
    void addPoint(double t) {
        Point p = {t, t, x, y};
        point(points++) = p;
    }

    void add(const Event& e) {
        // The smallest difference ties the two clocks together. They run equally fast; only when the Mac sleeps one of them stands
        // still, so what is more than half a minute to a minute old does not count.
        double off = e.arrived - e.stamp;
        if (e.arrived - since > 30000.0) {
            offBefore = e.arrived - since > 60000.0 ? 1e18 : offNow;
            offNow = off;
            since = e.arrived;
        }
        if (off < offNow) offNow = off;
        double t = e.stamp + min(offNow, offBefore);
        if (points && t < point(points - 1).t) t = point(points - 1).t;
        bool back = e.fromMiddle && putBack != 0.0;
        bool moving = points && t - point(points - 1).t < (back ? 1.5 * REST_MS : REST_MS);
        double sx = 0.0, sy = 0.0;  // the speed over the last 8 ms or more
        if (moving && !back) {
            double next = t - arrived;
            soonest = max(-20.0, min(next, soonest + 0.05));
            latest = max(soonest + 0.5, min(20.0, max(next, latest - 0.05)));
            if (over > -1e17) overs[overCount++ & (OVERS - 1)] = over;
            for (int i = points - 1; i >= 0 && i > points - POINTS; i--) {
                double d = t - point(i).t;
                if (d < 7.5) continue;
                if (d < REST_MS) sx = (x - point(i).x) / d, sy = (y - point(i).y) / d;
                break;
            }
        }
        over = -1e18;
        arrived = e.arrived;
        if (back) {
            if (moving) {  // the driver threw away what happened until the put-back: the same speed fills it in
                double to = max(end, putBack + (soonest + latest) / 2 + 2.0);  // 2 ms: a report on its way to the game
                point(points - 1).end = end;
                addPoint(end);
                x += vx * (to - end);
                y += vy * (to - end);
                t = to;
                sx = vx;
                sy = vy;
            }
            putBack = 0.0;
        } else if (moving && t - point(points - 1).t < 0.5) {  // one more report with the same time stamp
            x += e.dx;
            y += e.dy;
            end = max(end, arrived + soonest);
            return;
        }
        if (moving) point(points - 1).end = t;
        addPoint(t);
        x += e.dx;
        y += e.dy;
        double speed = std::sqrt(sx * sx + sy * sy), length = std::sqrt((double)e.dx * e.dx + (double)e.dy * e.dy);
        end = speed > 0.0 ? t + length / speed : arrived + (soonest + latest) / 2;
        end = max(t + 0.5, min(arrived + latest, max(arrived + soonest, end)));
        point(points - 1).end = end;
        vx = speed > 0.0 ? sx : e.dx / (end - t);
        vy = speed > 0.0 ? sy : e.dy / (end - t);
    }

    // Where the hand was at time t.
    void at(double t, double* px, double* py) {
        double toX = x, toY = y;
        if (putBack != 0.0 && t > end) {  // the driver throws an event away now: go on at the same speed
            *px = x + vx * min(REACH_MS, t - end);
            *py = y + vy * min(REACH_MS, t - end);
            return;
        }
        for (int i = points - 1; i >= 0 && i > points - POINTS; i--) {
            const Point& p = point(i);
            if (t >= p.t) {
                double part = p.end > p.t ? min(1.0, (t - p.t) / (p.end - p.t)) : 1.0;
                toX = p.x + (toX - p.x) * part;
                toY = p.y + (toY - p.y) * part;
                break;
            }
            toX = p.x;
            toY = p.y;
        }
        *px = toX;
        *py = toY;
    }

    // `behind` so that all but the worst of the last frames stay on the known way.
    double wanted() const {
        double most = -1e18, second = -1e18;
        int n = min(overCount, OVERS);
        for (int i = 0; i < n; i++) {
            if (overs[i] > most) second = most, most = overs[i];
            else if (overs[i] > second) second = overs[i];
        }
        return n ? min(MAX_BEHIND_MS, (n > 8 ? second : most) + 0.5) : behind;
    }

    // The motion for the frame that started at `frameStart`. The game asks twice in a frame, the second time gives what is new.
    void take(double frameStart, int* dx, int* dy) {
        for (; tail != head; tail++) {
            MemoryBarrier();
            add(ev[tail & (RING - 1)]);
        }
        double step = frameStart - frameAt;
        bool newFrame = step > 0.0;
        if (newFrame) {  // with vsync the pictures come at even times, the frames start a little early or late
            frameAt = frameStart;
            double err = frameStart - clock - period;
            if (std::fabs(err) < 4.0) {
                clock += period + 0.1 * err;
                period += 0.01 * err;
                wobble += 0.05 * (std::fabs(err) - wobble);
                misses = 0;
            } else {
                clock = frameStart;
                if (++misses > 3) period = max(1.0, min(50.0, step)), wobble = period, misses = 0;
            }
        }
        double now = wobble < 0.15 * period ? clock : frameStart;
        *dx = *dy = 0;
        if (!points) return;
        if (now - arrived < REST_MS) {
            over = now - end;
            if (newFrame) behind += max(-0.01 * step, min(0.03 * step, wanted() - behind));
        } else {
            over = -1e18;
            behind = wanted();
        }
        if (putBack != 0.0 && frameStart - putBack > 60.0) putBack = 0.0;
        if (now - behind > until) until = now - behind;
        double px, py;
        at(until, &px, &py);
        *dx = (int)std::floor(px - outX + 0.5);
        *dy = (int)std::floor(py - outY + 0.5);
        outX += *dx;
        outY += *dy;
    }
};

// The position of the pointer. An event carries a position, the motion is the distance to the one before it. When the game's
// thread has put the pointer back in the middle, a few events from before that can still come: they go on from the old
// position, and the first one that is nearer to the middle starts there.
struct Pointer {
    volatile LONG x, y;  // after the last event (writer: the hook thread)
    volatile LONG back;  // 1 = put back in the middle, no event from after that yet
    POINT middle;        // set before `back`, like backAt
    LONG backAt;         // ms

    static int apart(int ax, int ay, int bx, int by) { return max(abs(ax - bx), abs(ay - by)); }

    // The motion of an event at `pt`. `area` = where the pointer can be: Wine adds motion against its edge to the position there.
    // *fromMiddle: this is the first event after the pointer was put back.
    POINT motion(POINT pt, LONG now, const RECT& area, bool* fromMiddle) {
        int fromX = x, fromY = y;
        *fromMiddle = false;
        if (back) {
            if (apart(pt.x, pt.y, middle.x, middle.y) < apart(pt.x, pt.y, fromX, fromY)) {
                fromX = middle.x;
                fromY = middle.y;
                *fromMiddle = true;
                back = 0;
            } else if (now - backAt > 100) {
                back = 0;  // it did not work: the next frame may try again
            }
        }
        x = max(area.left, min(area.right - 1, pt.x));
        y = max(area.top, min(area.bottom - 1, pt.y));
        POINT d = {pt.x - fromX, pt.y - fromY};
        return d;
    }
};

}  // namespace macmouse
