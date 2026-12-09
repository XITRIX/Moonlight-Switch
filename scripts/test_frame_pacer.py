#!/usr/bin/env python3
"""Run Smooth motion's frame pacer against host arrival scenarios."""

import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

SCENARIOS = r"""
#include "FramePacer.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>

static constexpr uint64_t MS = 1000000;
static constexpr uint64_t REFRESH = 8333333;
// Arrival spread measured on a clean wired network: unit gap sd 1.6-2.0 ms.
static constexpr uint64_t SPREAD = 1500000;

static void check(bool ok, const char* what, long long value = 0) {
    if (!ok) {
        std::fprintf(stderr, "failed: %s (%lld)\n", what, value);
        std::exit(1);
    }
}

static uint64_t isqrt(uint64_t value) {
    uint64_t root = 0;
    for (uint64_t bit = uint64_t(1) << 62; bit; bit >>= 2) {
        if (value >= root + bit) {
            value -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    return root;
}

struct Run {
    std::vector<uint64_t> holds;
    std::vector<uint64_t> shown;

    std::vector<uint64_t> gaps(size_t from) const {
        std::vector<uint64_t> result;
        for (size_t i = from + 1; i < shown.size(); i++)
            result.push_back(shown[i] - shown[i - 1]);
        return result;
    }

    uint64_t gapSd(size_t from) const {
        auto values = gaps(from);
        uint64_t sum = 0;
        for (auto gap : values)
            sum += gap;
        const uint64_t mean = sum / values.size();
        uint64_t squares = 0;
        for (auto gap : values) {
            const uint64_t diff = gap > mean ? gap - mean : mean - gap;
            squares += diff * diff;
        }
        return isqrt(squares / values.size());
    }

    uint64_t holdMean(size_t from) const {
        uint64_t sum = 0;
        for (size_t i = from; i < holds.size(); i++)
            sum += holds[i];
        return sum / (holds.size() - from);
    }

    // Display time minus the time the frame was in hand, over the run.
    int64_t delayGrowth(const std::vector<uint64_t>& ready, size_t from) const {
        auto delay = [&](size_t i) { return int64_t(shown[i]) - int64_t(ready[i]); };
        return delay(shown.size() - 1) - delay(from);
    }
};

// Frames in hand at `ready`, shown as soon as a VRR display allows, after the
// pacer's hold when `paced`.
static Run run(const std::vector<uint64_t>& ready, uint64_t period, bool paced) {
    FramePacer pacer(period);
    Run result;
    uint64_t last = 0;
    for (auto at : ready) {
        const uint64_t hold = paced ? pacer.hold(at, REFRESH) : 0;
        const uint64_t shown = std::max(at + hold, last + REFRESH);
        result.holds.push_back(hold);
        result.shown.push_back(shown);
        last = shown;
    }
    return result;
}

static std::vector<uint64_t> arrivals(size_t count, uint64_t period, uint64_t spread) {
    uint64_t seed = 0x2545f4914f6cdd1dull;
    std::vector<uint64_t> ready;
    for (uint64_t i = 0; i < count; i++) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        const int64_t jitter = int64_t(seed % (2 * spread + 1)) - int64_t(spread);
        ready.push_back(uint64_t(int64_t(100 * MS + i * period) + jitter));
    }
    std::sort(ready.begin(), ready.end());
    return ready;
}

static uint64_t meanOf(const std::vector<uint64_t>& values, size_t from) {
    uint64_t sum = 0;
    for (size_t i = from; i < values.size(); i++)
        sum += values[i];
    return sum / (values.size() - from);
}

static uint64_t diff(uint64_t a, uint64_t b) { return a > b ? a - b : b - a; }

static void steadyStreamsAreHeldByTheSetAmount() {
    for (uint64_t period : {10 * MS, REFRESH}) {
        auto paced = run(arrivals(600, period, 0), period, true);
        check(paced.holdMean(60) == FramePacer::holdNs, "steady hold", paced.holdMean(60));
        check(paced.gapSd(60) == 0, "steady gap sd", paced.gapSd(60));
    }
}

static void jitteredArrivalsAreSpacedEvenly() {
    auto ready = arrivals(60 * 100, 10 * MS, SPREAD);
    auto free = run(ready, 10 * MS, false);
    auto paced = run(ready, 10 * MS, true);
    check(free.gapSd(100) > 700000, "free sd", free.gapSd(100));
    check(paced.gapSd(100) * 3 < free.gapSd(100), "paced sd", paced.gapSd(100));
    check(paced.holdMean(100) <= 2 * MS, "jitter hold", paced.holdMean(100));
    for (auto hold : paced.holds)
        check(hold <= FramePacer::holdMaxNs, "hold max", hold);
}

static void theClockFollowsAHostALittleFastOrSlow() {
    const uint64_t rates[][2] = {{1205, 120}, {1195, 120}, {995, 100}, {1005, 100}};
    for (auto& rate : rates) {
        const uint64_t period = 10000000000ull / rate[0];
        const uint64_t nominal = 1000000000ull / rate[1];
        auto ready = arrivals(60 * 120, period, SPREAD);
        FramePacer pacer(nominal);
        std::vector<uint64_t> holds;
        for (auto at : ready)
            holds.push_back(pacer.hold(at, REFRESH));
        check(meanOf(holds, holds.size() / 2) <= 2 * MS, "follow hold", meanOf(holds, holds.size() / 2));
        check(diff(pacer.periodNs(), period) < 20000, "follow period", pacer.periodNs());
        if (rate[0] < 1200) {
            auto paced = run(ready, nominal, true);
            check(std::llabs(paced.delayGrowth(ready, 600)) < int64_t(2 * MS), "follow delay",
                  paced.delayGrowth(ready, 600));
        }
    }
}

static void anEarlyFrameIsHeldItsMostAndLeavesTheClockAlone() {
    const uint64_t period = 10 * MS;
    FramePacer pacer(period);
    uint64_t at = 100 * MS;
    for (int i = 0; i < 30; i++, at += period)
        pacer.hold(at, REFRESH);
    check(pacer.hold(at - 6 * MS, REFRESH) == FramePacer::holdMaxNs, "early hold");
    at += period;
    check(pacer.hold(at, REFRESH) == FramePacer::holdNs, "clock moved");
}

static void aBurstAndAGapShowAtOnceAndSetTheClockAgain() {
    const uint64_t period = 10 * MS;
    FramePacer pacer(period);
    uint64_t at = 100 * MS;
    for (int i = 0; i < 30; i++, at += period)
        pacer.hold(at, REFRESH);
    const uint64_t gap = at + 3 * period;
    check(pacer.hold(gap, REFRESH) == 0, "after a gap");
    check(pacer.hold(gap + period, REFRESH) == FramePacer::holdNs, "after a gap, next");
    const uint64_t burst = gap + 2 * period + 6 * MS;
    check(pacer.hold(burst, REFRESH) == 0, "late frame of a burst");
    check(pacer.hold(burst + MS / 2, REFRESH) == 0, "right behind it");
    check(pacer.hold(burst + MS / 2 + period, REFRESH) == FramePacer::holdNs, "burst, next");
}

static void a60FpsStreamOnThe120HzPanelIsPacedByItsOwnCadence() {
    const uint64_t period = 2 * REFRESH;
    auto ready = arrivals(60 * 60, period, SPREAD);
    auto free = run(ready, period, false);
    auto paced = run(ready, period, true);
    check(paced.gapSd(60) * 3 < free.gapSd(60), "60 sd", paced.gapSd(60));
    check(paced.holdMean(60) <= 2 * MS, "60 hold", paced.holdMean(60));
}

static void noHoldReachesIntoTheNextRefresh() {
    FramePacer pacer(10 * MS);
    pacer.hold(100 * MS, REFRESH);
    check(pacer.hold(110 * MS - 4 * MS, 5 * MS) <= 5 * MS / 2, "half refresh");
}

static void theClockLocksOntoTheNtscRateAskedOfTheHost() {
    const uint64_t period = 1001000000000ull / 120000;
    auto ready = arrivals(60 * 120, period, SPREAD);
    FramePacer pacer(REFRESH);
    std::vector<uint64_t> holds;
    for (auto at : ready)
        holds.push_back(pacer.hold(at, REFRESH));
    check(meanOf(holds, holds.size() / 2) <= 2 * MS, "ntsc hold", meanOf(holds, holds.size() / 2));
    check(diff(pacer.periodNs(), period) < 5000, "ntsc period", pacer.periodNs());
    auto paced = run(ready, REFRESH, true);
    check(std::llabs(paced.delayGrowth(ready, 600)) < int64_t(2 * MS), "ntsc delay", paced.delayGrowth(ready, 600));
}

static void captureGapsComeFromHostTimestamps() {
    CaptureGaps gaps(REFRESH);
    check(gaps.captured(1000 * MS) == 0, "first");
    check(gaps.captured(1000 * MS + REFRESH) == 1, "one");
    check(gaps.captured(1000 * MS + 3 * REFRESH) == 2, "two");
    check(gaps.captured(1000 * MS + 2 * REFRESH) == 0, "out of order");
    check(gaps.captured(1000 * MS + 4 * REFRESH) == 1, "last stays");
    check(gaps.captured(5000 * MS) == 0, "jump");
    check(gaps.captured(5000 * MS + REFRESH) == 1, "after a jump");
    check(gaps.captured(10 * MS) == 0, "jump back");
    check(gaps.captured(10 * MS + REFRESH + REFRESH / 3) == 1, "rounded");
}

// A game under the stream's rate on a host that sends only new frames: one
// capture in five skipped. Each frame after a gap is held to its own tick.
static void skippedCapturesKeepTheHostsSpacing() {
    FramePacer pacer(REFRESH);
    int64_t pts = 0;
    uint64_t skips = 0;
    for (int i = 0; i < 600; i++) {
        const bool skipped = i % 5 == 4;
        pts += int64_t((skipped ? 2 : 1) * REFRESH);
        skips += skipped && i > 0;
        const uint64_t ready = uint64_t(pts) + 20 * MS;
        const uint64_t release = pacer.release(pts, false, false, ready, ready, REFRESH);
        if (i > 0)
            check(release - ready == FramePacer::holdNs, "skipped capture hold", int64_t(release - ready));
    }
    check(pacer.counters().restarts == 1, "skipped restarts", pacer.counters().restarts);
    check(pacer.counters().skippedTicks == skips, "skipped ticks", pacer.counters().skippedTicks);
    check(pacer.counters().late == 0, "skipped late", pacer.counters().late);

    // A 60 fps game on a 120 fps stream: every other capture skipped.
    FramePacer half(REFRESH);
    pts = 0;
    for (int i = 0; i < 240; i++) {
        pts += int64_t(2 * REFRESH);
        const uint64_t ready = uint64_t(pts) + 20 * MS;
        const uint64_t release = half.release(pts, false, false, ready, ready, REFRESH);
        if (i > 0)
            check(release - ready == FramePacer::holdNs, "60 on 120 hold", int64_t(release - ready));
    }
    check(half.counters().restarts == 1, "60 on 120 restarts", half.counters().restarts);

    // Repeats of the last frame carry their send time and are not counted.
    FramePacer repeats(REFRESH);
    repeats.release(0, false, false, 20 * MS, 20 * MS, REFRESH);
    repeats.release(int64_t(REFRESH), true, false, 20 * MS + REFRESH, 20 * MS + REFRESH, REFRESH);
    repeats.release(int64_t(2 * REFRESH), false, false, 20 * MS + 2 * REFRESH, 20 * MS + 2 * REFRESH, REFRESH);
    check(repeats.counters().skippedTicks == 0, "repeat skips", repeats.counters().skippedTicks);
}

// The host stalls for a few frames, then sends what it held back at once.
static void aStallGoesAtOnceAndTheClockResyncs() {
    FramePacer pacer(REFRESH);
    int64_t pts = 0;
    uint64_t ready = 20 * MS;
    for (int i = 0; i < 60; i++, pts += int64_t(REFRESH), ready += REFRESH)
        pacer.release(pts, false, false, ready, ready, REFRESH);
    const uint64_t restarts = pacer.counters().restarts;
    pts += int64_t(4 * REFRESH);
    ready += 4 * REFRESH;
    check(pacer.release(pts, false, false, ready, ready, REFRESH) == ready, "after a stall");
    check(pacer.counters().restarts == restarts + 1, "stall restart");
    for (int i = 0; i < 3; i++) {
        pts += int64_t(REFRESH);
        ready += MS / 2;
        check(pacer.release(pts, false, true, ready, ready, REFRESH) == ready, "queued goes at once");
    }
    pts += int64_t(REFRESH);
    ready += REFRESH;
    check(pacer.release(pts, false, false, ready, ready, REFRESH) == ready + FramePacer::holdNs, "resynced");
    check(pacer.release(pts + int64_t(REFRESH), false, false, ready + REFRESH, ready + REFRESH + 5 * MS, REFRESH)
              == ready + REFRESH + 5 * MS, "never before now");
}

int main() {
    steadyStreamsAreHeldByTheSetAmount();
    jitteredArrivalsAreSpacedEvenly();
    theClockFollowsAHostALittleFastOrSlow();
    anEarlyFrameIsHeldItsMostAndLeavesTheClockAlone();
    aBurstAndAGapShowAtOnceAndSetTheClockAgain();
    a60FpsStreamOnThe120HzPanelIsPacedByItsOwnCadence();
    noHoldReachesIntoTheNextRefresh();
    theClockLocksOntoTheNtscRateAskedOfTheHost();
    captureGapsComeFromHostTimestamps();
    skippedCapturesKeepTheHostsSpacing();
    aStallGoesAtOnceAndTheClockResyncs();
}
"""


def main():
    cxx = shutil.which("c++") or shutil.which("g++")
    if not cxx:
        raise SystemExit("A host C++ compiler is required for frame pacer tests")
    with tempfile.TemporaryDirectory() as directory:
        test = Path(directory) / "test.cpp"
        binary = Path(directory) / "test"
        test.write_text(SCENARIOS)
        subprocess.run(
            [cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
             "-I", str(ROOT / "app/src/streaming"),
             str(test), str(ROOT / "app/src/streaming/FramePacer.cpp"),
             "-o", str(binary)],
            check=True,
        )
        subprocess.run([str(binary)], check=True)
    print("frame pacer tests passed")


if __name__ == "__main__":
    main()
