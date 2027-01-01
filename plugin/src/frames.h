// How evenly the game runs, over the whole game: only pictures of the game itself count. Menus run at 60, loading stops the picture, and
// every game ends in the pause menu: all of that is left out (and the first second after it), or it hides what the player sees.
#pragma once

struct FrameStats
{
    int n = 0, slow = 0, pairs = 0, cardSlow = 0, skip = 0;
    double played = 0, before = 0, uneven = 0, worst = 0, card = 0, said = 0;

    // One picture: ms since the one before, whether the game itself is on the screen, ms waited for the graphics card.
    // True once per minute played: time for a line in the log.
    bool Add(double ms, bool playing, double cardMs)
    {
        if (!playing || ms > 1000) { skip = 30; before = 0; return false; }
        if (skip > 0) { skip--; return false; }
        n++; played += ms; card += cardMs;
        if (ms > 40) slow++;
        if (cardMs > 25) cardSlow++;
        if (ms > worst) worst = ms;
        if (before > 0) { uneven += ms > before ? ms - before : before - ms; pairs++; }
        before = ms;
        if (played - said < 60000) return false;
        said = played;
        return true;
    }
    double Fps() const { return played > 0 ? n * 1000.0 / played : 0; }
    double Uneven() const { return pairs ? uneven / pairs : 0; }
    double Card() const { return n ? card / n : 0; }
    int Percent(int of) const { return n ? (int)(of * 100.0 / n + 0.5) : 0; }
};
