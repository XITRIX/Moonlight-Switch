#pragma once

#include <cstdint>

// Gaps between host capture timestamps, in stream periods. A host that sends
// only new frames leaves a gap of two or more wherever the game had no new
// frame. The host's repeats of the last frame carry their send time and must
// not come here.
class CaptureGaps
{
  public:
    // A timestamp this far from the last, either way, starts again. A smaller
    // step back is a frame out of order and the last timestamp stays.
    static constexpr int64_t jumpNs = 1000000000;

    explicit CaptureGaps(uint64_t periodNs = 1);

    uint32_t periods(int64_t fromNs, int64_t toNs) const;
    // The gap from the frame before, or 0 for the first frame, after a jump
    // or for a frame out of order.
    uint32_t captured(int64_t ptsNs);

  private:
    uint64_t periodNs;
    int64_t lastNs = 0;
    bool started   = false;
};

// Smooth motion: a clock at the stream's cadence that follows the host's real
// rate within about 2%, holding each frame until holdNs after its tick. A
// frame later than that goes at once; one over half a frame late, after a
// gap, or three quarters early, in a burst, sets the clock again. One early
// by less is held its most and leaves the clock where it is. All times are ns
// on one steady clock.
class FramePacer
{
  public:
    static constexpr uint64_t holdNs    = 1500000;
    static constexpr uint64_t holdMaxNs = 3000000;

    struct Counters
    {
        uint64_t frames        = 0;
        uint64_t held          = 0;
        uint64_t holdSumNs     = 0;
        uint64_t longestHoldNs = 0;
        uint64_t restarts      = 0;
        uint64_t late          = 0;
        uint64_t early         = 0;
        uint64_t skippedTicks  = 0;
    };

    explicit FramePacer(uint64_t periodNs = 0);

    // When to release a frame captured at ptsNs and decoded at readyNs, seen
    // at nowNs; never before nowNs. A frame with another decoded behind it is
    // part of a queue: it goes at once and sets the clock. A hold never
    // exceeds half of refreshNs, the display's shortest refresh.
    uint64_t release(int64_t ptsNs, bool repeat, bool queued, uint64_t readyNs, uint64_t nowNs, uint64_t refreshNs);

    // The clock alone: how long to hold a frame in hand at nowNs. The clock
    // moves on to the next frame.
    uint64_t hold(uint64_t nowNs, uint64_t refreshNs);
    void restart(uint64_t nowNs);
    // The host captured nothing for missed ticks before the frame in hand.
    void skip(uint32_t missed);

    uint64_t periodNs() const { return period; }
    const Counters& counters() const { return stats; }
    void clearCounters() { stats = { }; }

  private:
    uint64_t tick    = 0;
    uint64_t period  = 0;
    uint64_t nominal = 0;
    uint32_t repeats = 0;
    bool restarted   = false;
    CaptureGaps gaps;
    Counters stats;
};
