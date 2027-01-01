// The frame numbers in the log (plugin/src/frames.h), with made-up games: g++ -std=c++17 tools/test/frames.cpp -o /tmp/frames && /tmp/frames
#include "../../plugin/src/frames.h"
#include <cmath>
#include <cstdio>

static int g_bad;
static void Check(const char* what, double got, double want, double off)
{
    bool ok = std::fabs(got - want) <= off;
    if (!ok) g_bad++;
    printf("%s %-52s %.2f (expected %.2f)\n", ok ? "ok " : "BAD", what, got, want);
}
static int Run(FrameStats& f, int count, double a, double b, bool playing, double card)
{
    int lines = 0;
    for (int i = 0; i < count; i++) lines += f.Add(i & 1 ? b : a, playing, card);
    return lines;
}

int main()
{
    const double t = 1000.0 / 30;
    {
        FrameStats f;   // an even game with a menu at 60, a loading stop, and the pause menu before the end
        int lines = Run(f, 3600, t, t, true, 5);
        Run(f, 1200, t / 2, t / 2, false, 1);
        f.Add(8000, true, 0);
        lines += Run(f, 3600, t, t, true, 5);
        Run(f, 1800, t / 2, t / 2, false, 1);
        Check("even game: pictures a second", f.Fps(), 30, 0.01);
        Check("even game: uneven", f.Uneven(), 0, 0.001);
        Check("even game: longest", f.worst, t, 0.001);
        Check("even game: waited for the card", f.Card(), 5, 0.001);
        Check("even game: lines in the log (4 min less 2 x 1 s)", lines, 3, 0);
    }
    {
        FrameStats f;   // the right average, but every second picture late: what the eye sees as choppy
        Run(f, 3600, 25, 125 / 3.0, true, 5);
        Check("choppy game: pictures a second", f.Fps(), 30, 0.05);
        Check("choppy game: uneven", f.Uneven(), 125 / 3.0 - 25, 0.01);
        Check("choppy game: slow, %", f.Percent(f.slow), 50, 0);
    }
    {
        FrameStats f;   // too much picture for the card a tenth of the time
        for (int i = 0; i < 3000; i++) f.Add(t, true, i % 10 ? 8 : 30);
        Check("slow card: over 25 ms, %", f.Percent(f.cardSlow), 10, 0);
    }
    { FrameStats f; Run(f, 500, t, t, false, 1); Check("menus only: nothing counted", f.n + f.Fps() + f.Uneven(), 0, 0); }
    printf(g_bad ? "%d wrong\n" : "all right\n", g_bad);
    return g_bad != 0;
}
