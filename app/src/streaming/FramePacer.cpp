#include "FramePacer.hpp"

#include <algorithm>

namespace
{
// The clock moves by an eighth of each frame's error, its period by a 256th,
// and the period stays within 20/1024 of the stream's nominal rate.
constexpr int phaseShift    = 3;
constexpr int rateShift     = 8;
constexpr uint64_t rateSpan = 20;
}

CaptureGaps::CaptureGaps(uint64_t periodNs)
    : periodNs(std::max<uint64_t>(periodNs, 1))
{
}

uint32_t CaptureGaps::periods(int64_t fromNs, int64_t toNs) const
{
    if (toNs <= fromNs)
        return 0;
    const uint64_t gap = uint64_t(toNs - fromNs);
    return uint32_t(std::min<uint64_t>((gap + periodNs / 2) / periodNs, UINT32_MAX));
}

uint32_t CaptureGaps::captured(int64_t ptsNs)
{
    if (!started)
    {
        started = true;
        lastNs  = ptsNs;
        return 0;
    }
    const int64_t last = lastNs;
    if (ptsNs < last && last - ptsNs <= jumpNs)
        return 0;
    lastNs = ptsNs;
    if (ptsNs < last || ptsNs - last > jumpNs)
        return 0;
    return periods(last, ptsNs);
}

FramePacer::FramePacer(uint64_t periodNs)
    : period(periodNs)
    , nominal(periodNs)
    , gaps(periodNs)
{
}

uint64_t FramePacer::release(
    int64_t ptsNs, bool repeat, bool queued, uint64_t readyNs, uint64_t nowNs, uint64_t refreshNs)
{
    restarted = false;
    stats.frames++;
    // A repeat of the last frame takes a tick of its own.
    const uint32_t gap = repeat ? 0 : gaps.captured(ptsNs);
    const bool missed  = gap == 2 && !repeats;
    repeats            = repeat ? repeats + 1 : 0;
    uint64_t held      = 0;
    if (queued)
        restart(readyNs);
    else
    {
        // One skipped capture is passed over, so the frame after it keeps the
        // host's spacing. A longer gap goes at once.
        if (missed && tick)
        {
            skip(1);
            stats.skippedTicks++;
        }
        const int64_t error = int64_t(readyNs) - int64_t(tick);
        if (tick && error > int64_t(period / 2))
            stats.late++;
        else if (tick && -error > int64_t(period / 2))
            stats.early++;
        held = hold(readyNs, refreshNs);
    }
    if (restarted)
        stats.restarts++;
    if (held)
    {
        stats.held++;
        stats.holdSumNs += held;
        stats.longestHoldNs = std::max(stats.longestHoldNs, held);
    }
    return std::max(readyNs + held, nowNs);
}

uint64_t FramePacer::hold(uint64_t nowNs, uint64_t refreshNs)
{
    const int64_t error = int64_t(nowNs) - int64_t(tick);
    if (!tick || error > int64_t(period / 2) || -error > int64_t(period * 3 / 4))
    {
        restart(nowNs);
        return 0;
    }
    uint64_t due;
    if (error < 0 && uint64_t(-error) > period / 2)
    {
        due = tick + holdNs;
        tick += period;
    }
    else
    {
        const int64_t phase  = int64_t(tick) + (error >> phaseShift);
        const uint64_t span  = nominal * rateSpan / 1024;
        const int64_t follow = std::max<int64_t>(int64_t(period) + (error >> rateShift), 0);
        period               = std::clamp(uint64_t(follow), nominal - span, nominal + span);
        due                  = uint64_t(phase) + holdNs;
        tick                 = uint64_t(phase) + period;
    }
    const uint64_t left = due > nowNs ? due - nowNs : 0;
    return std::min({ left, holdMaxNs, refreshNs / 2 });
}

void FramePacer::restart(uint64_t nowNs)
{
    tick      = nowNs + period;
    restarted = true;
}

void FramePacer::skip(uint32_t missed)
{
    if (tick)
        tick += period * missed;
}
